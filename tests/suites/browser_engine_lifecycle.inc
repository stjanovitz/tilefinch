static int test_empty_native_document(void)
{
    BrowserConfig config;
    browser_config_init(&config, NULL);
    config.memory_limit = 16u * MIB;
    config.tile_capacity = 2;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.resources.enabled = true;
    config.resources.web_fonts_enabled = true;
    char error[256] = {0};
    uint64_t empty_pixels = 0;
    for (unsigned attempt = 0; attempt < 3; attempt++) {
        BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
        CHECK(engine != NULL);
        const NavigationSession *navigation = browser_engine_navigation_view(engine);
        CHECK(navigation != NULL && navigation->document_scripts_enabled
              && navigation->external_resources_enabled && navigation->web_fonts_enabled);
        if (attempt == 1) {
            browser_engine_test_refuse_next_render_shell_init();
            CHECK(!browser_engine_commit_empty_document(engine, TILEFINCH_HOMEPAGE_URL, true));
        } else if (attempt == 2) {
            budget_inject_failure_after(browser_engine_budget(engine), 0);
            CHECK(!browser_engine_commit_empty_document(engine, TILEFINCH_HOMEPAGE_URL, true));
            budget_clear_failure_injection(browser_engine_budget(engine));
        }
        CHECK(navigation->document_scripts_enabled
              && navigation->external_resources_enabled && navigation->web_fonts_enabled);
        CHECK(browser_engine_commit_empty_document(engine, TILEFINCH_HOMEPAGE_URL, true));
        CHECK(navigation->page.loaded && navigation->page.runtime == NULL
              && navigation->page.resource_scheduler == NULL
              && navigation->document_scripts_enabled
              && navigation->external_resources_enabled && navigation->web_fonts_enabled);
        CHECK(browser_engine_refresh_shell(engine) && browser_engine_render_frame(engine, NULL));
        size_t count = 0;
        const uint16_t *pixels = browser_engine_framebuffer(engine, &count);
        CHECK(pixels != NULL && count == 480u * 272u);
        uint64_t checksum = frame_checksum(pixels, count);
        if (attempt == 0) empty_pixels = checksum;
        CHECK(checksum == empty_pixels);
        /* This startup-only API must never replace an incumbent page. */
        CHECK(!browser_engine_commit_empty_document(engine, "https://empty.test/", false)
              && navigation->page.loaded && navigation->page.runtime == NULL);
        static const char page[] = "<!doctype html><title>Next page</title>"
            "<a href='/next'>Continue</a><script>globalThis.pocSummary='running'</script>";
        CHECK(browser_engine_commit_html(engine, "https://empty.test/", page,
                                        sizeof(page) - 1u, true));
        CHECK(navigation->page.runtime != NULL && navigation->page.resource_scheduler != NULL
              && strcmp(navigation->page.script_result.summary, "running") == 0
              && browser_engine_focus_move(engine, true));
        CHECK(browser_engine_shutdown(engine));
        BrowserEngineMetrics metrics = {0};
        CHECK(browser_engine_metrics(engine, &metrics) && metrics.budget_current == 0
              && metrics.budget_active_allocations == 0);
        browser_engine_destroy(engine);
    }
    /* Compare the exact old backing markup through the ordinary commit path. */
    config.javascript.enabled = false;
    config.javascript.document_scripts_enabled = false;
    config.resources.enabled = false;
    config.resources.web_fonts_enabled = false;
    BrowserEngine *control = browser_engine_create(&config, error, sizeof(error));
    static const char old_html[] = "<!doctype html><meta name=viewport "
        "content=\"width=device-width,initial-scale=1\"><title>Tilefinch</title>"
        "<style>html,body{margin:0;background:#100e0d}</style>";
    CHECK(control != NULL);
    CHECK(browser_engine_commit_html(control, TILEFINCH_HOMEPAGE_URL,
          old_html, sizeof(old_html) - 1u, true));
    CHECK(browser_engine_render_frame(control, NULL));
    size_t count = 0;
    const uint16_t *pixels = browser_engine_framebuffer(control, &count);
    CHECK(pixels != NULL && frame_checksum(pixels, count) == empty_pixels);
    CHECK(browser_engine_shutdown(control));
    browser_engine_destroy(control);
    return 0;
}

/* A software-decoded video needs about 15 MB of the page's Budget at once.
   A page whose scripts hold that gives it back step by step: optional
   memory first, then its scripts, keeping its DOM for the return. */
static int test_media_room_reclaims_page_memory(void)
{
    BrowserConfig config;
    browser_config_init(&config, NULL);
    config.memory_limit = 32u * MIB;
    config.tile_capacity = 2;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.javascript.heap_limit = 20u * MIB;
    config.resources.enabled = false;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL);
    static const char page[] = "<!doctype html><title>Talk</title>"
        "<h1>A long talk page</h1><p>Its player script holds a lot.</p>"
        "<script>globalThis.keep = [];"
        "for (let i = 0; i < 12; i++)"
        "  keep.push(new Uint8Array(1048576).fill(i));"
        "globalThis.pocSummary = 'held ' + keep.length;</script>";
    CHECK(browser_engine_commit_html(engine, "https://talk.test/watch",
                                     page, sizeof(page) - 1u, true));
    const NavigationSession *navigation = browser_engine_navigation_view(engine);
    CHECK(navigation->page.runtime != NULL
          && strcmp(navigation->page.script_result.summary, "held 12") == 0);
    Budget *budget = browser_engine_budget(engine);
    uint64_t generation = browser_engine_page_generation(engine);

    /* Room that is already there costs the page nothing. */
    unsigned stage = 0;
    CHECK(browser_engine_make_media_room(engine, 1u * MIB, &stage)
              == BROWSER_MEDIA_ROOM_NONE
          && navigation->page.runtime != NULL
          && !browser_engine_take_media_room_scripts_stopped(engine));

    /* More than is free, less than the scripts hold. */
    size_t free_before = budget_remaining(budget);
    size_t needed = free_before + 8u * MIB;
    CHECK(budget_malloc(budget, needed) == NULL);
    stage = 0;
    unsigned steps = 0;
    bool scripts_stopped = false;
    void *working_set = NULL;
    for (;;) {
        working_set = budget_malloc(budget, needed);
        if (working_set != NULL) break;
        BrowserMediaRoomStep step =
            browser_engine_make_media_room(engine, needed, &stage);
        if (step == BROWSER_MEDIA_ROOM_NONE) break;
        if (step == BROWSER_MEDIA_ROOM_SCRIPTS_STOPPED) scripts_stopped = true;
        CHECK(++steps <= 2u);
    }
    CHECK(working_set != NULL && scripts_stopped);
    /* The page is still committed with its DOM; only its scripts are gone. */
    CHECK(navigation->page.loaded && navigation->page.runtime == NULL
          && browser_engine_page_generation(engine) == generation
          && strcmp(navigation->page.document.title, "Talk") == 0
          && strcmp(navigation->page.script_result.summary,
                    "Page scripts stopped") == 0);
    budget_free(budget, working_set);

    /* After the player closes, the page renders, and says once that its
       scripts were stopped. */
    CHECK(browser_engine_refresh_shell(engine)
          && browser_engine_render_frame(engine, NULL));
    size_t count = 0;
    CHECK(browser_engine_framebuffer(engine, &count) != NULL
          && count == 480u * 272u);
    NavigationSession *live = browser_engine_navigation(engine);
    uint64_t attempt = navigation_begin(live);
    navigation_cancel(live, attempt);
    CHECK(browser_engine_take_media_room_scripts_stopped(engine)
          && !browser_engine_take_media_room_scripts_stopped(engine));
    /* Nothing further to give: the next open is refused, not looped. */
    stage = 0;
    CHECK(browser_engine_make_media_room(engine, SIZE_MAX, &stage)
              != BROWSER_MEDIA_ROOM_SCRIPTS_STOPPED);
    CHECK(browser_engine_make_media_room(engine, SIZE_MAX, &stage)
          == BROWSER_MEDIA_ROOM_NONE);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

/* Reuse one output deliberately: selecting a fresh preset must not
   inherit the previous device's canvas, cache, font or script allowances. */
static int test_device_defaults(void)
{
    enum { KIB = 1024 };
    BrowserConfig c;
    char error[128];
    CHECK(browser_config_init_desktop(&c, 16u * MIB)
          && browser_config_validate(&c, error, sizeof(error))
          && c.tile_capacity == 40 && c.device.navigation_viewport_width == 800
          && c.device.framebuffer_height == 480 && !c.non_page_memory_reserve
          && c.fonts.maximum_total_bytes == 3u * MIB
          && c.javascript.maximum_file_bytes == 512u * KIB
          && c.resources.maximum_font_file_bytes == 128u * KIB);
    CHECK(browser_config_init_desktop(&c, 32u * MIB)
          && browser_config_validate(&c, error, sizeof(error))
          && c.canvas_2d.maximum_surface_bytes == 800u * 480u * 4u
          && c.canvas_2d.maximum_publication_bytes == 4u * MIB
          && c.resources.maximum_font_file_bytes == 256u * KIB
          && c.javascript.maximum_file_bytes == 4u * MIB
          && c.javascript.maximum_scripts == 48 && c.javascript.heap_limit == 4u * MIB
          && !c.maximum_detached_image_bytes && c.resources.maximum_images == 24);
    CHECK(browser_config_init_desktop(&c, 64u * MIB)
          && browser_config_validate(&c, error, sizeof(error))
          && c.maximum_document_bytes == 4u * MIB
          && c.resources.maximum_stylesheet_bytes == 4u * MIB
          && c.resources.maximum_font_bytes == 512u * KIB
          && c.javascript.maximum_total_bytes == 16u * MIB);
    CHECK(browser_config_init_desktop(&c, 128u * MIB)
          && browser_config_validate(&c, error, sizeof(error))
          && c.maximum_document_bytes == 8u * MIB
          && c.resources.maximum_stylesheet_bytes == 8u * MIB
          && c.resources.maximum_font_bytes == MIB
          && c.javascript.maximum_total_bytes == 32u * MIB
          && c.session_cache_limit == 2u * MIB
          && c.resources.maximum_images == 96
          && c.resources.maximum_decoded_image_bytes == 16u * MIB
          && c.maximum_detached_image_bytes == 16u * MIB);
    CHECK(browser_config_init_desktop(&c, 33u * MIB)
          && browser_config_validate(&c, error, sizeof(error))
          && c.javascript.heap_limit == 8u * MIB && c.javascript.maximum_scripts == 128
          && c.javascript.maximum_total_bytes == 16u * MIB
          && c.maximum_detached_image_bytes == 12u * MIB);
    CHECK(browser_config_init_desktop(&c, 384u * MIB)
          && c.canvas_2d.maximum_width >= 932 && c.canvas_2d.maximum_height >= 932
          && c.canvas_2d.maximum_surface_bytes >= 932u * 932u * 4u
          && c.canvas_2d.maximum_publication_bytes >= 932u * 932u * 8u
          && browser_config_validate(&c, error, sizeof(error))
          && c.resources.maximum_images == IMAGE_TRACKED_NODE_LIMIT
          && c.resources.maximum_decoded_image_bytes == 48u * MIB
          && c.resources.maximum_image_bytes == 24u * MIB
          && c.resources.maximum_image_file_bytes == MIB
          && c.maximum_detached_image_bytes == 48u * MIB);
    CHECK(browser_config_init_psp(&c, BROWSER_PSP_MEMORY_STRICT)
          && browser_config_validate(&c, error, sizeof(error))
          && c.memory_limit == 16u * MIB && c.tile_capacity == 24
          && c.javascript.maximum_file_bytes == 256u * KIB
          && c.module_bytecode_cache_limit == BROWSER_MODULE_BYTECODE_CACHE_STRICT_BYTES);
    CHECK(browser_config_init_psp(&c, BROWSER_PSP_MEMORY_REALISTIC)
          && browser_config_validate(&c, error, sizeof(error))
          && c.memory_limit == 32u * MIB && c.non_page_memory_reserve == 8u * MIB
          && c.javascript.heap_limit == 5u * MIB && c.javascript.maximum_scripts == 512
          && c.canvas_2d.maximum_width == 480 && !c.maximum_detached_image_bytes
          && c.fonts.maximum_total_bytes == 1536u * KIB
          && c.module_bytecode_cache_limit == BROWSER_MODULE_BYTECODE_CACHE_BYTES);
    CHECK(browser_config_init_embedded(&c, 129, 130, 16u * MIB, false)
          && browser_config_validate(&c, error, sizeof(error))
          && c.tile_capacity == 8 && c.device.maximum_tile_capacity == 8
          && !c.javascript.enabled && !c.javascript.document_scripts_enabled
          && c.resources.enabled && c.resources.maximum_font_file_bytes == 128u * KIB);
    CHECK(browser_config_init_embedded(&c, 1920, 1080, 512u * MIB, true)
          && browser_config_validate(&c, error, sizeof(error))
          && c.tile_capacity == 165 && c.javascript.heap_limit == 8u * MIB
          && c.maximum_document_bytes == 8u * MIB
          && c.javascript.maximum_scripts == 256u
          && c.javascript.maximum_total_bytes == 64u * MIB
          && c.resources.maximum_stylesheets == STYLESHEET_DOCUMENT_RESOURCE_LIMIT
          && c.resources.maximum_stylesheet_bytes == 8u * MIB
          && c.resources.maximum_font_bytes == 2u * MIB
          && c.resources.maximum_font_face_backend_bytes == MIB
          && c.resources.maximum_images == IMAGE_TRACKED_NODE_LIMIT
          && c.resources.maximum_image_file_bytes == MIB
          && c.canvas_2d.maximum_surface_bytes == 4u * MIB
          && c.session_cache_limit == 4u * MIB);
    CHECK(!browser_config_init_desktop(&c, 16u * MIB - 1)
          && !browser_config_init_embedded(&c, 1, 1, 512u * MIB + 1, false)
          && !browser_config_init_embedded(&c, 1921, 1, 32u * MIB, true)
          && !browser_config_init_embedded(&c, 1, 0, 32u * MIB, true)
          && !browser_config_init_psp(&c, (BrowserPspMemoryProfile) 99)
          && c.tile_capacity == 165);
    return 0;
}

static int test_engine_lifecycle(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    CHECK(strcmp(profile.name, "psp-3000-333mhz") == 0
          && profile.target_clock_mhz == 333
          && profile.framebuffer_width == 480
          && profile.framebuffer_height == 272
          && profile.recommended_memory_limit
                 == BROWSER_PSP_RECOMMENDED_CONTENT_LIMIT
          && profile.minimum_non_page_reserve
                 == BROWSER_PSP_MINIMUM_NON_PAGE_RESERVE
          && profile.minimum_non_page_reserve
                 >= BROWSER_PSP_TLS_SESSION_STORE_RESERVE_BYTES
          && profile.maximum_tile_capacity == 24);

    BrowserConfig config;
    browser_config_init(&config, &profile);
    CHECK(config.memory_limit == BROWSER_PSP_RECOMMENDED_CONTENT_LIMIT
          && config.non_page_memory_reserve
                 == BROWSER_PSP_MINIMUM_NON_PAGE_RESERVE
          && config.history_capacity == 16
          && config.session_cache_limit == 1u * MIB
          && config.tile_capacity == 24
          && config.progressive_first_paint
          && config.idle_work_budget_us == 500
          && config.idle_work_maximum_units == 8
          && config.javascript.heap_limit == 4u * MIB
          && config.javascript.maximum_total_bytes == 4u * MIB
          && config.javascript.maximum_file_bytes == 512u * 1024u
          && browser_config_apply_psp_memory_profile(
                 &config, BROWSER_PSP_MEMORY_STRICT)
          && config.memory_limit == BROWSER_PSP_STRICT_CONTENT_LIMIT
          && config.non_page_memory_reserve
                 == BROWSER_PSP_MINIMUM_NON_PAGE_RESERVE
          && config.history_capacity == 8
          && config.session_cache_limit == 512u * 1024u
          && config.tile_capacity == 24
          && config.javascript.heap_limit == 4u * MIB
          && config.javascript.maximum_total_bytes == 1u * MIB
          && config.javascript.maximum_file_bytes == 256u * 1024u);
    browser_config_init(&config, &profile);
    config.javascript.maximum_file_bytes = 1u * MIB;
    /* Realistic is the PSP app's own configuration. */
    CHECK(browser_config_apply_psp_memory_profile(
              &config, BROWSER_PSP_MEMORY_REALISTIC)
          && config.memory_limit
                 == (size_t) BROWSER_PSP_APP_MEMORY_LIMIT_MB * MIB
          && config.history_capacity == BROWSER_PSP_APP_HISTORY_CAPACITY
          && config.javascript.heap_limit
                 == (size_t) BROWSER_PSP_APP_SCRIPT_HEAP_MB * MIB
          && config.javascript.maximum_total_bytes
                 == (size_t) BROWSER_PSP_APP_SCRIPT_TOTAL_MB * MIB
          && config.javascript.maximum_file_bytes
                 == (size_t) BROWSER_PSP_APP_SCRIPT_FILE_KB * 1024u
          && config.resources.maximum_stylesheets == BROWSER_PSP_APP_STYLESHEETS
          && config.resources.maximum_stylesheet_bytes == 3u * MIB
          && config.javascript.execution_policy.maximum_host_compile_source_bytes
                 == 4u * MIB);
    config.memory_limit = 16u * MIB;
    config.session_cache_limit = 512u * 1024u;
    config.maximum_document_bytes = 2u * MIB;
    config.tile_capacity = 2;
    config.declared_css_width = 1024;
    config.declared_css_height = 581;
    config.javascript.enabled = true;
    DiagnosticProbe diagnostics = {.valid = true};
    config.diagnostics.callback = capture_diagnostic;
    config.diagnostics.opaque = &diagnostics;
    config.diagnostics.minimum_severity = TILEFINCH_DIAGNOSTIC_DEBUG;
    char error[256] = {0};
    CHECK(browser_config_validate(&config, error, sizeof(error)));

    const size_t configured_limit = config.memory_limit;
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    CHECK(browser_engine_last_diagnostic_code(engine)
              == TILEFINCH_DIAGNOSTIC_LIFECYCLE
          && diagnostics.last_code == TILEFINCH_DIAGNOSTIC_LIFECYCLE
          && strcmp(diagnostics.last_name, "engine-created") == 0);
    config.memory_limit = 1;
    CHECK(browser_engine_config(engine)->memory_limit == configured_limit);
    CHECK(browser_engine_navigation(engine) != NULL
          && browser_engine_navigation(engine)->declared_css_width == 1024
          && browser_engine_navigation(engine)->declared_css_height == 581
          && browser_engine_session(engine) != NULL
          && browser_engine_controller(engine) == NULL
          && browser_engine_render_shell(engine) == NULL);

    /* Native HOME commits a script-free placeholder with policy disabled,
       then the first real navigation reapplies the configured policy. The
       placeholder must not allocate a realm merely to give chrome a valid
       document shape. */
    static const char home_placeholder[] =
        "<!doctype html><title>Tilefinch</title><body>";
    CHECK(browser_engine_set_javascript_enabled(engine, false)
          && browser_engine_commit_html(
                 engine, TILEFINCH_HOMEPAGE_URL, home_placeholder,
                 sizeof(home_placeholder) - 1u, false)
          && browser_engine_navigation(engine)->page.runtime == NULL
          && browser_engine_set_javascript_enabled(engine, true)
          && browser_engine_navigation(engine)->page.runtime == NULL);

    static const char page[] =
        "<!doctype html><title>Engine</title>"
        "<style>body{margin:4px}#probe{height:24px}"
        "</style><body><a href='#probe' aria-label='Like' title='fallback'>jump</a><input id=edit>"
        "<input type=password value=secret>"
        "<input autocomplete='section-login one-time-code' value=123456>"
        "<div id=probe>ready</div>";
    CHECK(browser_engine_commit_html(
        engine, "https://engine.test/", page, sizeof(page) - 1, true));
    CHECK(browser_engine_controller(engine) != NULL
          && browser_engine_navigation(engine)->page.runtime != NULL
          && browser_engine_render_shell(engine) != NULL);
    CHECK(browser_engine_navigation_view(engine)
              == browser_engine_navigation(engine)
          && browser_engine_controller_view(engine)
              == browser_engine_controller(engine)
          && browser_engine_render_metrics_view(engine)
              == browser_engine_render_shell(engine)
          && browser_engine_font_face(engine, FONT_SANS)
              == font_set_face(browser_engine_fonts(engine),
                               FONT_SANS));
    BrowserViewSnapshot view = {0};
    CHECK(browser_engine_view_snapshot(engine, &view)
          && strcmp(view.url, "https://engine.test/") == 0
          && strcmp(view.title, "Engine") == 0
          && view.secure && !view.can_go_back && !view.can_go_forward);
    const LayoutDocument *label_layout = &browser_engine_navigation(engine)->page.layout;
    CHECK(browser_engine_focus_node(engine, label_layout->links[0].node)
          && browser_engine_view_snapshot(engine, &view)
          && !strcmp(view.focus_label, "Like"));
    uint32_t first_focus_serial = view.focus_serial;
    CHECK(first_focus_serial != 0
          && browser_engine_view_snapshot(engine, &view)
          && view.focus_serial == first_focus_serial
          && browser_engine_focus_node(engine, label_layout->controls[0].node)
          && browser_engine_view_snapshot(engine, &view)
          && view.focus_label[0] == '\0'
          && view.focus_serial != first_focus_serial);
    uint32_t second_focus_serial = view.focus_serial;
    CHECK(browser_engine_refresh_shell(engine)
          && browser_engine_view_snapshot(engine, &view)
          && view.focus_serial == second_focus_serial);
    /* Explicit names only: never infer the action from private form values.
       Read-only snapshots do not dispatch events or cause relayout. */
    CHECK(browser_engine_focus_node(engine, label_layout->controls[1].node)
          && browser_engine_view_snapshot(engine, &view)
          && view.focus_label[0] == '\0');
    static const char long_label[] =
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa😀";
    CHECK(lxb_dom_element_set_attribute(lxb_dom_interface_element(label_layout->links[0].node),
        (const lxb_char_t *) "aria-label", 10, (const lxb_char_t *) long_label,
        sizeof(long_label) - 1u) != NULL);
    CHECK(browser_engine_focus_node(engine, label_layout->links[0].node)
          && browser_engine_view_snapshot(engine, &view)
          && strlen(view.focus_label) == 62u);
    CHECK(lxb_dom_element_set_attribute(lxb_dom_interface_element(label_layout->links[0].node),
        (const lxb_char_t *) "aria-label", 10, (const lxb_char_t *) "Like\nvideo", 10) != NULL);
    size_t label_relayouts = browser_engine_navigation(engine)->incremental_relayouts;
    CHECK(browser_engine_view_snapshot(engine, &view)
          && !strcmp(view.focus_label, "Like video")
          && browser_engine_navigation(engine)->incremental_relayouts == label_relayouts);
    TileCache *render_shell = browser_engine_render_shell(engine);
    CHECK(render_shell->owns_visual_layout
          && render_shell->layout == &render_shell->visual_layout
          && render_shell->source_layout
                 == &browser_engine_navigation(engine)->page.layout);
    size_t frame_pixels = 0;
    CHECK(browser_engine_framebuffer(engine, &frame_pixels) != NULL
          && frame_pixels == 480u * 272u);
    BrowserFrameView frame_view = {0};
    CHECK(browser_engine_frame_view(engine, &frame_view)
          && frame_view.pixels
                 == browser_engine_framebuffer(engine, NULL)
          && frame_view.pixel_count == frame_pixels
          && frame_view.width == 480 && frame_view.height == 272
          && frame_view.stride == 480);
    BrowserFrontendSnapshot frontend = {0};
    CHECK(browser_engine_frontend_snapshot(engine, &frontend)
          && frontend.frame.pixels == frame_view.pixels
          && frontend.frame.pixel_count == frame_view.pixel_count
          && frontend.navigation == browser_engine_navigation(engine)
          && frontend.controller == browser_engine_controller(engine));
    CHECK(!browser_engine_frontend_snapshot(NULL, &frontend)
          && frontend.frame.pixels == NULL
          && frontend.navigation == NULL
          && frontend.controller == NULL);
    CHECK(browser_engine_render_frame(engine, NULL));
    uint64_t light_frame_hash = frame_checksum(
        browser_engine_framebuffer(engine, NULL), frame_pixels);
    BrowserFindSnapshot find = {0};
    CHECK(browser_engine_find_begin(engine, "READY", &find)
          && strcmp(find.query, "READY") == 0
          && find.match_count == 1 && find.selected == 0
          && !find.truncated
          && browser_engine_find_snapshot(engine, &find)
          && browser_engine_render_frame(engine, NULL)
          && frame_checksum(
                 browser_engine_framebuffer(engine, NULL), frame_pixels)
                 != light_frame_hash);
    CHECK(browser_engine_find_move(engine, 1, &find)
          && find.selected == 0);
    browser_engine_find_clear(engine);
    CHECK(!browser_engine_find_snapshot(engine, &find)
          && browser_engine_render_frame(engine, NULL)
          && frame_checksum(
                 browser_engine_framebuffer(engine, NULL), frame_pixels)
                 == light_frame_hash);
    static const char user_css[] = "#probe{height:30px}";
    CHECK(browser_engine_set_user_css(
              engine, user_css, sizeof(user_css) - 1)
          && browser_engine_navigation_view(engine)
                 ->user_css_length == sizeof(user_css) - 1);
    CHECK(browser_engine_set_forced_dark(engine, true)
          && browser_engine_render_shell(engine)->forced_dark
          && browser_engine_render_frame(engine, NULL));
    CHECK(frame_checksum(
              browser_engine_framebuffer(engine, NULL), frame_pixels)
          != light_frame_hash);
    CHECK(browser_engine_set_forced_dark(engine, false)
          && !browser_engine_render_shell(engine)->forced_dark
          && browser_engine_render_frame(engine, NULL)
          && frame_checksum(
                 browser_engine_framebuffer(engine, NULL), frame_pixels)
                 == light_frame_hash);
    NavigationSession *pointer_navigation =
        browser_engine_navigation(engine);
    CHECK(pointer_navigation->page.layout.link_count != 0);
    const LinkRegion *pointer_link =
        &pointer_navigation->page.layout.links[0];
    /* Aim at the link's centre: device/CSS rounding must not land the
       probe on the box edge (the text sits on the baseline it shares with
       the taller inputs beside it). */
    int pointer_device_x = viewport_css_to_device(
        &pointer_navigation->viewport,
        pointer_link->x + pointer_link->width / 2);
    int pointer_device_y = viewport_css_to_device(
        &pointer_navigation->viewport,
        pointer_link->y + pointer_link->height / 2);
    size_t pointer_relayouts = pointer_navigation->incremental_relayouts;
    bool pointer_activate = true, pointer_page_changed = true;
    CHECK(browser_engine_pointer_event(
              engine, CONTROLLER_POINTER_MOVE,
              pointer_device_x, pointer_device_y,
              &pointer_activate, &pointer_page_changed)
          && !pointer_activate && !pointer_page_changed
          && pointer_navigation->incremental_relayouts
                 == pointer_relayouts);
    uint16_t *reclaim_reference = malloc(
        frame_pixels * sizeof(*reclaim_reference));
    CHECK(reclaim_reference != NULL);
    memcpy(
        reclaim_reference, browser_engine_framebuffer(engine, NULL),
        frame_pixels * sizeof(*reclaim_reference));
    BrowserController *reclaim_controller =
        browser_engine_controller(engine);
    ScriptRuntime *reclaim_runtime =
        browser_engine_navigation(engine)->page.runtime;
    BrowserOptionalMemoryReclaimJob no_pressure = {0};
    browser_engine_prepare_optional_memory_reclaim(
        engine, 0, &no_pressure);
    CHECK(!browser_engine_optional_memory_reclaim_pending(&no_pressure));
    BrowserOptionalMemoryReclaimJob reclaim_job = {0};
    browser_engine_prepare_optional_memory_reclaim(
        engine, SIZE_MAX, &reclaim_job);
    CHECK(browser_engine_optional_memory_reclaim_pending(&reclaim_job));
    size_t reclaim_pumps = 0;
    while (browser_engine_optional_memory_reclaim_pending(&reclaim_job)
           && reclaim_pumps < 128u) {
        (void) browser_engine_pump_optional_memory_reclaim(
            engine, &reclaim_job);
        reclaim_pumps++;
    }
    CHECK(!browser_engine_optional_memory_reclaim_pending(&reclaim_job));
    CHECK(reclaim_pumps >= 3u && reclaim_pumps < 128u);
    BrowserOptionalMemoryReclaim reclaimed = reclaim_job.reclaimed;
    CHECK(reclaimed.total_bytes
              == reclaimed.font_staging_bytes
                 + reclaimed.javascript_bytes
                 + reclaimed.session_cache_bytes
                 + reclaimed.render_cache_bytes);
    CHECK(browser_engine_controller(engine) == reclaim_controller
          && browser_engine_navigation(engine)->page.runtime
                 == reclaim_runtime
          && browser_engine_navigation(engine)->page.loaded
          && strcmp(browser_engine_navigation(engine)->page.document.title,
                    "Engine") == 0);
    CHECK(browser_engine_render_frame(engine, NULL));
    CHECK(memcmp(
              reclaim_reference, browser_engine_framebuffer(engine, NULL),
              frame_pixels * sizeof(*reclaim_reference)) == 0);
    free(reclaim_reference);
    /* An accelerator must not prevent a required allocation. Reclaim only
       unborrowed decoded pixels, never invalidate borrowed response metadata
       or a surface currently held by the page. */
    {
        Budget *owner = browser_engine_budget(engine);
        BrowserSession *session = browser_engine_session(engine);
        static const unsigned char encoded[] = {1, 2, 3, 4};
        const char *url = "https://pixel-reclaim.test/image";
        TilefinchRequestContext context = {
            .target_url = url, .initiator_url = url, .top_level_url = url,
            .method = "GET", .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
            .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
            .destination = TILEFINCH_DESTINATION_IMAGE
        };
        TilefinchResourceGrant grant = {
            .destination = TILEFINCH_DESTINATION_IMAGE,
            .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
            .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
            .final_same_origin = true, .final_same_site = true
        };
        unsigned char *source = budget_malloc(owner, sizeof(encoded));
        CHECK(source != NULL);
        memcpy(source, encoded, sizeof(encoded));
        BrowserSharedBody *body = browser_shared_body_take(owner, source, sizeof(encoded));
        CHECK(body != NULL && browser_session_cache_put_http_shared_resource(
            session, url, body, NULL, NULL, "image/png", "immutable", NULL,
            0, &context, &grant));
        browser_shared_body_release(body);
        const BrowserCacheEntry *cached = NULL;
        CHECK(browser_session_cache_match_resource(session, url, &context,
            tilefinch_platform_monotonic_time_ns(), &cached) == BROWSER_CACHE_FRESH);
        const unsigned char *borrowed = cached->data;
        unsigned char *rgba = budget_calloc(owner, 128u * 64u, 4u);
        CHECK(rgba != NULL);
        BrowserSharedBody *pixels = browser_shared_body_take(owner, rgba, 128u * 64u * 4u);
        CHECK(pixels != NULL && browser_session_decoded_image_put(session, url,
            &context, cached->data, cached->length, pixels, 128, 64, 128, 64, false, false));
        size_t limit = owner->limit;
        owner->limit = owner->current + 64u;
        void *allocation = budget_malloc(owner, 16384u);
        owner->limit = limit;
        CHECK(allocation == NULL && cached->decoded_image_pixels == pixels
              && pixels->references == 2u && cached->data == borrowed);
        browser_shared_body_release(pixels);
        budget_inject_failure_after(owner, 0);
        allocation = budget_malloc(owner, 16384u);
        budget_clear_failure_injection(owner);
        CHECK(allocation == NULL && cached->decoded_image_pixels != NULL);
        owner->limit = owner->current + 64u;
        allocation = budget_malloc(owner, 16384u);
        owner->limit = limit;
        CHECK(allocation != NULL && cached->decoded_image_pixels == NULL
              && cached->data == borrowed && cached->length == sizeof(encoded)
              && memcmp(borrowed, encoded, sizeof(encoded)) == 0);
        budget_free(owner, allocation);
    }
    size_t incumbent_history_count =
        browser_engine_navigation(engine)->history_count;
    BrowserController *incumbent_controller =
        browser_engine_controller(engine);
    FetchScheduler *incumbent_scheduler =
        pointer_navigation->page.resource_scheduler;
    if (incumbent_scheduler == NULL) {
        incumbent_scheduler = fetch_scheduler_create(
            browser_engine_budget(engine), 1, 4096);
        pointer_navigation->page.resource_scheduler = incumbent_scheduler;
    }
    FetchRequest incumbent_request = {.method = "GET"};
    CHECK(incumbent_scheduler != NULL);
    uint64_t incumbent_request_id = fetch_scheduler_enqueue(
        incumbent_scheduler, "https://incumbent.test/optional-thumbnail",
        &incumbent_request, 4096, 1000);
    if (incumbent_request_id == 0) {
        fprintf(stderr, "incumbent enqueue failed: %s\n",
                fetch_scheduler_last_error(incumbent_scheduler));
    }
    CHECK(browser_engine_pointer_event(
              engine, CONTROLLER_POINTER_DOWN,
              pointer_device_x, pointer_device_y,
              &pointer_activate, &pointer_page_changed)
          && incumbent_controller->pointer_down_active);
    CHECK(incumbent_request_id != 0
          && fetch_scheduler_pending(incumbent_scheduler) == 1
          && browser_engine_begin_navigation_url(
              engine, "https://cancel.test/candidate",
              64u * 1024u, 1000, true)
          && fetch_scheduler_pending(incumbent_scheduler) == 0
          && browser_engine_navigation_pending(engine)
          && browser_engine_controller(engine) == incumbent_controller
          && !incumbent_controller->pointer_down_active
          && browser_engine_navigation(engine)->page.loaded);
    bool incumbent_request_succeeded = true;
    FetchResult incumbent_result = {.budget = browser_engine_budget(engine)};
    CHECK(fetch_scheduler_take(
              incumbent_scheduler, incumbent_request_id,
              &incumbent_request_succeeded, &incumbent_result)
          && !incumbent_request_succeeded
          && strstr(
                 incumbent_result.error,
                 "superseded by a new navigation") != NULL);
    fetch_result_destroy(&incumbent_result);
    BrowserViewSnapshot pending_view = {0};
    CHECK(browser_engine_view_snapshot(engine, &pending_view)
          && pending_view.loading
          && strcmp(
                 pending_view.url,
                 "https://cancel.test/candidate") == 0
          && strcmp(pending_view.title, "Opening page") == 0
          && pending_view.secure);
    browser_engine_cancel_navigation(engine, "unit-test cancellation");
    BrowserNavigationJobMetrics navigation_job = {0};
    CHECK(browser_engine_navigation_status(engine)
              == BROWSER_NAVIGATION_JOB_CANCELLED
          && browser_engine_navigation_job_metrics(
                 engine, &navigation_job)
          && navigation_job.status == BROWSER_NAVIGATION_JOB_CANCELLED
          && navigation_job.incumbent_pages_preserved == 1
          && browser_engine_navigation(engine)->history_count
                 == incumbent_history_count
          && browser_engine_controller(engine) == incumbent_controller
          && strcmp(browser_engine_navigation(engine)->page.document.title,
                    "Engine") == 0);
    CHECK(browser_engine_pointer_event(
              engine, CONTROLLER_POINTER_UP,
              pointer_device_x, pointer_device_y,
              &pointer_activate, &pointer_page_changed)
          && !pointer_activate);
    BrowserRenderJobStatus frame_job = browser_engine_render_frame_bounded(
        engine, 10000, 1);
    CHECK(frame_job == BROWSER_RENDER_JOB_PENDING
          || frame_job == BROWSER_RENDER_JOB_COMPLETE);
    if (frame_job == BROWSER_RENDER_JOB_PENDING) {
        size_t prepared = render_shell->frame_job_units;
        size_t placeholders = 0;
        CHECK(browser_engine_render_placeholder_frame(engine, &placeholders)
              && placeholders != 0
              && render_shell->frame_job_units == prepared
              && tile_cache_frame_work_pending(render_shell));
    }
    while (frame_job == BROWSER_RENDER_JOB_PENDING) {
        frame_job = browser_engine_render_frame_bounded(
            engine, 10000, 2);
    }
    CHECK(frame_job == BROWSER_RENDER_JOB_COMPLETE
          && !tile_cache_frame_work_pending(render_shell));
    TilefinchCancellation render_cancellation;
    tilefinch_cancellation_init(&render_cancellation);
    tilefinch_cancellation_request(&render_cancellation);
    CHECK(browser_engine_render_frame_bounded_cancelable(
              engine, 10000, 1, &render_cancellation)
              == BROWSER_RENDER_JOB_CANCELLED
          && !tile_cache_frame_work_pending(render_shell));

    BrowserEngineMetrics metrics;
    CHECK(browser_engine_metrics(engine, &metrics)
          && metrics.state == BROWSER_ENGINE_ACTIVE
          && metrics.page_loaded
          && metrics.controller_ready && metrics.render_ready
          && metrics.backing_kind == DOCUMENT_BACKING_FULL
          && metrics.loads_started == 3 && metrics.loads_committed == 2
          && metrics.rendered_frames == 7
          && metrics.budget_current != 0
          && metrics.control_bytes != 0
          && metrics.non_page_memory_reserve
                 == BROWSER_PSP_MINIMUM_NON_PAGE_RESERVE
          && metrics.session_inline_accounting_bytes
                 == sizeof(((BrowserSession *) 0)->cache)
                    + sizeof(((BrowserSession *) 0)->site_adapter_state)
                    + sizeof(((BrowserSession *) 0)
                                 ->site_adapter_document_cache)
                    + sizeof(((BrowserSession *) 0)->client_hints)
          && metrics.budget_external_reserved
                 >= metrics.session_inline_accounting_bytes
          && metrics.budget_external_reserved_peak
                 >= metrics.budget_external_reserved
          && metrics.diagnostics_emitted == diagnostics.events
          && metrics.last_diagnostic_subsystem == TILEFINCH_SUBSYSTEM_RENDER
          && metrics.last_diagnostic_code == TILEFINCH_DIAGNOSTIC_OK
          && browser_engine_last_diagnostic_code(engine)
               == TILEFINCH_DIAGNOSTIC_OK
          && strcmp(diagnostics.last_name, "frame-rendered") == 0
          && diagnostics.events >= 4 && diagnostics.valid);

    /* Transitional relayout callers can keep controller focus while the
       BrowserEngine remains the sole owner of framebuffer/cache lifecycle. */
    BrowserController *owned_controller =
        browser_engine_controller(engine);
    uint16_t *owned_frame =
        browser_engine_framebuffer(engine, &frame_pixels);
    CHECK(owned_controller != NULL
          && owned_controller->focus_kind == CONTROLLER_FOCUS_LINK);
    ControllerFocusKind focus_kind = owned_controller->focus_kind;
    size_t focus_index = owned_controller->focus_index;
    NavigationSession *navigation = browser_engine_navigation(engine);
    navigation->relayout_damage_left = 0;
    navigation->relayout_damage_top = 0;
    navigation->relayout_damage_right = 480;
    navigation->relayout_damage_bottom = 64;
    CHECK(browser_engine_apply_layout_damage(engine)
          && browser_engine_render_shell(engine) == render_shell
          && browser_engine_framebuffer(engine, &frame_pixels) == owned_frame
          && browser_engine_controller(engine) == owned_controller
          && owned_controller->focus_kind == focus_kind
          && owned_controller->focus_index == focus_index
          && browser_engine_refresh_render_shell(engine)
          && browser_engine_render_shell(engine) == render_shell
          && browser_engine_framebuffer(engine, &frame_pixels) == owned_frame
          && browser_engine_controller(engine) == owned_controller
          && owned_controller->focus_kind == focus_kind
          && owned_controller->focus_index == focus_index);
    ControllerAction input_action = {0};
    char text_value[32] = {0};
    size_t text_length = 0;
    ControllerTextInputInfo text_info = {0};
    bool runtime_layout_changed = true;
    CHECK(browser_engine_activate(engine, &input_action)
          && input_action.type == CONTROLLER_ACTION_CONTROL
          && browser_engine_focus_move(engine, true)
          && browser_engine_replace_text(engine, "abc", 3)
          && browser_engine_text_value(
                 engine, text_value, sizeof(text_value), &text_length)
          && text_length == 3 && strcmp(text_value, "abc") == 0
          && browser_engine_backspace(engine)
          && browser_engine_insert_text(engine, "c", 1)
          && browser_engine_text_value(
                 engine, text_value, sizeof(text_value), &text_length)
          && text_length == 3 && strcmp(text_value, "abc") == 0
          && browser_engine_activate(engine, &input_action)
          && input_action.type == CONTROLLER_ACTION_CONTROL
          && browser_engine_execute_action(
                 engine, &input_action, 1024, 1000)
          && browser_engine_scroll_by(engine, 0)
          && browser_engine_advance_runtime(
                 engine, 16, 8, &runtime_layout_changed)
          && !runtime_layout_changed
          && browser_engine_render_shell(engine) == render_shell
          && browser_engine_render_frame(engine, NULL));
    size_t no_visual_generation = navigation->incremental_relayouts;
    CHECK(script_runtime_evaluate_diagnostic(
              navigation->page.runtime,
              "setTimeout(()=>document.body.style.color='rgb(0,0,0)',0)",
              "<no-visual-runtime-mutation>",
              &navigation->page.script_result)
          && browser_engine_advance_runtime(
                 engine, 16, 8, &runtime_layout_changed)
          && navigation->incremental_relayouts == no_visual_generation + 1
          && !navigation->relayout_damage_valid
          && !runtime_layout_changed);
    BrowserEngineMetrics unchanged_metrics = {0};
    CHECK(browser_engine_metrics(engine, &unchanged_metrics)
          && unchanged_metrics.unchanged_runtime_frames_suppressed == 1);
    CHECK(browser_engine_text_input_info(engine, &text_info)
          && text_info.editable && text_info.voice_allowed
          && !text_info.keyboard_url_mode && !text_info.multiline
          && browser_engine_focus_move(engine, true)
          && browser_engine_text_input_info(engine, &text_info)
          && text_info.editable && !text_info.voice_allowed
          && browser_engine_focus_move(engine, true)
          && browser_engine_text_input_info(engine, &text_info)
          && text_info.editable && !text_info.voice_allowed);
    const NavigationEntry *saved_view = navigation_current(navigation);
    CHECK(saved_view != NULL
          && saved_view->focus_kind
               == (int) owned_controller->focus_kind
          && saved_view->focus_index == owned_controller->focus_index);

    /* A failed candidate keeps the current page/backing usable. The
       budget refused it, so it is reported as memory
       (browser_engine_navigation_failure_code), not as a parse failure. */
    Budget *budget = browser_engine_budget(engine);
    CHECK(budget != NULL);
    budget_inject_failure_after(budget, 0);
    CHECK(!browser_engine_commit_html(
        engine, "https://failed.test/", "<p>candidate", 12, true));
    CHECK(browser_engine_last_diagnostic_code(engine)
              == TILEFINCH_DIAGNOSTIC_ALLOCATION_FAILED
          && browser_engine_navigation_failure_code(engine)
              == TILEFINCH_DIAGNOSTIC_ALLOCATION_FAILED
          && diagnostics.last_code == TILEFINCH_DIAGNOSTIC_ALLOCATION_FAILED
          && strcmp(diagnostics.last_name, "navigation-failed") == 0);
    budget_clear_failure_injection(budget);
    CHECK(browser_engine_navigation(engine)->page.loaded
          && document_backing_kind(browser_engine_document_backing(engine))
                 == DOCUMENT_BACKING_FULL
          && browser_engine_controller(engine) != NULL
          && browser_engine_render_shell(engine) != NULL);
    DocumentBacking full;
    CHECK(document_backing_init_full(&full, &navigation->page.document)
          && browser_engine_bind_document_backing(engine, &full)
          && document_backing_document(browser_engine_document_backing(engine))
                 == &navigation->page.document);

    CHECK(browser_engine_shutdown(engine));
    CHECK(browser_engine_metrics(engine, &metrics)
          && metrics.state == BROWSER_ENGINE_SHUTDOWN
          && metrics.budget_current == 0
          && metrics.budget_active_allocations == 0
          && browser_engine_navigation(engine) == NULL
          && browser_engine_framebuffer(engine, &frame_pixels) == NULL
          && frame_pixels == 0);
    CHECK(diagnostics.valid && diagnostics.events != 0
          && diagnostics.last_code == TILEFINCH_DIAGNOSTIC_LIFECYCLE
          && metrics.last_diagnostic_code == TILEFINCH_DIAGNOSTIC_LIFECYCLE
          && strcmp(diagnostics.last_name, "engine-shutdown") == 0);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);

    return 0;
}

static int test_page_webvtt(void)
{
    static const unsigned char text[] =
        "\xef\xbb\xbfWEBVTT captions\r\n\r\n"
        "NOTE ignored\r\n00:00.000 --> 00:01.000\r\nHidden\r\n\r\n"
        "a\r\n00:01.000  -->\t00:02.000 align:start\r\n"
        "<v Alex>Hello &amp; welcome</v>\r\n\r\n"
        "00:02.500 --> 00:04.000\r\nNext&nbsp;line &lrm;A&rlm; &lt;B&gt; &amp;lt;";
    Budget budget;
    budget_init(&budget, 256u * 1024u);
    WebVttBuilder *builder = webvtt_builder_create(&budget, 0);
    CHECK(builder != NULL);
    for (size_t i = 0; i < sizeof(text) - 1u; i++)
        CHECK(webvtt_builder_feed(builder, &text[i], 1u));
    WebVttDocument *doc = webvtt_builder_finish(builder);
    size_t cursor = 0;
    CHECK(webvtt_cue_count(doc) == 2u
          && !webvtt_text_at(doc, 500000u, &cursor));
    const char *first = webvtt_text_at(doc, 1000000u, &cursor);
    CHECK(first && !strcmp(first, "Hello & welcome")
          && !webvtt_text_at(doc, 2000000u, &cursor));
    const char *second = webvtt_text_at(doc, 2500000u, &cursor);
    CHECK(second && !strcmp(second, "Next\xc2\xa0line \xe2\x80\x8e" "A\xe2\x80\x8f <B> &lt;")
          && !webvtt_text_at(doc, 4000000u, &cursor)
          && webvtt_text_at(doc, 1100000u, &cursor) == first);
    webvtt_destroy(doc);
    builder = webvtt_builder_create(&budget, 0);
    CHECK(builder && !webvtt_builder_feed(
              builder, (const unsigned char *) "WEBVTTOOPS\n", 11u));
    webvtt_builder_destroy(builder);
    CHECK(!budget.current);
    return 0;
}

static int test_page_video_activation(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.session_cache_limit = 256u * 1024u;
    config.maximum_document_bytes = 64u * 1024u;
    config.tile_capacity = 2;
    config.javascript.enabled = true;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    static const char page[] =
        "<!doctype html><title>Media</title><body>"
        "<video controls crossorigin=use-credentials width=320 height=180>"
        "<source src=hidden.mp4 type=video/mp4 media='not all'>"
        "<source src=skip.webm type=video/webm>"
        "<source src=movie.mp4 type='video/mp4; codecs=avc1'>"
        "<track src=https://text.test/sub.vtt srclang=en default>"
        "<track src=2.vtt><track src=3.vtt><track src=4.vtt>"
        "<track src=5.vtt><track src=6.vtt><track src=7.vtt>"
        "</video>";
    ControllerAction action = {0};
    CHECK(engine != NULL
          && browser_engine_commit_html(
                 engine, "https://media.test/path/page.html", page,
                 sizeof(page) - 1u, true)
          && browser_engine_focus_move(engine, true)
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_MEDIA
          && strcmp(action.url,
                    "https://media.test/path/movie.mp4") == 0
          && action.media_node_handle > 0
          && action.media_mode == TILEFINCH_REQUEST_MODE_CORS
          && action.media_credentials == TILEFINCH_CREDENTIALS_INCLUDE
          /* Execution belongs to the platform player; the engine must never
             accidentally reinterpret a media action as navigation. */
          && browser_engine_execute_action(engine, &action, 1024, 1000)
          && strcmp(navigation_current(browser_engine_navigation(engine))->url,
                    "https://media.test/path/page.html") == 0);
    PageCaptions *tracks = page_captions_collect(engine, action.media_node_handle);
    CHECK(tracks);
    MediaCaptionSelection selection = {0};
    char selected_id[MEDIA_TRACK_ID_CAPACITY];
    page_captions_publish(tracks, &selection, selected_id);
    CHECK(selection.count == MEDIA_TRACK_LIMIT
          && selection.selected == 0
          && !strcmp(selection.url, "https://text.test/sub.vtt"));
    page_captions_destroy(tracks);
    TilefinchContentSecurityPolicy *policy =
        &browser_engine_navigation(engine)->page.document.content_security_policy;
    static const char no_media[] = "media-src 'none'";
    CHECK(tilefinch_csp_add_meta_policy(policy, no_media, sizeof(no_media)-1u)
          && !page_captions_collect(engine, action.media_node_handle));
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

/* Collects the action's packed further renditions as one '|'-joined
   string of "<kind>:<url>" entries. */
static void media_action_alternates(
    const ControllerAction *action, char *output, size_t capacity)
{
    size_t written = 0, cursor = 0;
    MediaDiscoveryKind kind = MEDIA_DISCOVERY_NONE;
    output[0] = '\0';
    for (const char *url;
         (url = media_candidates_next(
              action->body, action->body_length, &cursor, &kind)) != NULL;) {
        int count = snprintf(output + written, capacity - written, "%s%d:%s",
                             written == 0 ? "" : "|", (int) kind, url);
        if (count < 0 || (size_t) count >= capacity - written) break;
        written += (size_t) count;
    }
}

static bool activate_page_video(
    BrowserEngine *engine, const char *url, const char *page,
    ControllerAction *action)
{
    memset(action, 0, sizeof(*action));
    return browser_engine_commit_html(
               engine, url, page, strlen(page), true)
        && browser_engine_focus_move(engine, true)
        && browser_engine_activate(engine, action)
        && action->type == CONTROLLER_ACTION_MEDIA;
}

/* The native player's request reads the element's crossorigin state: a
   bare attribute (lexbor keeps no value for one), "" and an invalid value
   are Anonymous, use-credentials in any case includes credentials, and no
   attribute is a no-cors request. */
static int test_page_video_cors_settings(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.session_cache_limit = 256u * 1024u;
    config.maximum_document_bytes = 64u * 1024u;
    config.tile_capacity = 2;
    config.javascript.enabled = true;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    static const struct {
        const char *attribute;
        TilefinchRequestMode mode;
        TilefinchCredentialsMode credentials;
    } cases[] = {
        {"", TILEFINCH_REQUEST_MODE_NO_CORS, TILEFINCH_CREDENTIALS_INCLUDE},
        {"crossorigin", TILEFINCH_REQUEST_MODE_CORS,
         TILEFINCH_CREDENTIALS_SAME_ORIGIN},
        {"crossorigin=''", TILEFINCH_REQUEST_MODE_CORS,
         TILEFINCH_CREDENTIALS_SAME_ORIGIN},
        {"crossorigin=anonymous", TILEFINCH_REQUEST_MODE_CORS,
         TILEFINCH_CREDENTIALS_SAME_ORIGIN},
        {"crossorigin=zz", TILEFINCH_REQUEST_MODE_CORS,
         TILEFINCH_CREDENTIALS_SAME_ORIGIN},
        {"crossorigin=use-credentials", TILEFINCH_REQUEST_MODE_CORS,
         TILEFINCH_CREDENTIALS_INCLUDE},
        {"crossorigin=USE-CREDENTIALS", TILEFINCH_REQUEST_MODE_CORS,
         TILEFINCH_CREDENTIALS_INCLUDE},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char page[256];
        snprintf(page, sizeof(page),
                 "<!doctype html><body><video controls %s width=320 "
                 "height=180 src=movie.mp4></video>", cases[i].attribute);
        ControllerAction action;
        bool activated = activate_page_video(
            engine, "https://media.test/page.html", page, &action);
        if (!activated || action.media_mode != cases[i].mode
            || action.media_credentials != cases[i].credentials) {
            fprintf(stderr, "video %s: activated=%d mode=%d credentials=%d\n",
                    cases[i].attribute, activated, (int) action.media_mode,
                    (int) action.media_credentials);
            CHECK(false);
        }
    }
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

/* A <video> offering several renditions plays the one the PSP policy ranks
   first (the lowest at or above 240p), and carries the rest, then the
   page's declared and discovered video, for the native route to fall back
   on when a rendition is refused. */
static int test_page_video_rendition_candidates(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.session_cache_limit = 256u * 1024u;
    config.maximum_document_bytes = 64u * 1024u;
    config.tile_capacity = 2;
    config.javascript.enabled = true;
    char error[256] = {0};
    char alternates[1024];
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    ControllerAction action;

    /* The small rendition is listed last, behind larger ones, under the
       hint attributes players commonly use. */
    static const char ranked[] =
        "<!doctype html><title>Renditions</title><body>"
        "<video controls width=320 height=180>"
        "<source src=v-720.mp4 type=video/mp4 size=720>"
        "<source src=v-480.mp4 type=video/mp4 res=480>"
        "<source src=v-360.mp4 type=video/mp4 data-quality=360p>"
        "<source src=v-240.mp4 type=video/mp4 label='240p'>"
        "</video></body>";
    CHECK(activate_page_video(
              engine, "https://video.test/watch/1", ranked, &action)
          && strcmp(action.url, "https://video.test/watch/v-240.mp4") == 0
          && action.media_kind == MEDIA_DISCOVERY_MP4
          && !action.media_audio_only);
    media_action_alternates(&action, alternates, sizeof(alternates));
    CHECK(strcmp(alternates,
                 "1:https://video.test/watch/v-360.mp4|"
                 "1:https://video.test/watch/v-480.mp4|"
                 "1:https://video.test/watch/v-720.mp4") == 0);

    /* Below 240p ranks after every rendition at or above it; a source whose
       media query does not match the screen is never a candidate; the page's
       declared video follows the element's own sources. */
    static const char declared[] =
        "<!doctype html><title>Declared</title>"
        "<meta property=og:video content=/declared.mp4><body>"
        "<video controls width=320 height=180>"
        "<source src=v-144.mp4 data-res=144>"
        "<source src=v-wide.mp4 size=240 media='(min-width: 1000px)'>"
        "<source src=v-1080.mp4 height=1080>"
        "</video></body>";
    CHECK(activate_page_video(
              engine, "https://video.test/watch/2", declared, &action)
          && strcmp(action.url, "https://video.test/watch/v-1080.mp4") == 0);
    media_action_alternates(&action, alternates, sizeof(alternates));
    CHECK(strcmp(alternates,
                 "1:https://video.test/watch/v-144.mp4|"
                 "1:https://video.test/declared.mp4") == 0);

    /* Without hints, document order; a declared URL that repeats a source
       is not tried twice. */
    static const char unhinted[] =
        "<!doctype html><title>Plain</title>"
        "<meta property=og:video content=/watch/second.mp4><body>"
        "<video controls width=320 height=180>"
        "<source src=first.mp4 type=video/mp4>"
        "<source src=second.mp4 type=video/mp4>"
        "</video></body>";
    CHECK(activate_page_video(
              engine, "https://video.test/watch/3", unhinted, &action)
          && strcmp(action.url, "https://video.test/watch/first.mp4") == 0);
    media_action_alternates(&action, alternates, sizeof(alternates));
    CHECK(strcmp(alternates, "1:https://video.test/watch/second.mp4") == 0);

    /* A src attribute is the element's only reference, as in HTML. */
    static const char own_src[] =
        "<!doctype html><title>Src</title><body>"
        "<video controls width=320 height=180 src=own.mp4>"
        "<source src=ignored.mp4 size=240></video></body>";
    CHECK(activate_page_video(
              engine, "https://video.test/watch/4", own_src, &action)
          && strcmp(action.url, "https://video.test/watch/own.mp4") == 0
          && action.body_length == 0);

    /* A page whose player data names a direct MP4 and an HLS stream keeps
       the stream as the fallback: it can offer a rendition the file lacks. */
    static const char player_data[] =
        "<!doctype html><title>Player data</title><body>"
        "<video controls width=320 height=180></video>"
        "<script>var player={\"file\":\"/files/clip-480.mp4\","
        "\"stream\":\"/streams/clip/master.m3u8\"};</script></body>";
    CHECK(activate_page_video(
              engine, "https://video.test/watch/7", player_data, &action)
          && strcmp(action.url, "https://video.test/files/clip-480.mp4") == 0
          && action.media_kind == MEDIA_DISCOVERY_MP4);
    media_action_alternates(&action, alternates, sizeof(alternates));
    CHECK(strcmp(alternates,
                 "2:https://video.test/streams/clip/master.m3u8") == 0);

    /* An untyped WebM source gives way to the playable one after it. */
    static const char webm_first[] =
        "<!doctype html><title>WebM</title><body>"
        "<video controls width=320 height=180>"
        "<source src=clip.webm><source src=clip.mp4 size=360>"
        "<source src=clip.m3u8></video></body>";
    CHECK(activate_page_video(
              engine, "https://video.test/watch/5", webm_first, &action)
          && strcmp(action.url, "https://video.test/watch/clip.mp4") == 0
          && action.media_kind == MEDIA_DISCOVERY_MP4);
    media_action_alternates(&action, alternates, sizeof(alternates));
    CHECK(strcmp(alternates, "2:https://video.test/watch/clip.m3u8") == 0);

    /* WebM alone still reaches the platform, which explains the refusal. */
    static const char webm_only[] =
        "<!doctype html><title>WebM only</title><body>"
        "<video controls width=320 height=180>"
        "<source src=only.webm></video></body>";
    CHECK(activate_page_video(
              engine, "https://video.test/watch/6", webm_only, &action)
          && strcmp(action.url, "https://video.test/watch/only.webm") == 0
          && action.media_kind == MEDIA_DISCOVERY_WEBM
          && action.body_length == 0);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

/* A player set up from an inline script names its renditions only there.
   Those references join the candidate list behind the markup's, through
   the same URL resolution and media-src policy as every other. */
static int test_page_video_script_candidates(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.session_cache_limit = 256u * 1024u;
    config.maximum_document_bytes = 64u * 1024u;
    config.tile_capacity = 2;
    config.javascript.enabled = true;
    char error[256] = {0};
    char alternates[1024];
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    ControllerAction action;

    /* The element's MP4 may be refused for its size; the HLS master in the
       player call (escaped slashes) is the fallback. */
    static const char player_call[] =
        "<!doctype html><title>Player call</title><body>"
        "<video controls width=320 height=180>"
        "<source src=/clip/clip-480.mp4 type=video/mp4></video>"
        "<script>window.stage && stage.setStream("
        "'https:\\/\\/video.test\\/clip\\/hls\\/master.m3u8');</script>"
        "</body>";
    CHECK(activate_page_video(
              engine, "https://video.test/watch/8", player_call, &action)
          && strcmp(action.url, "https://video.test/clip/clip-480.mp4") == 0
          && action.media_kind == MEDIA_DISCOVERY_MP4);
    media_action_alternates(&action, alternates, sizeof(alternates));
    CHECK(strcmp(alternates,
                 "2:https://video.test/clip/hls/master.m3u8") == 0);

    /* media-src admits the page's own origin only: the CDN stream is never
       a candidate, the same-origin file is. */
    static const char guarded[] =
        "<!doctype html><title>Guarded</title><body>"
        "<video controls width=320 height=180></video>"
        "<script>window.stage && stage.setup({"
        "hls: \"https://cdn.video.test/clip/master.m3u8\","
        "mp4_low: \"/clip/clip-low.mp4\"});</script></body>";
    memset(&action, 0, sizeof(action));
    bool committed = browser_engine_commit_html(
        engine, "https://video.test/watch/9", guarded,
        sizeof(guarded) - 1u, true);
    static const char guarded_csp[] =
        "content-security-policy: media-src 'self'\n";
    committed = committed
        && tilefinch_csp_parse_response_headers(
            &browser_engine_navigation(engine)->page.document
                 .content_security_policy,
            "https://video.test/watch/9", guarded_csp,
            sizeof(guarded_csp) - 1u, false);
    CHECK(committed && browser_engine_focus_move(engine, true)
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_MEDIA
          && strcmp(action.url, "https://video.test/clip/clip-low.mp4") == 0
          && action.body_length == 0);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

static int test_page_video_data_candidate_activation(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.session_cache_limit = 256u * 1024u;
    config.maximum_document_bytes = 64u * 1024u;
    config.tile_capacity = 2;
    config.javascript.enabled = true;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    static const char page[] =
        "<!doctype html><title>Media data</title><body>"
        "<video controls width=320 height=180></video>"
        "<script>var mediaDefinition=["
        "{\"quality\":720,\"videoUrl\":\"/movie-720.mp4\"},"
        "{\"quality\":240,\"videoUrl\":\"/movie-240.mp4\"},"
        "{\"quality\":144,\"videoUrl\":\"/movie-144.mp4\"}];"
        "</script></body>";
    ControllerAction action = {0};
    CHECK(engine != NULL
          && browser_engine_commit_html(
                 engine, "https://media-data.test/path/page.html", page,
                 sizeof(page) - 1u, true)
          && browser_engine_focus_move(engine, true)
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_MEDIA
          && strcmp(action.url,
                    "https://media-data.test/movie-240.mp4") == 0
          && browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

/* Video pages often list related videos next to the player: hover
   previews in data attributes, a carousel's preview clips in a JSON blob,
   the next video in the player's own configuration. Activation plays the
   page's own video: an ID from the page's address in the path, or the
   player's container, outranks preview and related-video references, which
   still play when nothing else is offered. */
static int test_page_video_prefers_own_video(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.session_cache_limit = 256u * 1024u;
    config.maximum_document_bytes = 64u * 1024u;
    config.tile_capacity = 2;
    config.javascript.enabled = true;
    char error[256] = {0};
    char alternates[1024];
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    ControllerAction action;

    /* The page's own video is only in the player's setup call. Related
       previews sit in a separate JSON blob, in data-preview attributes and
       in thumbnails' data-src, and come first in markup order. */
    static const char own_in_config[] =
        "<!doctype html><head><title>Watch</title>"
        "<link rel=canonical href='https://video.test/watch/123456/'>"
        "<meta property=og:type content=video.other></head><body>"
        "<div class=player><div class=stage>"
        "<video controls width=320 height=180></video></div>"
        "<script>window.player && player.setup({sources:[{label:'480p',"
        "file:\"https:\\/\\/media.test\\/v\\/123456\\/clip-480.mp4\"}],"
        "nextVideo:{url:'/watch/222222/',"
        "video:'https://media.test/v/222222/clip-240.mp4'}});</script>"
        "</div>"
        "<script type=application/json>{\"items\":[{\"url\":"
        "\"/watch/333333/\",\"preview\":"
        "\"https://media.test/v/333333/clip-240.mp4\"}]}</script>"
        "<ul class=related-videos><li><a href=/watch/444444/ "
        "data-preview='https://media.test/v/444444/hover-240.mp4'>"
        "<img class=thumb alt='' "
        "data-src='https://media.test/v/444444/clip-240.mp4'></a></li></ul>"
        "</body>";
    CHECK(activate_page_video(
              engine, "https://video.test/watch/123456/", own_in_config,
              &action)
          && strcmp(action.url,
                    "https://media.test/v/123456/clip-480.mp4") == 0
          && action.media_kind == MEDIA_DISCOVERY_MP4);
    /* og:type=video alone declares no URL of its own: the page-load
       markup scan behind it would have put a preview first. */
    media_action_alternates(&action, alternates, sizeof(alternates));
    CHECK(alternates[0] == '\0');

    /* A page offering only previews still plays one, by the ordinary
       quality policy. */
    static const char only_previews[] =
        "<!doctype html><title>Previews</title><body>"
        "<video controls width=320 height=180></video>"
        "<script type=application/json>{\"related\":["
        "{\"preview\":\"https://media.test/previews/555555/a-480.mp4\"},"
        "{\"preview\":\"https://media.test/previews/666666/b-360.mp4\"}]}"
        "</script></body>";
    CHECK(activate_page_video(
              engine, "https://video.test/watch/123456/", only_previews,
              &action)
          && strcmp(action.url,
                    "https://media.test/previews/666666/b-360.mp4") == 0);

    /* No markers at all: an earlier reference to another video loses to
       the one whose path carries the page's ID, whatever their qualities. */
    static const char id_match[] =
        "<!doctype html><title>IDs</title><body>"
        "<video controls width=320 height=180></video>"
        "<script>window.rail = {a: 'https://media.test/v/777777/c-360.mp4'};"
        "</script>"
        "<script>window.player && player.load("
        "'https://media.test/v/123456/c-720.mp4');</script></body>";
    CHECK(activate_page_video(
              engine, "https://video.test/watch/123456/", id_match, &action)
          && strcmp(action.url,
                    "https://media.test/v/123456/c-720.mp4") == 0);

    /* A slug in the page's address identifies its video the same way. */
    static const char slug_match[] =
        "<!doctype html><title>Slugs</title><body>"
        "<video controls width=320 height=180></video>"
        "<div data-src='https://media.test/clips/other-clip-name-360.mp4'>"
        "</div>"
        "<div data-src='https://media.test/clips/my-garden-tour-720.mp4'>"
        "</div></body>";
    CHECK(activate_page_video(
              engine, "https://video.test/videos/my-garden-tour.html",
              slug_match, &action)
          && strcmp(action.url,
                    "https://media.test/clips/my-garden-tour-720.mp4") == 0);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

typedef struct {
    const char *url;
    const char *content_type;
    const char *body;
    /* One extra response header line ("name: value"), or NULL. */
    const char *header;
} JsonMediaRecord;

#define JSON_MEDIA_RECORD_LIMIT 16u

static bool write_json_media_replay(
    char directory[128], const JsonMediaRecord *records, size_t count)
{
    /* mkdtemp's template: six trailing 'X's. */
    char template_suffix[7];
    memset(template_suffix, 'X', 6u);
    template_suffix[6] = '\0';
    snprintf(directory, 128, "/tmp/tilefinch-json-media-%s",
             template_suffix);
    if (mkdtemp(directory) == NULL) return false;
    bool ok = true;
    for (size_t i = 0; ok && i < count; i++) {
        char path[192];
        size_t length = strlen(records[i].body);
        snprintf(path, sizeof(path), "%s/%04zu.body", directory, i);
        FILE *body = fopen(path, "wb");
        ok = body != NULL
            && fwrite(records[i].body, 1, length, body) == length;
        if (body != NULL) ok = fclose(body) == 0 && ok;
        uint64_t hash = UINT64_C(14695981039346656037);
        for (size_t at = 0; at < length; at++) {
            hash ^= (unsigned char) records[i].body[at];
            hash *= UINT64_C(1099511628211);
        }
        snprintf(path, sizeof(path), "%s/%04zu.meta", directory, i);
        FILE *meta = ok ? fopen(path, "wb") : NULL;
        ok = meta != NULL && fprintf(
            meta,
            "psp-http-trace=10\ncookie-values=redacted\n"
            "method=GET\nurl=%s\nlogical-request-url=%s\nsuccess=1\n"
            "async-delay-pumps=0\nexternal-cancel=0\n"
            "transport-timeout=0\nredirect-origin-tainted=0\nerror=\n"
            "request-body-length=0\n"
            "request-body-hash=cbf29ce484222325\nrequest-content-type=\n"
            "request-cookie-bytes=0\nrequest-has-cf-clearance=0\n"
            "request-extra-header-bytes=0\nrequest-extra-header-shape=\n"
            "request-allow-http-errors=1\nrequest-enforce-cors=0\n"
            "request-redirect-same-origin-only=0\n"
            "request-cors-cached-response-validated=0\n"
            "request-if-none-match=\nrequest-if-modified-since=\n"
            "request-referer=\nrequest-origin=\nrequest-accept=\n"
            "request-sec-fetch-dest=\nrequest-sec-fetch-mode=\n"
            "request-sec-fetch-site=\nrequest-send-client-hints=0\n"
            "request-client-hint-tokens=\nrequest-client-hint-origin=\n"
            "request-send-low-client-hints=1\nrequest-sec-fetch-user=0\n"
            "request-upgrade-insecure=0\nrequest-user-agent=\n"
            "request-diagnostic-mobile-safari=0\nrequest-credentials=0\n"
            "request-credential-origin=\nrequest-initiator-url=\n"
            "request-referrer-source=\nrequest-referrer-policy=\n"
            "status=200\nlength=%zu\nresponse-body-hash=%016llx\n"
            "effective-url=%s\ncontent-type=%s\netag=\nlast-modified=\n"
            "cf-mitigated=\naccept-ch=\ncritical-ch=\nserver=fixture\n"
            "cf-ray=\nresponse-referrer-policy-metadata-valid=1\n"
            "response-referrer-policy-present=0\n"
            "response-referrer-policy=\n"
            "response-security-headers-truncated=0\n"
            "response-header-count=%d\nset-cookie-count=0\n"
            "response-header-0=content-type: %s\n",
            records[i].url, records[i].url, length,
            (unsigned long long) hash, records[i].url,
            records[i].content_type, records[i].header == NULL ? 1 : 2,
            records[i].content_type) > 0;
        if (ok && records[i].header != NULL)
            ok = fprintf(meta, "response-header-1=%s\n",
                         records[i].header) > 0;
        if (meta != NULL) ok = fclose(meta) == 0 && ok;
    }
    char path[192];
    snprintf(path, sizeof(path), "%s/trace.meta", directory);
    FILE *clock = ok ? fopen(path, "wb") : NULL;
    ok = clock != NULL
        && fprintf(clock, "psp-http-trace-clock=1\norigin-ms=1000\n") > 0;
    if (clock != NULL) ok = fclose(clock) == 0 && ok;
    return ok;
}

static void remove_json_media_replay(const char *directory, size_t count)
{
    char path[192];
    for (size_t i = 0; i < count; i++) {
        snprintf(path, sizeof(path), "%s/%04zu.body", directory, i);
        (void) unlink(path);
        snprintf(path, sizeof(path), "%s/%04zu.meta", directory, i);
        (void) unlink(path);
    }
    snprintf(path, sizeof(path), "%s/trace.meta", directory);
    (void) unlink(path);
    (void) rmdir(directory);
}

/* Loads a replayed page whose script fetches `endpoint`, lets the fetch
   complete, and activates its video. Reports how many requests the
   activation itself issued. */
static bool json_media_activate(
    BrowserEngine *engine, const char *url, ControllerAction *action,
    size_t *activation_requests, bool *remembered)
{
    memset(action, 0, sizeof(*action));
    if (!browser_engine_load_url(engine, url, true)) return false;
    for (unsigned step = 0; step < 32u; step++)
        (void) browser_engine_advance_runtime(engine, 16, 16, NULL);
    NavigationSession *navigation = browser_engine_navigation(engine);
    *remembered = navigation->page.document.media_json_responses[0] != NULL;
    FetchTraceReplayStats before = {0}, after = {0};
    (void) fetch_trace_replay_stats(&before);
    bool activated = browser_engine_focus_move(engine, true)
        && browser_engine_activate(engine, action)
        && action->type == CONTROLLER_ACTION_MEDIA;
    (void) fetch_trace_replay_stats(&after);
    *activation_requests = after.request_count - before.request_count;
    return activated;
}

#define JSON_MEDIA_PAGE(endpoint_) \
    "<!doctype html><title>Watch</title><body><div class=player>" \
    "<video controls width=320 height=180></video>" \
    "<script>var player={mediaDefinitions:[{format:'mp4'," \
    "videoUrl:'" endpoint_ "'}]};fetch('" endpoint_ "')" \
    ".then(function(r){return r.text()}).then(function(t){" \
    "document.title='fetched '+t.length})</script></div>" \
    "<ul class=related><li><img class=thumb alt='' " \
    "data-src='https://media.test/v/777777/clip-360.mp4'></li></ul>" \
    "</body>"
#define JSON_MEDIA_PREVIEW "https://media.test/v/777777/clip-360.mp4"
#define JSON_MEDIA_RENDITIONS \
    "[{\"quality\":\"720\",\"videoUrl\":\"https:\\/\\/cdn.test\\/v\\/a.mp4\"," \
    "\"format\":\"mp4\",\"defaultQuality\":false}," \
    "{\"videoUrl\":\"https://cdn.test/v/b.mp4\",\"quality\":\"480\"," \
    "\"format\":\"mp4\"}," \
    "{\"format\":\"mp4\",\"quality\":240," \
    "\"videoUrl\":\"https://cdn.test/v/c.mp4\"}]"

/* Two scriptless videos sharing a source, but not a track list. */
static int test_page_track_playback(void)
{
    const char *url = "https://media.test/page.html";
    static const JsonMediaRecord records[] = {
        {"https://media.test/captions/en.vtt", "text/vtt",
         "WEBVTT\n\n00:00.000 --> 00:02.000\nFirst cue\n\n", NULL},
        {"https://media.test/captions/fr.vtt", "text/html",
         "An HTML error page\n\n00:00.000 --> 00:02.000\nNot a cue\n", NULL}
    };
    char directory[128] = {0}, error[256] = {0};
    CHECK(write_json_media_replay(directory, records, 2u)
          && fetch_trace_replay_begin_response_keyed(directory, error, sizeof(error)));
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.session_cache_limit = 256u * 1024u;
    config.tile_capacity = 2;
    config.javascript.enabled = false;
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    static const char page[] =
        "<!doctype html><base href=/captions/><body>"
        "<video controls src=/clip.mp4>"
        "<track src=metadata.vtt kind=metadata>"
        "<track src=//other.test/not-admitted.vtt>"
        "<track src=fr.vtt srclang=fr>"
        "<track kind=CAPTIONS label='English CC' src=en.vtt default>"
        "</video><video controls src=/clip.mp4>"
        "<track kind=subtitles src=another.vtt label=Other></video>";
    ControllerAction action;
    CHECK(engine && browser_engine_commit_html(engine, url, page, sizeof(page)-1u, true)
          && browser_engine_focus_move(engine, true)
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_MEDIA && !action.media_node_handle);
    PageCaptions *tracks = page_captions_collect(engine, action.media_node_handle);
    CHECK(tracks);
    Budget *budget = browser_engine_budget(engine);
    MediaCaptionSelection selection = {0};
    char selected_id[MEDIA_TRACK_ID_CAPACITY];
    page_captions_publish(tracks, &selection, selected_id);
    CHECK(selection.count == 2 && selection.selected == 1
          && !strcmp(selection.url, records[0].url)
          && !strcmp(selection.tracks[0].language, "fr")
          && !strcmp(selection.tracks[1].label, "English CC")
          && !strcmp(selection.tracks[1].id, selected_id));
    CHECK(browser_engine_focus_move(engine, true)
          && browser_engine_activate(engine, &action));
    PageCaptions *other = page_captions_collect(engine, action.media_node_handle);
    CHECK(other && !page_captions_match(tracks, other));
    page_captions_publish(other, &selection, selected_id);
    CHECK(selection.count == 1 && selection.selected == -1
          && !selection.url[0] && !selected_id[0]
          && !strcmp(selection.tracks[0].label, "Other"));
    page_captions_destroy(other);
    budget_inject_failure_after(budget, 0);
    CHECK(!page_captions_collect(engine, 0));
    budget_clear_failure_injection(budget);
    BrowserSession *session = browser_engine_session(engine);
    CHECK(!page_captions_select(tracks, 2) && page_captions_select(tracks, -1));
    page_captions_publish(tracks, &selection, selected_id);
    CHECK(!selection.url[0] && !selected_id[0]);
    CHECK(page_captions_select(tracks, 1));
    page_captions_publish(tracks, &selection, selected_id);
    CHECK(selection.selected == 1 && selected_id[0] && selection.url[0]);
    page_captions_publish(NULL, &selection, selected_id);
    CHECK(!selection.count && selection.selected == -1
          && !selection.url[0] && !selected_id[0]);
    /* Abort a pending request, fail parsing another, then retry successfully.
       Only scheduler-accepted bytes can be published. */
    for (int attempt = 0; attempt < 3; attempt++) {
        WebVttBuilder *builder = webvtt_builder_create(budget, 0);
        CHECK(builder && page_captions_select(tracks, attempt == 1 ? 0 : 1));
        budget_inject_failure_after(budget, 0);
        CHECK(!page_captions_start(tracks, session, url, NULL, builder));
        budget_clear_failure_injection(budget);
        CHECK(page_captions_start(tracks, session, url, NULL, builder));
        if (!attempt) {
            page_captions_cancel(tracks);
            webvtt_builder_destroy(builder);
            continue;
        }
        bool complete = false, ok = false;
        size_t received = 0;
        for (unsigned pump = 0; pump < 64 && !complete; pump++) {
            size_t previous = received;
            complete = page_captions_pump(tracks, 8u, &received, &ok);
            CHECK(received >= previous && received - previous <= 8u);
        }
        CHECK(complete && ok == (attempt == 2));
        if (!ok) {
            webvtt_builder_destroy(builder);
            continue;
        }
        WebVttDocument *doc = webvtt_builder_finish(builder);
        size_t cursor = 0;
        const char *cue = webvtt_text_at(doc, 0, &cursor);
        CHECK(cue && !strcmp(cue, "First cue"));
        webvtt_destroy(doc);
    }
    page_captions_destroy(tracks);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    fetch_trace_end();
    remove_json_media_replay(directory, 2);
    return 0;
}

/* Many players fetch their rendition list as JSON from their own origin:
   the page names only the endpoint. Activation reads the rendition lists
   the page's own scripts fetched (never fetching anything itself), with
   the ordinary URL resolution, CSP media-src check and quality policy. A
   non-JSON response is never remembered, and page-load discovery never
   reads what was. */
static int test_page_video_json_renditions(void)
{
    static char oversized[96u * 1024u + 512u];
    int used = snprintf(oversized, sizeof(oversized),
        "[{\"quality\":\"240\",\"videoUrl\":\"https://cdn.test/v/c.mp4\","
        "\"pad\":\"");
    CHECK(used > 0);
    memset(oversized + used, 'x', 96u * 1024u);
    memcpy(oversized + used + 96u * 1024u, "\"}]", 4u);
    const JsonMediaRecord records[] = {
        {"https://video.test/watch/1/", "text/html",
         JSON_MEDIA_PAGE("https://video.test/media/mp4/?s=one"), NULL},
        {"https://video.test/media/mp4/?s=one",
         "application/json; charset=utf-8", JSON_MEDIA_RENDITIONS, NULL},
        /* Root-relative files whose kind only a format key names; the
           endpoint's address carries the page's ID. */
        {"https://video.test/watch/123456/", "text/html",
         JSON_MEDIA_PAGE("/api/video/123456/sources"), NULL},
        {"https://video.test/api/video/123456/sources", "application/json",
         "{\"id\":123456,\"renditions\":[{\"label\":\"360p\","
         "\"file\":\"/stream/q360\",\"type\":\"video/mp4\"},"
         "{\"label\":\"240p\",\"file\":\"/stream/q240\","
         "\"type\":\"video/mp4\"}]}", NULL},
        {"https://video.test/watch/3/", "text/html",
         JSON_MEDIA_PAGE("https://api.test/media/mp4/?s=three"), NULL},
        {"https://api.test/media/mp4/?s=three", "application/json",
         JSON_MEDIA_RENDITIONS, "access-control-allow-origin: *"},
        {"https://video.test/watch/4/", "text/html",
         JSON_MEDIA_PAGE("/media/mp4/?s=four"),
         "content-security-policy: media-src https://media.test"},
        {"https://video.test/media/mp4/?s=four", "application/json",
         JSON_MEDIA_RENDITIONS, NULL},
        {"https://video.test/watch/5/", "text/html",
         JSON_MEDIA_PAGE("/media/mp4/?s=five"), NULL},
        {"https://video.test/media/mp4/?s=five", "application/json",
         oversized, NULL},
        {"https://video.test/watch/6/", "text/html",
         JSON_MEDIA_PAGE("/media/mp4/?s=six"), NULL},
        {"https://video.test/media/mp4/?s=six", "application/javascript",
         "setup(" JSON_MEDIA_RENDITIONS ")", NULL},
        /* Qualities named by the keys the renditions sit under, and an HLS
           stream beside the files. */
        {"https://video.test/watch/7/", "text/html",
         JSON_MEDIA_PAGE("/xhr/video/7"), NULL},
        {"https://video.test/xhr/video/7", "application/json",
         "{\"sources\":{\"mp4\":{\"720p HD\":{\"src\":"
         "\"https://cdn.test/s/x7.mp4\"},\"240p\":{\"src\":"
         "\"https://cdn.test/s/x2.mp4\"}},\"hls\":{\"auto\":{\"src\":"
         "\"https://cdn.test/s/master.m3u8\"}}}}", NULL},
    };
    const size_t count = sizeof(records) / sizeof(records[0]);
    CHECK(count <= JSON_MEDIA_RECORD_LIMIT);
    char directory[128] = {0}, error[256] = {0};
    CHECK(write_json_media_replay(directory, records, count)
          && fetch_trace_replay_begin_response_keyed(
                 directory, error, sizeof(error)));
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.session_cache_limit = 256u * 1024u;
    config.tile_capacity = 2;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    ControllerAction action;
    size_t requests = 0;
    bool remembered = false;

    /* The page names only its endpoint; the rendition list ranks above a
       related video's preview, and its 240p rendition wins by the quality
       key, whatever the key order or the URL says. */
    CHECK(json_media_activate(engine, "https://video.test/watch/1/",
                              &action, &requests, &remembered)
          && remembered && requests == 0u
          && strcmp(action.url, "https://cdn.test/v/c.mp4") == 0
          && action.media_kind == MEDIA_DISCOVERY_MP4);
    /* Page-load discovery never reads the remembered responses. */
    NavigationSession *navigation = browser_engine_navigation(engine);
    char found[512];
    CHECK(media_discover_document_candidate(
              &navigation->page.document, found, sizeof(found), NULL)
          && strcmp(found, JSON_MEDIA_PREVIEW) == 0);
    /* The memo is an optional cache: it yields when the Budget needs
       room. */
    Budget *budget = browser_engine_budget(engine);
    (void) budget_make_room(budget, budget->limit);
    CHECK(navigation->page.document.media_json_responses[0] == NULL);

    /* A format key names the kind of a suffix-less, root-relative file. */
    CHECK(json_media_activate(engine, "https://video.test/watch/123456/",
                              &action, &requests, &remembered)
          && remembered && requests == 0u
          && strcmp(action.url, "https://video.test/stream/q240") == 0
          && action.media_kind == MEDIA_DISCOVERY_MP4);

    /* A cross-origin response the page may read is remembered too, and
       activation fetches nothing itself. */
    CHECK(json_media_activate(engine, "https://video.test/watch/3/",
                              &action, &requests, &remembered)
          && remembered && requests == 0u
          && strcmp(action.url, "https://cdn.test/v/c.mp4") == 0);

    /* The page's CSP media-src refuses the rendition's host. */
    CHECK(!json_media_activate(engine, "https://video.test/watch/4/",
                               &action, &requests, &remembered)
          && remembered && strstr(action.url, "cdn.test") == NULL);

    /* A body past 64 KiB is read to its first 256 KiB; a non-JSON body
       is ignored. */
    CHECK(json_media_activate(engine, "https://video.test/watch/5/",
                              &action, &requests, &remembered)
          && remembered
          && strcmp(action.url, "https://cdn.test/v/c.mp4") == 0);
    CHECK(json_media_activate(engine, "https://video.test/watch/6/",
                              &action, &requests, &remembered)
          && !remembered
          && strcmp(action.url, JSON_MEDIA_PREVIEW) == 0);

    char alternates[1024];
    CHECK(json_media_activate(engine, "https://video.test/watch/7/",
                              &action, &requests, &remembered)
          && remembered
          && strcmp(action.url, "https://cdn.test/s/x2.mp4") == 0);
    media_action_alternates(&action, alternates, sizeof(alternates));
    CHECK(strcmp(alternates, "2:https://cdn.test/s/master.m3u8") == 0);

    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    fetch_trace_end();
    remove_json_media_replay(directory, count);
    return 0;
}

#define EMBED_HOP_PAGE(id_) \
    "<!doctype html><title>Watch</title><meta property=og:title " \
    "content=\"Clip " id_ "\"><meta name=twitter:player " \
    "content=https://player.test/embed/" id_ "><body><p>Story</p>" \
    "<video controls width=320 height=180></video></body>"
#define EMBED_HOP_PLAYER(id_) \
    "<!doctype html><title>Player</title><body><script>" \
    "fetch('https://cdn.test/measurements/" id_ "-1555KB.ts')" \
    ".then(function(r){return r.text()}).then(function(){" \
    "return fetch('https://api.test/related?id=" id_ "')})" \
    ".then(function(r){return r.text()}).then(function(){" \
    "return fetch('https://api.test/v1/play/" id_ "')})" \
    ".then(function(r){return r.text()}).then(function(t){" \
    "document.title='fetched '+t.length})</script></body>"
#define EMBED_HOP_ALLOW "access-control-allow-origin: *"

static BrowserEmbedHopStatus embed_hop_run(
    BrowserEngine *engine, ControllerAction *action, unsigned steps)
{
    BrowserEmbedHopStatus status = BROWSER_EMBED_HOP_NONE;
    for (unsigned step = 0; step < steps; step++) {
        (void) browser_engine_advance_runtime(engine, 16, 16, NULL);
        status = browser_engine_embed_hop_poll(engine, action);
        if (status != BROWSER_EMBED_HOP_WAITING) break;
    }
    return status;
}

/* The embed hop: a page with nothing playable that declares a player page
   offers it from the declared-video card and from its <video>; executing
   that navigation loads the player page, and the first stream its own
   requests name (identity-matched; never a bandwidth-test download or a
   related video) is handed over as a page-video action. Closing the
   player goes Back to the page; a player page that names nothing playable
   times out (and Back restores the page too); any other navigation ends
   the hop. */
static int test_embed_hop_flow(void)
{
    const JsonMediaRecord records[] = {
        {"https://news.test/watch/1/", "text/html", EMBED_HOP_PAGE("abc123"),
         NULL},
        {"https://player.test/embed/abc123", "text/html",
         EMBED_HOP_PLAYER("abc123"), NULL},
        {"https://cdn.test/measurements/abc123-1555KB.ts", "video/mp2t",
         "G@\x11\x10" "abc123 m3u8 mp4 .m3u8 binary-ish payload",
         EMBED_HOP_ALLOW},
        {"https://api.test/related?id=abc123", "application/json",
         "[{\"id\":\"777777\",\"hls\":\"https://cdn.test/777777/index.m3u8\"}]",
         EMBED_HOP_ALLOW},
        {"https://api.test/v1/play/abc123", "application/json",
         "{\"data\":\"https:\\/\\/cdn.test\\/live\\/abc123\\/index.m3u8"
         "?token=t\\u0026e=9\"}", EMBED_HOP_ALLOW},
        {"https://news.test/watch/2/", "text/html", EMBED_HOP_PAGE("zzz999"),
         NULL},
        {"https://player.test/embed/zzz999", "text/html",
         EMBED_HOP_PLAYER("zzz999"), NULL},
        {"https://cdn.test/measurements/zzz999-1555KB.ts", "video/mp2t",
         "G@\x11\x10" "zzz999", EMBED_HOP_ALLOW},
        {"https://api.test/related?id=zzz999", "application/json",
         "[{\"id\":\"888888\",\"mp4\":\"https://cdn.test/888888.mp4\"}]",
         EMBED_HOP_ALLOW},
        {"https://api.test/v1/play/zzz999", "application/json",
         "{\"state\":\"offline\",\"poster\":\"https://cdn.test/p.jpg\","
         "\"error\":\"https://cdn.test/static/error.mp4\"}", EMBED_HOP_ALLOW},
        {"https://news.test/other/", "text/html",
         "<!doctype html><title>Other</title><p>Other page</p>", NULL},
    };
    const size_t count = sizeof(records) / sizeof(records[0]);
    CHECK(count <= JSON_MEDIA_RECORD_LIMIT);
    char directory[128] = {0}, error[256] = {0};
    CHECK(write_json_media_replay(directory, records, count)
          && fetch_trace_replay_begin_response_keyed(
                 directory, error, sizeof(error)));
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.session_cache_limit = 256u * 1024u;
    config.tile_capacity = 2;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    browser_engine_test_set_recovery_time_us(1000000u);
    ControllerAction action;
    char url[NAVIGATION_URL_LIMIT];

    /* The card's Play and the page's own <video> both offer the hop. */
    CHECK(browser_engine_load_url(engine, "https://news.test/watch/1/", true));
    BrowserController *controller = browser_engine_controller(engine);
    memset(&action, 0, sizeof(action));
    CHECK(controller_build_document_media_action(controller, &action)
          && action.type == CONTROLLER_ACTION_NAVIGATE && action.embed_hop
          && strcmp(action.url, "https://player.test/embed/abc123") == 0);
    memset(&action, 0, sizeof(action));
    CHECK(browser_engine_focus_move(engine, true)
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_NAVIGATE && action.embed_hop
          && strcmp(action.url, "https://player.test/embed/abc123") == 0
          && !browser_engine_embed_hop_active(engine));

    /* The player page loads with the player-page blocklist for its own
       requests only, and hands over its own stream. */
    CHECK(browser_engine_execute_action(engine, &action, 4u * MIB, 20000)
          && browser_engine_embed_hop_active(engine)
          && browser_engine_current_entry(engine, url, sizeof(url), NULL)
          && strcmp(url, "https://player.test/embed/abc123") == 0);
    ContentBlockerMetrics blocker = {0};
    CHECK(browser_engine_content_blocker_metrics(engine, &blocker));
    CHECK(embed_hop_run(engine, &action, 64u) == BROWSER_EMBED_HOP_READY
          && action.type == CONTROLLER_ACTION_MEDIA
          && action.media_kind == MEDIA_DISCOVERY_HLS
          && strcmp(action.url, "https://cdn.test/live/abc123/index.m3u8"
                                "?token=t&e=9") == 0
          && action.body_length == 0u
          && browser_engine_embed_hop_poll(engine, &action)
                 == BROWSER_EMBED_HOP_PLAYING);
    /* The player closed: Back restores the page. */
    CHECK(browser_engine_embed_hop_take_return(engine)
          && !browser_engine_embed_hop_active(engine)
          && browser_engine_history_move(engine, false)
          && browser_engine_current_entry(engine, url, sizeof(url), NULL)
          && strcmp(url, "https://news.test/watch/1/") == 0
          && browser_engine_page_loaded(engine));

    /* The stream answers that it is offline (its open failed with a
       STREAM OFFLINE OR NOT AVAILABLE failure, as engine text or as the
       panel's headline): the hop ends, as the timeout does, and Back
       restores the page. A format refusal keeps the hop and its panel. */
    static const char *const unavailable[] = {
        "HLS response authority refused (HTTP 404)",
        "STREAM OFFLINE OR NOT AVAILABLE\nHTTP 404"
    };
    for (size_t at = 0; at < 2u; at++) {
        memset(&action, 0, sizeof(action));
        CHECK(controller_build_document_media_action(
                  browser_engine_controller(engine), &action)
              && action.embed_hop
              && browser_engine_execute_action(
                     engine, &action, 4u * MIB, 20000)
              && embed_hop_run(engine, &action, 64u)
                     == BROWSER_EMBED_HOP_READY
              && !browser_engine_embed_hop_take_unavailable(
                     engine, "PSP CAN'T PLAY THIS VIDEO FORMAT\n"
                             "Unsupported H.264 profile")
              && !browser_engine_embed_hop_take_unavailable(
                     engine, "HLS response authority refused (HTTP 403)")
              && browser_engine_embed_hop_poll(engine, &action)
                     == BROWSER_EMBED_HOP_PLAYING
              && browser_engine_embed_hop_take_unavailable(
                     engine, unavailable[at])
              && !browser_engine_embed_hop_active(engine)
              && !browser_engine_embed_hop_take_unavailable(
                     engine, unavailable[at])
              && browser_engine_history_move(engine, false)
              && browser_engine_current_entry(engine, url, sizeof(url), NULL)
              && strcmp(url, "https://news.test/watch/1/") == 0
              && browser_engine_page_loaded(engine));
    }

    /* A player page naming only a related video and an error clip: no
       hand-over, then the timeout, and Back. */
    CHECK(browser_engine_load_url(engine, "https://news.test/watch/2/", true));
    memset(&action, 0, sizeof(action));
    CHECK(controller_build_document_media_action(
              browser_engine_controller(engine), &action)
          && action.embed_hop
          && browser_engine_execute_action(engine, &action, 4u * MIB, 20000)
          && embed_hop_run(engine, &action, 48u)
                 == BROWSER_EMBED_HOP_WAITING);
    browser_engine_test_set_recovery_time_us(
        1000000u + BROWSER_EMBED_HOP_TIMEOUT_US - 1u);
    CHECK(browser_engine_embed_hop_poll(engine, &action)
          == BROWSER_EMBED_HOP_WAITING);
    browser_engine_test_set_recovery_time_us(
        1000000u + BROWSER_EMBED_HOP_TIMEOUT_US);
    CHECK(browser_engine_embed_hop_poll(engine, &action)
              == BROWSER_EMBED_HOP_TIMED_OUT
          && !browser_engine_embed_hop_active(engine)
          && browser_engine_history_move(engine, false)
          && browser_engine_current_entry(engine, url, sizeof(url), NULL)
          && strcmp(url, "https://news.test/watch/2/") == 0);

    /* Any other navigation ends a hop in progress. */
    memset(&action, 0, sizeof(action));
    CHECK(controller_build_document_media_action(
              browser_engine_controller(engine), &action)
          && browser_engine_execute_action(engine, &action, 4u * MIB, 20000)
          && browser_engine_embed_hop_active(engine)
          && browser_engine_load_url(engine, "https://news.test/other/", true)
          && !browser_engine_embed_hop_active(engine)
          && browser_engine_embed_hop_poll(engine, &action)
                 == BROWSER_EMBED_HOP_NONE);

    browser_engine_test_set_recovery_time_us(0u);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    fetch_trace_end();
    remove_json_media_replay(directory, count);
    return 0;
}

static lxb_dom_node_t *actionable_find_id(PocDocument *document,
                                          const char *identifier);

typedef struct { unsigned asks; bool leave; } EmbedHopDraftChoice;

static bool embed_hop_draft_choice(void *context)
{
    EmbedHopDraftChoice *choice = context;
    choice->asks++;
    return choice->leave;
}

/* Play on a page with an embedded player and a draft too long to record:
   answering Stay keeps the page as it was, scripts included, and ends the
   hop; answering Leave goes. (Before, the hop retired the page's realm
   before the question, so Stay kept a page whose scripts were gone.) */
static int test_embed_hop_draft_stay_keeps_scripts(void)
{
    const JsonMediaRecord records[] = {
        {"https://news.test/watch/1/", "text/html",
         "<!doctype html><title>Watch</title><meta property=og:title "
         "content=\"Clip abc123\"><meta name=twitter:player "
         "content=https://player.test/embed/abc123><body><p>Story</p>"
         "<textarea id=reply name=reply></textarea>"
         "<video controls width=320 height=180></video>"
         "<script>globalThis.alive=1</script></body>", NULL},
        {"https://player.test/embed/abc123", "text/html",
         EMBED_HOP_PLAYER("abc123"), NULL},
    };
    const size_t count = sizeof(records) / sizeof(records[0]);
    char directory[128] = {0}, error[256] = {0};
    CHECK(write_json_media_replay(directory, records, count)
          && fetch_trace_replay_begin_response_keyed(
                 directory, error, sizeof(error)));
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.session_cache_limit = 256u * 1024u;
    config.tile_capacity = 2;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    CHECK(browser_engine_load_url(engine, "https://news.test/watch/1/", true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    lxb_dom_node_t *reply = actionable_find_id(
        &navigation->page.document, "reply");
    char draft[200];
    memset(draft, 'd', sizeof(draft) - 1u);
    draft[sizeof(draft) - 1u] = '\0';
    CHECK(reply != NULL && navigation->page.runtime != NULL
          && browser_engine_focus_node(engine, reply)
          && browser_engine_replace_text(engine, draft, sizeof(draft) - 1u));
    ControllerAction action;
    memset(&action, 0, sizeof(action));
    CHECK(controller_build_document_media_action(
              browser_engine_controller(engine), &action)
          && action.type == CONTROLLER_ACTION_NAVIGATE && action.embed_hop);
    EmbedHopDraftChoice choice = {0};
    TilefinchPlatformServices dialog = {
        .context = &choice, .confirm_draft_loss = embed_hop_draft_choice};
    tilefinch_platform_set_services(&dialog);
    bool executed = browser_engine_execute_action(
        engine, &action, 4u * MIB, 20000);
    char url[NAVIGATION_URL_LIMIT];
    ScriptResult probe = {0};
    bool alive = navigation->page.runtime != NULL
        && script_runtime_evaluate_diagnostic(
               navigation->page.runtime,
               "if(globalThis.alive!==1)throw Error('realm lost')",
               "embed-hop-stay", &probe);
    if (executed || choice.asks != 1 || !alive
        || browser_engine_embed_hop_active(engine))
        fprintf(stderr, "embed hop stay: executed=%d asks=%u runtime=%p "
                "alive=%d hop=%d\n", executed, choice.asks,
                (void *) navigation->page.runtime, alive,
                browser_engine_embed_hop_active(engine));
    CHECK(!executed && choice.asks == 1 && alive
          && !browser_engine_embed_hop_active(engine)
          && browser_engine_current_entry(engine, url, sizeof(url), NULL)
          && strcmp(url, "https://news.test/watch/1/") == 0);
    CHECK(!browser_engine_begin_navigation_action(engine, &action, 4u * MIB, 20000)
          && browser_engine_navigation_failure_code(engine) == TILEFINCH_DIAGNOSTIC_CANCELLED
          && !browser_engine_navigation_pending(engine) && choice.asks == 2);
    choice.leave = true;
    CHECK(browser_engine_execute_action(engine, &action, 4u * MIB, 20000)
          && choice.asks == 3 && browser_engine_embed_hop_active(engine)
          && browser_engine_current_entry(engine, url, sizeof(url), NULL)
          && strcmp(url, "https://player.test/embed/abc123") == 0);
    tilefinch_platform_set_services(NULL);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    fetch_trace_end();
    remove_json_media_replay(directory, count);
    return 0;
}

/* The device case behind the declared media card on a page that keeps
   running: a network (streamed) load whose head declares an HLS
   VideoObject, whose application stays busy (a timer), some of whose
   chunks fail to load (dynamic_scripts_failed, so the page counts as
   degraded although its realm runs), and whose player mounts a laid-out
   <video> with no source beside the declared poster image. The card must
   be the synthetic one at body top (the live page's poster is not
   wrapped, and its sourceless video does not stand in for the card), the
   first Down from no focus lands on it, and Play opens the stream. The
   frontend's order is followed: asked at commit, then after each runtime
   turn while deferred. */
#define BUSY_PAGE \
    "<!doctype html><html><head><title>Busy</title>" \
    "<script type=\"application/ld+json\">{\"@type\":\"VideoObject\"," \
    "\"contentUrl\":\"https://media.talk.test/busy.m3u8\"}</script>" \
    "</head><body><a href=\"/\">Home</a><p>Busy page.</p><script>" \
    "setInterval(function(){document.title='Busy';},16);" \
    "fetch('https://talk.test/never.json');</script></body></html>"
/* Hold one record's answer for good: a fetch that never ends. */
static bool test_json_media_replay_delay(const char *directory, size_t index)
{
    char path[192];
    snprintf(path, sizeof(path), "%s/%04zu.meta", directory, index);
    FILE *file = fopen(path, "rb");
    if (file == NULL) return false;
    char meta[4096];
    size_t length = fread(meta, 1u, sizeof(meta) - 1u, file);
    fclose(file);
    meta[length] = '\0';
    const char *wanted = "async-delay-pumps=0\n";
    char *at = strstr(meta, wanted);
    if (at == NULL) return false;
    file = fopen(path, "wb");
    if (file == NULL) return false;
    bool ok = fwrite(meta, 1u, (size_t) (at - meta), file)
                  == (size_t) (at - meta)
        && fputs("async-delay-pumps=100000000\n", file) >= 0
        && fputs(at + strlen(wanted), file) >= 0;
    return fclose(file) == 0 && ok;
}

/* A parser-blocking <script src> is a request the browser thread blocks
   on, like a sync XHR or a module import: nothing it waits behind frees
   while it waits, because a PSP worker descriptor frees only when its
   owning scheduler is pumped. The replay lane stands in for the worker
   with the PSP's descriptors. Four page loads of another scheduler that
   nothing pumps while the parser waits (images, say) and the document's
   own stream, still arriving, hold all five descriptors ordinary page
   requests may use. The script still loads at once and the parse goes on:
   its speculative preload, which could not start, gives way, and the
   parser's request takes the slot and descriptor kept for blocking
   requests. Before, the preload wait ran to its deadline (5 s) and the
   request then waited out its timeout and failed (20 s in all). */
static int test_parser_blocking_script_beside_stuck_loads(void)
{
    enum { STUCK = 4, PAD = 256 * 1024 };
    static const char head[] =
        "<!doctype html><body><p>lane</p>"
        "<script src=\"https://lane.test/app.js\"></script>"
        "<script>globalThis.afterRan=globalThis.appRan===true</script>"
        "<p>after</p><!--";
    static const char tail[] = "--></body>";
    /* Long enough that the document is still arriving, and so still on its
       own descriptor, when the parser reaches the script. */
    static char page[sizeof(head) + PAD + sizeof(tail)];
    memcpy(page, head, sizeof(head) - 1u);
    memset(page + sizeof(head) - 1u, 'x', PAD);
    memcpy(page + sizeof(head) - 1u + PAD, tail, sizeof(tail));
    JsonMediaRecord records[STUCK + 2] = {
        {"https://lane.test/", "text/html", page, NULL},
        /* Not stored, so the speculative preload cannot answer the
           parser's own request. */
        {"https://lane.test/app.js", "text/javascript",
         "globalThis.appRan=true", "cache-control: no-store"},
    };
    static char stuck_urls[STUCK][64];
    for (size_t i = 0; i < STUCK; i++) {
        snprintf(stuck_urls[i], sizeof(stuck_urls[i]),
                 "https://lane.test/image-%zu.png", i);
        records[i + 2] = (JsonMediaRecord) {
            stuck_urls[i], "image/png", "png", NULL
        };
    }
    char directory[128] = {0}, error[256] = {0};
    CHECK(write_json_media_replay(directory, records, STUCK + 2u)
          && fetch_trace_replay_begin_response_keyed(
                 directory, error, sizeof(error)));
    TilefinchTestFaults *faults = tilefinch_test_faults();
    faults->replay_lane_worker_descriptors = true;
    faults->replay_lane_runs_page_hops = true;
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    CHECK(browser_config_apply_psp_app_defaults(&config));
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    NavigationSession *navigation = browser_engine_navigation(engine);
    FetchSchedulerDomain *domain = fetch_scheduler_domain_create(
        navigation->budget, STUCK);
    FetchScheduler *images = domain == NULL ? NULL
        : fetch_scheduler_create_in_domain(domain, STUCK, STUCK * 4096u);
    fetch_scheduler_domain_release(domain);
    CHECK(images != NULL
          && fetch_scheduler_enable_background_transport(images, true));
    static const FetchRequest image_request = {
        .method = "GET", .accept = "image/png",
        .credentials = FETCH_CREDENTIALS_OMIT
    };
    FetchTraceReplayStats before = {0}, held = {0};
    (void) fetch_trace_replay_stats(&before);
    uint64_t hops[STUCK] = {0};
    for (size_t i = 0; i < STUCK; i++) {
        hops[i] = fetch_scheduler_enqueue(images, stuck_urls[i],
                                          &image_request, 4096u, 30000);
        CHECK(hops[i] != 0);
    }
    (void) fetch_trace_replay_stats(&held);
    size_t on_worker = held.media_lane_request_count
        - before.media_lane_request_count;
    uint64_t started_us = tilefinch_platform_monotonic_time_us();
    bool loaded = browser_engine_load_url_with_limits(
        engine, "https://lane.test/", 4u * MIB, 4000, true);
    uint64_t elapsed_us = tilefinch_platform_monotonic_time_us() - started_us;
    navigation = browser_engine_navigation(engine);
    ScriptResult probe = {0};
    bool probed = navigation->page.runtime != NULL
        && script_runtime_evaluate_diagnostic(
            navigation->page.runtime,
            "globalThis.pocSummary=[globalThis.appRan===true,"
            "globalThis.afterRan===true].join()",
            "https://lane.test/probe.js", &probe);
    bool ok = loaded && probed && on_worker == STUCK
        && strcmp(probe.summary, "true,true") == 0
        && navigation->script_failed == 0u
        && elapsed_us < UINT64_C(1000000);
    fprintf(stderr,
            "parser-blocking script beside %d held loads (%zu on the "
            "worker): loaded=%d summary=%s failed=%zu in %llu us\n",
            STUCK, on_worker, loaded, probed ? probe.summary : "<none>",
            navigation->script_failed, (unsigned long long) elapsed_us);
    /* The held loads still finish once their owner pumps. */
    for (size_t i = 0; i < STUCK; i++) {
        FetchResult result = {0};
        bool success = false;
        for (unsigned turn = 0; turn < 64u
             && !fetch_scheduler_take(images, hops[i], &success, &result);
             turn++)
            (void) fetch_scheduler_pump(images, STUCK, 1);
        fetch_result_destroy(&result);
    }
    CHECK(fetch_scheduler_pending(images) == 0);
    fetch_scheduler_destroy(images);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    faults->replay_lane_worker_descriptors = false;
    faults->replay_lane_runs_page_hops = false;
    fetch_trace_end();
    remove_json_media_replay(directory, STUCK + 2u);
    CHECK(ok);
    return 0;
}

#define LIVE_PLAYER_PAGE \
    "<!doctype html><html><head><title>Talk</title>" \
    "<script type=\"application/ld+json\">{\"@context\":" \
    "\"https://schema.org\",\"@type\":\"VideoObject\"," \
    "\"name\":\"Talk fixture\"," \
    "\"thumbnailUrl\":\"https://talk.test/poster.jpg\"," \
    "\"contentUrl\":\"https://media.talk.test/master.m3u8\"}</script>" \
    "</head><body><header><a href=\"/\">Home</a></header><main>" \
    "<div id=player style=\"position:relative;width:320px;height:180px\">" \
    "<img src=\"https://talk.test/poster.jpg\" " \
    "style=\"position:absolute;left:0;top:0;width:320px;height:180px\">" \
    "</div><p>Talk transcript text.</p><a href=\"/next\">Next talk</a>" \
    "</main><script>" \
    "var v=document.createElement('video');" \
    "v.style.width='320px';v.style.height='180px';" \
    "document.getElementById('player').appendChild(v);" \
    "setInterval(function(){document.title='Talk';},40);" \
    "var s=document.createElement('script');" \
    "s.src='https://talk.test/chunk-missing.js';" \
    "document.head.appendChild(s);</script></body></html>"

static int test_declared_media_card_live_player(void)
{
    const JsonMediaRecord records[] = {
        {"https://talk.test/watch/", "text/html", LIVE_PLAYER_PAGE, NULL},
        {"https://talk.test/busy/", "text/html", BUSY_PAGE, NULL},
        {"https://talk.test/never.json", "application/json", "{}", NULL},
    };
    char directory[128] = {0}, error[256] = {0};
    CHECK(write_json_media_replay(directory, records, 3u)
          && test_json_media_replay_delay(directory, 2u)
          && fetch_trace_replay_begin_response_keyed(
                 directory, error, sizeof(error)));
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.session_cache_limit = 256u * 1024u;
    config.tile_capacity = 2;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    CHECK(browser_engine_load_url(engine, "https://talk.test/watch/", true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    /* Past the 250 ms wall settle, inside the 3 s cap: the tick window
       decides. */
    browser_engine_test_set_recovery_time_us(
        navigation->page.committed_us + 1000000u);
    BrowserDeclaredMediaCard card =
        browser_engine_prepare_declared_media_card(engine);
    for (size_t tick = 0u;
         card == BROWSER_DECLARED_MEDIA_CARD_DEFERRED && tick < 64u;
         tick++) {
        CHECK(browser_engine_advance_runtime(engine, 16u, 4u, NULL));
        card = browser_engine_prepare_declared_media_card(engine);
    }
    navigation = browser_engine_navigation(engine);
    PocDocument *document = &navigation->page.document;
    /* The device condition: degraded by failed chunks, still running. */
    CHECK(navigation->page.script_result.dynamic_scripts_failed != 0u
          && script_runtime_has_pending_author_work(navigation->page.runtime));
    lxb_dom_node_t *node = document->declared_video_card_node;
    size_t marker_length = 0u;
    const char *marker = node == NULL ? NULL : document_attribute(
        node, "data-tilefinch-declared-media-card", &marker_length);
    CHECK(card == BROWSER_DECLARED_MEDIA_CARD_INSTALLED
          && strcmp(browser_engine_declared_media_card_reason(engine),
                    "installed") == 0
          && node == document_body_node(document)->first_child
          && marker != NULL && marker_length == sizeof("synthetic") - 1u
          && memcmp(marker, "synthetic", marker_length) == 0);
    ControllerAction action;
    memset(&action, 0, sizeof(action));
    BrowserController *controller = browser_engine_controller(engine);
    CHECK(controller->focus_kind == CONTROLLER_FOCUS_NONE
          && browser_engine_focus_direction(engine, CONTROLLER_FOCUS_DOWN)
          && controller->focus_kind == CONTROLLER_FOCUS_CONTROL
          && navigation->page.layout.controls[controller->focus_index].node
                 == node
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_MEDIA
          && action.media_kind == MEDIA_DISCOVERY_HLS
          && strcmp(action.url, "https://media.talk.test/master.m3u8") == 0);

    /* A page that never goes quiet: a 16 ms timer and a fetch that never
       answers. The tick window cannot settle in time, so the wall-clock cap
       (3 s after commit) decides, with no further runtime turns needed. */
    CHECK(browser_engine_load_url(engine, "https://talk.test/busy/", true));
    navigation = browser_engine_navigation(engine);
    const uint64_t committed = navigation->page.committed_us;
    browser_engine_test_set_recovery_time_us(committed + 500000u);
    card = browser_engine_prepare_declared_media_card(engine);
    for (size_t tick = 0u; tick < 4u; tick++)
        CHECK(browser_engine_advance_runtime(engine, 16u, 4u, NULL));
    CHECK(card == BROWSER_DECLARED_MEDIA_CARD_DEFERRED
          && script_runtime_has_pending_author_work(navigation->page.runtime)
          && browser_engine_prepare_declared_media_card(engine)
                 == BROWSER_DECLARED_MEDIA_CARD_DEFERRED);
    browser_engine_test_set_recovery_time_us(committed + 2900000u);
    CHECK(browser_engine_prepare_declared_media_card(engine)
              == BROWSER_DECLARED_MEDIA_CARD_DEFERRED);
    browser_engine_test_set_recovery_time_us(committed + 3000000u);
    card = browser_engine_prepare_declared_media_card(engine);
    navigation = browser_engine_navigation(engine);
    node = navigation->page.document.declared_video_card_node;
    memset(&action, 0, sizeof(action));
    CHECK(card == BROWSER_DECLARED_MEDIA_CARD_INSTALLED
          && script_runtime_has_pending_author_work(navigation->page.runtime)
          && node == document_body_node(&navigation->page.document)->first_child
          && browser_engine_focus_node(engine, node)
          && browser_engine_activate(engine, &action)
          && strcmp(action.url, "https://media.talk.test/busy.m3u8") == 0);

    browser_engine_test_set_recovery_time_us(0u);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    fetch_trace_end();
    remove_json_media_replay(directory, 3u);
    return 0;
}
#undef BUSY_PAGE
#undef LIVE_PLAYER_PAGE

static int test_page_audio_activation(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.session_cache_limit = 256u * 1024u;
    config.maximum_document_bytes = 64u * 1024u;
    config.tile_capacity = 2;
    config.javascript.enabled = true;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    static const char page[] =
        "<!doctype html><title>Audio</title><body>"
        "<audio controls crossorigin=anonymous>"
        "<source src=skip.mp4 type=video/mp4>"
        "<source src=episode.m4a type=audio/mp4></audio>"
        "<audio src=background.m4a></audio>";
    ControllerAction action = {0};
    CHECK(engine != NULL
          && browser_engine_commit_html(
                 engine, "https://media.test/path/page.html", page,
                 sizeof(page) - 1u, true)
          && browser_engine_navigation(engine)->page.layout.control_count == 1
          && browser_engine_focus_move(engine, true)
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_MEDIA
          && action.media_audio_only
          && action.media_kind == MEDIA_DISCOVERY_AUDIO_MP4
          && strcmp(action.url,
                    "https://media.test/path/episode.m4a") == 0
          && action.media_node_handle > 0
          && action.media_mode == TILEFINCH_REQUEST_MODE_CORS
          && action.media_credentials == TILEFINCH_CREDENTIALS_SAME_ORIGIN
          && browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

static int test_structured_audio_preview_activation(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.session_cache_limit = 256u * 1024u;
    config.maximum_document_bytes = 64u * 1024u;
    config.tile_capacity = 2;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    static const char page[] =
        "<!doctype html><title>Structured audio</title><body>"
        "<button aria-label='Reproducir First'>Preview</button>"
        "<div href=/items/second><button>Play</button></div>"
        "<button>Play</button>"
        "<button id=after-mutation aria-label='Play First'>Preview</button>"
        "<button id=handled type=button>Play</button>"
        "<script id=catalog type=application/ld+json>["
        "{\"@type\":[\"Thing\",\"AudioObject\"],\"name\":\"First\","
        "\"url\":\"/items/first\",\"contentUrl\":\"/audio/first.m4a\"},"
        "{\"audio\":[{\"@type\":\"AudioObject\",\"name\":\"Second\","
        "\"contentUrl\":\"/audio/second.mp4\"}],"
        "\"name\":\"Album row\",\"url\":\"/items/second\","
        "\"@type\":[\"CreativeWork\",\"MusicRecording\"]},"
        "{\"contentUrl\":\"/not-a-media-context.m4a\"}]</script>"
        "<script>document.getElementById('handled').addEventListener("
        "'click',()=>{globalThis.pocSummary='handled'})</script></body>";
    CHECK(engine != NULL
          && browser_engine_commit_html(
                 engine, "https://audio.test/album", page,
                 sizeof(page) - 1u, true));
    MediaStructuredAudioIndex index = {0};
    CHECK(media_discover_structured_audio(
              &browser_engine_navigation(engine)->page.document, &index)
          && index.candidate_count == 2u
          && index.inspected_bytes != 0u
          && index.inspected_nodes != 0u);
    ControllerAction first = {0}, second = {0}, ambiguous = {0};
    ControllerAction after_mutation = {0}, handled = {0};
    CHECK(browser_engine_focus_move(engine, true)
          && browser_engine_activate(engine, &first)
          && first.type == CONTROLLER_ACTION_MEDIA
          && first.media_audio_only && first.media_node_handle == 0
          && first.media_kind == MEDIA_DISCOVERY_AUDIO_MP4
          && strcmp(first.url, "https://audio.test/audio/first.m4a") == 0);
    CHECK(browser_engine_focus_move(engine, true)
          && browser_engine_activate(engine, &second)
          && second.type == CONTROLLER_ACTION_MEDIA
          && second.media_audio_only && second.media_node_handle == 0
          && strcmp(second.url, "https://audio.test/audio/second.mp4") == 0);
    CHECK(browser_engine_focus_move(engine, true)
          && browser_engine_activate(engine, &ambiguous)
          && ambiguous.type == CONTROLLER_ACTION_CONTROL);
    ScriptResult mutation = {0};
    CHECK(script_runtime_evaluate_diagnostic(
              browser_engine_navigation(engine)->page.runtime,
              "document.getElementById('catalog').remove();"
              "globalThis.pocSummary='catalog-removed'",
              "<structured-audio-mutation>", &mutation)
          && mutation.success
          && browser_engine_focus_move(engine, true)
          && browser_engine_activate(engine, &after_mutation)
          && after_mutation.type == CONTROLLER_ACTION_CONTROL);
    CHECK(browser_engine_focus_move(engine, true)
          && browser_engine_activate(engine, &handled)
          && handled.type == CONTROLLER_ACTION_CONTROL
          && strcmp(browser_engine_navigation(engine)->page.script_result.summary,
                    "handled") == 0
          && browser_engine_navigation(engine)->page.script_result
                 .event_handlers_invoked != 0u
          && browser_engine_shutdown(engine));
    browser_engine_destroy(engine);

    engine = browser_engine_create(&config, error, sizeof(error));
    static const char blocked[] =
        "<!doctype html><body><button>Play</button>"
        "<script type=application/ld+json>"
        "{\"@type\":\"AudioObject\","
        "\"contentUrl\":\"https://cdn.test/blocked.m4a\"}</script>";
    ControllerAction blocked_action = {0};
    bool blocked_committed = engine != NULL && browser_engine_commit_html(
        engine, "https://audio.test/blocked", blocked,
        sizeof(blocked) - 1u, true);
    static const char blocked_csp[] =
        "content-security-policy: media-src 'none'\n";
    blocked_committed = blocked_committed
        && tilefinch_csp_parse_response_headers(
            &browser_engine_navigation(engine)->page.document
                 .content_security_policy,
            "https://audio.test/blocked", blocked_csp,
            sizeof(blocked_csp) - 1u, false);
    bool blocked_focused = blocked_committed
        && browser_engine_focus_move(engine, true);
    bool blocked_activated = blocked_focused
        && browser_engine_activate(engine, &blocked_action);
    CHECK(blocked_committed && blocked_focused && blocked_activated
          && blocked_action.type == CONTROLLER_ACTION_CONTROL
          && browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

static int test_nomodule_capability_suppression(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.session_cache_limit = 256u * 1024u;
    config.maximum_document_bytes = 64u * 1024u;
    config.tile_capacity = 2;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    static const char page[] =
        "<!doctype html><body><script type=module>"
        "globalThis.modulePath='module'</script>"
        "<script nomodule>globalThis.modulePath='legacy'</script>"
        "<script nomodule src=https://never-fetched.invalid/legacy.js>"
        "</script><script>const dynamic=document.createElement('script');"
        "dynamic.noModule=true;dynamic.src='https://never-fetched.invalid/"
        "dynamic.js';document.body.appendChild(dynamic);"
        "document.addEventListener('DOMContentLoaded',()=>{"
        "globalThis.pocSummary=modulePath+':' +"
        "String(globalThis.dynamicLegacy||false)})</script></body>";
    CHECK(engine != NULL
          && browser_engine_commit_html(
                 engine, "https://modules.test/", page,
                 sizeof(page) - 1u, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    CHECK(strcmp(navigation->page.script_result.summary,
                 "module:false") == 0
          && navigation->script_skipped_nomodule == 2u
          && navigation->page.script_result.dynamic_scripts_nomodule_skipped
                 == 1u
          && navigation->script_attempted == 0u
          && navigation->preloads_discovered == 0u
          && browser_engine_shutdown(engine));
    browser_engine_destroy(engine);

    engine = browser_engine_create(&config, error, sizeof(error));
    static const char lone[] =
        "<!doctype html><body><script nomodule>"
        "globalThis.legacyRan=true</script><script>"
        "globalThis.pocSummary=String(globalThis.legacyRan||false)"
        "</script></body>";
    CHECK(engine != NULL
          && browser_engine_commit_html(
                 engine, "https://modules.test/lone", lone,
                 sizeof(lone) - 1u, true));
    navigation = browser_engine_navigation(engine);
    CHECK(strcmp(navigation->page.script_result.summary, "false") == 0
          && navigation->script_skipped_nomodule == 1u
          && navigation->script_attempted == 0u
          && navigation->preloads_discovered == 0u
          && browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

static bool computed_style_test_flush(void *opaque)
{
    return navigation_relayout(opaque);
}

static int test_geometry_only_callback_skips_style_only_flow(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.javascript.enabled = true;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    static const char page[] =
        "<!doctype html><style>#target{width:100px;color:#010203}"
        ".hidden{visibility:hidden}</style><div id=target>Current styles</div>";
    CHECK(engine != NULL && browser_engine_commit_html(engine,
        "https://style-flow.test/", page, sizeof(page) - 1, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    ScriptResult result = {0};
    size_t snapshots = navigation->page.script_result.geometry_snapshot_builds;
    /* Exercise the actual callback installed by transactional page promotion.
       An unrelated pending stylesheet must not force flow merely to read
       current inline/class visibility. The callback cannot install it. */
    CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
        "globalThis.target=document.getElementById('target');"
        "const pending=document.createElement('style');"
        "pending.textContent='#unrelated{color:red}';document.head.appendChild(pending);"
        "target.className='hidden';"
        "if(getComputedStyle(target).visibility!=='hidden')throw Error('hidden');"
        "target.style.color='rgb(3, 4, 5)';"
        "if(getComputedStyle(target).color!=='rgb(3, 4, 5)')throw Error('color');",
        "<geometry-only-style-read>", &result) && result.success
        && result.geometry_snapshot_builds == snapshots
        && script_runtime_has_pending_mutations(navigation->page.runtime));
    CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
        "target.style.width='123px';"
        "if(getComputedStyle(target).width!=='123px')throw Error('width');",
        "<geometry-only-width-read>", &result) && result.success
        && result.geometry_snapshot_builds > snapshots);
    CHECK(browser_engine_advance_runtime(engine, 16, 16, NULL));
    /* Replacing the callback must also replace its capability. A callback
       that really installs new rules must still run before a color read. */
    script_runtime_set_synchronous_layout_callback(navigation->page.runtime,
        computed_style_test_flush, navigation);
    size_t relayouts = navigation->incremental_relayouts;
    CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
        "const fresh=document.createElement('style');"
        "fresh.textContent='#target{color:rgb(22, 33, 44)!important}';"
        "document.head.appendChild(fresh);"
        "if(getComputedStyle(target).color!=='rgb(22, 33, 44)')throw Error('fresh sheet');",
        "<stylesheet-capable-callback>", &result) && result.success
        && navigation->incremental_relayouts > relayouts);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

static int test_focus_paint_geometry_reuse(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.javascript.enabled = true;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    static const char page[] = "<!doctype html><meta name=viewport content='width=device-width'><style>"
        "button{width:80px;height:24px;border:1px solid gray;border-radius:4px}"
        ".group\\/panel:focus-within .target{width:120px}"
        ".\\[\\:focus-within\\]\\:hide:not(:focus-within){height:2px}"
        "#paint:focus{border-color:red}#size:focus{width:100px}"
        "#rel:focus+#sibling{width:123px}"
        "a{text-decoration:none}a:focus{text-decoration:underline}"
        "</style><button id=paint>Paint</button><button id=size>Size</button>"
        "<button id=rel>Related</button><div id=sibling>Sibling</div>"
        "<a href='#' id=label>Label</a>";
    CHECK(engine != NULL && browser_engine_commit_html(engine,
        "https://focus-geometry.test/", page, sizeof(page)-1u, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    size_t snapshots = navigation->page.script_result.geometry_snapshot_builds;
    size_t relayouts = navigation->incremental_relayouts;
    ScriptResult line_result = {0};
    for (int on = 1; on >= 0; on--) {
        CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
            on ? "globalThis.link=document.querySelector('a');"
                 "globalThis.w=link.offsetWidth;link.focus();"
                 "if(link.offsetWidth!==w)throw Error('width');"
               : "link.blur();if(link.offsetWidth!==w)throw Error('width');",
            "<focus-underline>", &line_result) && line_result.success);
        CHECK(line_result.geometry_snapshot_builds == snapshots);
        CHECK(browser_engine_advance_runtime(engine, 16, 16, NULL));
        CHECK(navigation->incremental_relayouts == relayouts);
        bool found = false;
        for (size_t i = 0; i < navigation->page.layout.count; i++) {
            const DrawCommand *c = &navigation->page.layout.commands[i];
            if (c->type != DRAW_TEXT || c->text_length != 5
                || memcmp(c->text, "Label", 5) != 0) continue;
            CHECK(draw_command_text_has_underline(c) == (on != 0));
            found = true;
        }
        CHECK(found);
    }
    /* Optional images waiting for admission have not changed the currently
       published dimensions. They must not disable a focus-only geometry
       proof; actual image publication remains independently guarded. */
    navigation->page.image_continuation_pending = true;
    ScriptResult result = {0};
    CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
        "globalThis.paint=document.getElementById('paint');"
        "const width=paint.getBoundingClientRect().width;paint.focus();"
        "for(let i=0;i<40;i++)if(paint.getBoundingClientRect().width!==width)"
        "throw Error('paint moved');pocSummary='PAINT-GEOMETRY';",
        "<focus-paint-geometry>", &result) && result.success
        && result.geometry_snapshot_builds == snapshots
        && result.geometry_snapshot_hits >= 40u
        && navigation->incremental_relayouts == relayouts
        && script_runtime_has_pending_mutations(navigation->page.runtime));
    navigation->page.image_continuation_pending = false;
    CHECK(browser_engine_advance_runtime(engine, 16, 16, NULL));
    bool red_border = false;
    for (size_t i = 0; i < navigation->page.layout.count; i++) {
        const DrawCommand *command = &navigation->page.layout.commands[i];
        red_border |= command->type == DRAW_STROKE_RECT && command->color == 0xff0000;
    }
    CHECK(red_border);
    /* This is different from an unadmitted optional image: a ready image
       publication can change dimensions and must retain the snapshot path. */
    navigation->page.visual_image_publication_pending = true;
    CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
        "paint.blur();paint.focus();paint.getBoundingClientRect();",
        "<focus-pending-image-publication>", &result) && result.success
        && result.geometry_snapshot_builds > snapshots);
    navigation->page.visual_image_publication_pending = false;
    CHECK(browser_engine_advance_runtime(engine, 16, 16, NULL));
    snapshots = navigation->page.script_result.geometry_snapshot_builds;
    CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
        "const size=document.getElementById('size');"
        "const old=size.getBoundingClientRect().width;size.focus();"
        "if(size.getBoundingClientRect().width!==old+20)throw Error('stale size');",
        "<focus-size-geometry>", &result) && result.success
        && result.geometry_snapshot_builds > snapshots);
    snapshots = result.geometry_snapshot_builds;
    CHECK(browser_engine_advance_runtime(engine, 16, 16, NULL));
    CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
        "document.getElementById('rel').focus();"
        "if(document.getElementById('sibling').getBoundingClientRect().width!==123)"
        "throw Error('stale sibling');", "<focus-relative-geometry>", &result)
        && result.success && result.geometry_snapshot_builds > snapshots);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    engine = browser_engine_create(&config, error, sizeof(error));
    static const char literal[] = "<!doctype html><style>"
        "#literal[data-tilefinch-focus]+#sibling{width:123px}"
        "</style><button id=literal>Literal</button><div id=sibling>Sibling</div>";
    CHECK(engine != NULL && browser_engine_commit_html(engine,
        "https://focus-geometry.test/literal", literal, sizeof(literal)-1u, true));
    navigation = browser_engine_navigation(engine);
    snapshots = navigation->page.script_result.geometry_snapshot_builds;
    CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
        "document.getElementById('literal').focus();"
        "if(document.getElementById('sibling').getBoundingClientRect().width!==123)"
        "throw Error('literal marker sibling');", "<focus-literal-geometry>", &result)
        && result.success && result.geometry_snapshot_builds > snapshots);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    engine = browser_engine_create(&config, error, sizeof(error));
    static const char anchored[] = "<!doctype html><style>"
        "#after{width:50px}"
        ".tray:is(:focus-visible,:has(:focus-visible))+#after{width:123px}"
        "</style><nav class=tray><button id=inside>Inside</button></nav>"
        "<div id=after>After</div><button id=outside>Outside</button>"
        "<button id=next>Next</button>";
    CHECK(engine != NULL && browser_engine_commit_html(engine,
        "https://focus-geometry.test/anchor", anchored, sizeof(anchored)-1u, true));
    navigation = browser_engine_navigation(engine);
    lxb_dom_node_t *after = actionable_find_id(&navigation->page.document, "after");
    const char *const selectors[] = {"#outside", "#inside", "#outside", "#next"};
    const int widths[] = {50, 123, 50, 50};
    for (size_t i = 0; i < sizeof(selectors) / sizeof(selectors[0]); i++) {
        relayouts = navigation->incremental_relayouts;
        CHECK(navigation_dispatch_event(navigation, selectors[i], "focus"));
        const LayoutNodeBox *box = layout_box_for_node(&navigation->page.layout, after);
        CHECK(box != NULL && box->width == widths[i]);
        if (i == 0u || i == 3u)
            CHECK(navigation->incremental_relayouts == relayouts);
        else
            CHECK(navigation->incremental_relayouts > relayouts);
    }
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

static int test_computed_paint_style_does_not_force_layout(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.javascript.enabled = true;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    static const char page[] =
        "<!doctype html><style>body{margin:0}#target{width:100px}"
        ".toggled{font-weight:700;white-space:nowrap}</style>"
        "<div id=target>Paint-only style reads during hydration</div>";
    CHECK(engine != NULL && browser_engine_commit_html(engine,
        "https://style-read.test/", page, sizeof(page) - 1, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    script_runtime_set_synchronous_layout_callback(navigation->page.runtime,
        computed_style_test_flush, navigation);
    size_t before = navigation->incremental_relayouts;
    ScriptResult result = {0};
    CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
        "var target=document.getElementById('target');"
        "for(var i=0;i<8;i++){target.style.color='rgb('+i+', 0, 0)';"
        "if(getComputedStyle(target).color!=='rgb('+i+', 0, 0)')throw Error('color');}"
        "target.style.visibility='hidden';"
        "if(getComputedStyle(target).visibility!=='hidden')throw Error('visibility');"
        /* Text properties resolve from the cascade alone as well. */
        "target.style.lineHeight='30px';target.style.textAlign='center';"
        "target.className='toggled';"
        "var read=getComputedStyle(target);"
        "if(read.lineHeight!=='30px'||read.textAlign!=='center'"
        "||read.fontWeight!=='700'||read.whiteSpace!=='nowrap')"
        "throw Error('text:'+read.lineHeight+'/'+read.textAlign+'/'"
        "+read.fontWeight+'/'+read.whiteSpace);"
        "target.style.visibility='visible';target.style.width='123px';",
        "<computed-paint-read>", &result) && result.success);
    CHECK(navigation->incremental_relayouts == before);
    CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
        "if(getComputedStyle(target).width!=='123px')throw Error('width');",
        "<computed-geometry-read>", &result) && result.success
        && navigation->incremental_relayouts == before + 1);
    CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
        "var sheet=document.createElement('style');"
        "sheet.textContent='#target{color:rgb(22, 33, 44)!important}';"
        "document.head.appendChild(sheet);"
        "if(getComputedStyle(target).color!=='rgb(22, 33, 44)')throw Error('sheet');",
        "<computed-new-sheet>", &result) && result.success
        && navigation->incremental_relayouts == before + 2);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

/* Container-dependent computed styles are memoized under the sheet's
   container-state generation. Every change of a container's size must reach
   both the per-node memo and the ancestor cache, although none of these
   changes mutates the queried element: a sibling's text, an image's
   intrinsic size, and the container's own container-type. Each read must
   agree with the container geometry the same flushed layout reports.
   `inline_units` moves the cq lengths into a style attribute, leaving the
   authored sheet with no container query or unit. letter-spacing is read
   first: it is a style-only property, which may otherwise skip the layout
   flush and resolve against the previous layout's containers. */
static int computed_style_container_geometry_case(bool inline_units)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.javascript.enabled = true;
    config.resources.enabled = true;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    char page[1024];
    int page_length = snprintf(page, sizeof(page),
        "<!doctype html><meta name=viewport content='width=device-width'>"
        "<style>body{margin:0;color:rgb(0, 0, 0)}"
        "#row{display:flex}#side{flex:none}"
        "#box{flex:1 1 auto;min-width:0;container-type:inline-size}%s</style>"
        "<div id=row><div id=side><span id=label></span><img id=pic></div>"
        "<div id=box><p id=t>t</p><p id=u %s>u</p></div></div>",
        inline_units ? ""
            : "@container (min-width:300px){#t{color:rgb(1, 2, 3)}}"
              "#u{margin-left:10cqw;letter-spacing:2cqw}",
        inline_units ? "style='margin-left:10cqw;letter-spacing:2cqw'" : "");
    CHECK(page_length > 0 && (size_t) page_length < sizeof(page));
    CHECK(engine != NULL && browser_engine_commit_html(engine,
        "https://container-style.test/", page, (size_t) page_length, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    CHECK(navigation->page.stylesheet.has_container_relative_units
          == !inline_units);
    ScriptResult native_result = {0};
    /* The production geometry-only callback must still flush styles whose
       values depend on container geometry, including units written inline
       when the sheet itself contains no container query or relative unit. */
    CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
        "(()=>{const side=document.getElementById('side');"
        "side.style.width='200px';"
        "const spacing=parseFloat(getComputedStyle(document.getElementById('u')).letterSpacing);"
        "const width=document.getElementById('box').clientWidth;"
        "if(Math.abs(spacing-width/50)>.51)throw Error('native container');"
        "side.style.width=''})()", "<native-container-style>", &native_result)
        && native_result.success && native_result.geometry_snapshot_builds > 0);
    script_runtime_set_synchronous_layout_callback(navigation->page.runtime,
        computed_style_test_flush, navigation);
    ScriptResult result = {0};
    /* Style reads come first so they, not a geometry read, flush layout.
       `u` is read before `t` so its entry sits in the ancestor cache while
       `t` owns the per-node memo, then `u` again through the memo. */
    char setup[2048];
    int setup_length = snprintf(setup, sizeof(setup),
        "globalThis.bad=[];globalThis.widths=[];"
        "globalThis.box=document.getElementById('box');"
        "globalThis.check=(tag,contained)=>{"
        "const u=document.getElementById('u'),t=document.getElementById('t');"
        "const size=getComputedStyle(u).letterSpacing;"
        "const first=getComputedStyle(u).marginLeft;"
        "const color=getComputedStyle(t).color;"
        "const again=getComputedStyle(u).marginLeft;"
        "const w=box.clientWidth,basis=contained?w:innerWidth;"
        "const want=%s&&contained&&w>=300?'rgb(1, 2, 3)':'rgb(0, 0, 0)';"
        "if(Math.abs(parseFloat(first)-basis/10)>0.51||again!==first"
        "||Math.abs(parseFloat(size)-basis/50)>0.51||color!==want)"
        "bad.push(tag+':'+size+'/'+first+'/'+again+'/'+color+'/w='+w);"
        "widths.push(w);};"
        "check('initial',true);"
        /* A sibling's content grows and narrows the container. */
        "document.getElementById('label').textContent="
        "'WWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWW';"
        "check('sibling-text',true);"
        "document.getElementById('label').textContent='';"
        "check('sibling-cleared',true);"
        /* The container stops being one. */
        "box.style.containerType='normal';check('not-container',false);"
        "box.style.containerType='inline-size';check('container-again',true);"
        /* An image's intrinsic width narrows the container. */
        "document.getElementById('pic').src='data:image/png;base64,"
        "iVBORw0KGgoAAAANSUhEUgAAAPoAAAABCAAAAADS0uw7AAAADElEQVR42mNgGLEAAAD7"
        "AAEEc13AAAAAAElFTkSuQmCC';"
        "check('image-same-task',true);",
        inline_units ? "false" : "true");
    CHECK(setup_length > 0 && (size_t) setup_length < sizeof(setup));
    CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
        setup, "<container-style-setup>", &result) && result.success);
    /* Native work between tasks (resource settlement, a frame's relayout)
       precedes a read with no intervening script mutation. */
    for (size_t i = 0; i < 8; i++)
        (void) navigation_advance_runtime(navigation, 16, 8);
    (void) navigation_relayout(navigation);
    CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
        "check('image-next-task',true);"
        "pocSummary=bad.length?bad.join(' '):'widths='+widths.join(',')",
        "<container-style-result>", &result) && result.success);
    if (strncmp(result.summary, "widths=", 7) != 0)
        fprintf(stderr, "container computed style inline=%d: %s\n",
                inline_units, result.summary);
    CHECK(strncmp(result.summary, "widths=", 7) == 0);
    /* Every step must have moved the container, or the test proves nothing:
       initial / text / cleared / (viewport basis) / again / image / image. */
    int widths[7] = {0};
    CHECK(sscanf(result.summary, "widths=%d,%d,%d,%d,%d,%d,%d", &widths[0],
        &widths[1], &widths[2], &widths[3], &widths[4], &widths[5],
        &widths[6]) == 7);
    CHECK(widths[1] < 300 && widths[0] >= 300 && widths[2] == widths[0]
        && widths[4] == widths[0] && widths[5] < widths[0]
        && widths[6] == widths[5]);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

/* Puts `css` in the engine's HTTP cache as the stylesheet `url` of
   `document_url`. */
static bool engine_put_stylesheet(BrowserEngine *engine,
                                  const char *document_url, const char *url,
                                  const char *css, size_t length)
{
    BrowserSession *session = browser_engine_session(engine);
    unsigned char *copy = budget_malloc(browser_engine_budget(engine), length);
    if (copy == NULL) return false;
    memcpy(copy, css, length);
    BrowserSharedBody *body = browser_shared_body_take(
        browser_engine_budget(engine), copy, length);
    if (body == NULL) {
        budget_free(browser_engine_budget(engine), copy);
        return false;
    }
    TilefinchRequestContext context = {
        .target_url = url, .initiator_url = document_url,
        .top_level_url = document_url, .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_STYLE
    };
    TilefinchResourceGrant grant = {
        .destination = TILEFINCH_DESTINATION_STYLE,
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .final_same_origin = true, .cors_validated = true
    };
    bool stored = browser_session_cache_put_http_shared_resource(
            session, url, body, NULL, NULL, "text/css", "immutable", NULL,
            0, &context, &grant)
        && browser_session_cache_set_resource_response_provenance(
            session, url, &context, url, "");
    browser_shared_body_release(body);
    return stored;
}

/* A stylesheet a script adds when memory is short applies whether or not
   the page's layout reuse cache holds resolved styles at that moment: the
   cache gives its memory back before the sheet is refused. Before, the
   sheet applied when earlier restyles had happened to empty the cache
   (the first case) and was cut to a prefix when the cache was full. */
static int test_stylesheet_admission_takes_reuse_memory(void)
{
    static const char url[] = "https://late-sheet.test/";
    static char css[24576];
    size_t css_length = 0;
    for (unsigned i = 0; i < 600; i++)
        css_length += (size_t) snprintf(css + css_length,
            sizeof(css) - css_length, ".r%u{margin-left:%upx}", i, i % 7u);
    css_length += (size_t) snprintf(css + css_length,
        sizeof(css) - css_length, ".card{color:#0a0b0c}");
    CHECK(css_length < sizeof(css) - 1u);
    static char page[65536];
    size_t length = (size_t) snprintf(page, sizeof(page),
        "<!doctype html><style>.card{height:14px}</style><main>");
    for (unsigned i = 0; i < 900; i++)
        length += (size_t) snprintf(page + length, sizeof(page) - length,
            "<div class=card style='padding-left:%upx'>Card %u</div>",
            i, i);
    length += (size_t) snprintf(page + length, sizeof(page) - length,
        "</main>");
    CHECK(length < sizeof(page) - 1u);
    for (unsigned full = 0; full < 2; full++) {
        BrowserDeviceProfile profile;
        browser_device_profile_psp3000(&profile);
        BrowserConfig config;
        browser_config_init(&config, &profile);
        config.javascript.enabled = true;
        config.resources.enabled = true;
        config.resources.web_fonts_enabled = false;
        char error[256] = {0};
        BrowserEngine *engine = browser_engine_create(&config, error,
                                                      sizeof(error));
        CHECK(engine != NULL && engine_put_stylesheet(engine, url,
            "https://late-sheet.test/late.css", css, css_length));
        CHECK(browser_engine_commit_html(engine, url, page, length, true));
        NavigationSession *nav = browser_engine_navigation(engine);
        CHECK(nav->page.layout_reuse != NULL);
        LayoutReuseStats stats = {0};
        layout_reuse_cache_stats(nav->page.layout_reuse, &stats);
        /* Room for the sheet and the layout reserve, short by the run
           measurements (which were always released) and half the rest of
           the cache. */
        size_t held = stats.retained_bytes - stats.text_measure_bytes;
        CHECK(held > 64u * 1024u);
        size_t need = stylesheet_source_cost_estimate(css, css_length)
            + 2u * MIB;
        size_t short_by = stats.text_measure_bytes + held / 2u;
        size_t remaining = budget_remaining(nav->budget);
        CHECK(remaining > need);
        size_t pressure_bytes = remaining - need + short_by;
        if (!full) {
            layout_reuse_cache_destroy(nav->page.layout_reuse);
            nav->page.layout_reuse = NULL;
        }
        void *pressure = budget_malloc(nav->budget, pressure_bytes);
        CHECK(pressure != NULL);
        size_t skipped = nav->page.external_stylesheets.skipped_pressure;
        size_t truncated = nav->page.external_stylesheets.truncated;
        ScriptResult result = {0};
        CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
            "(()=>{const link=document.createElement('link');"
            "link.rel='stylesheet';link.href='/late.css';"
            "document.head.appendChild(link)})()",
            "<late-sheet>", &result));
        for (unsigned i = 0; i < 8; i++)
            CHECK(navigation_advance_runtime(nav, 16, 8));
        CHECK(navigation_relayout(nav));
        CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
            "pocSummary=getComputedStyle(document.querySelector('.card'))"
            ".color", "<late-sheet-result>", &result));
        bool applied = strcmp(result.summary, "rgb(10, 11, 12)") == 0
            && nav->page.external_stylesheets.skipped_pressure == skipped
            && nav->page.external_stylesheets.truncated == truncated;
        if (!applied)
            fprintf(stderr, "late sheet (%s cache): %s skipped=%zu "
                    "truncated=%zu held=%zu measures=%zu\n",
                    full ? "full" : "empty", result.summary,
                    nav->page.external_stylesheets.skipped_pressure - skipped,
                    nav->page.external_stylesheets.truncated - truncated,
                    held, stats.text_measure_bytes);
        CHECK(applied);
        budget_free(nav->budget, pressure);
        CHECK(browser_engine_shutdown(engine));
        browser_engine_destroy(engine);
    }
    return 0;
}

static int test_opacity_geometry_snapshot_reuse(void)
{
    {
        BrowserDeviceProfile profile;
        browser_device_profile_psp3000(&profile);
        BrowserConfig config;
        browser_config_init(&config, &profile);
        config.javascript.enabled = true;
        config.resources.enabled = false;
        char error[256] = {0};
        char page[16384];
        size_t length = (size_t) snprintf(page, sizeof(page),
            "<!doctype html><style>.card{width:100px;height:20px}"
            ".wide{width:180px}</style><main>"
            "<div class=card id=first></div>");
        for (unsigned i = 0; i < 300; i++)
            length += (size_t) snprintf(page + length, sizeof(page) - length,
                "<div class=card></div>");
        length += (size_t) snprintf(page + length, sizeof(page) - length, "</main>");
        BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
        CHECK(engine != NULL && browser_engine_commit_html(engine,
            "https://geometry-cache.test/", page, length, true));
        NavigationSession *nav = browser_engine_navigation(engine);
        CHECK(nav->page.layout_reuse != NULL);
        LayoutReuseStats before = {0}, after = {0};
        layout_reuse_cache_stats(nav->page.layout_reuse, &before);
        ScriptResult result = {0};
        CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
            "(()=>{const n=document.getElementById('first');"
            "n.className='card wide';const a=n.offsetWidth;"
            "n.style.width='140px';const b=n.offsetWidth;"
            "n.innerHTML='<span>x</span>';const c=n.offsetWidth;"
            "globalThis.pocSummary=[a,b,c].join(',')})()",
            "<geometry-style-reuse>", &result));
        CHECK(strcmp(result.summary, "180,140,140") == 0);
        CHECK(script_runtime_has_pending_mutations(nav->page.runtime));
        layout_reuse_cache_stats(nav->page.layout_reuse, &after);
        if (after.style_hits < before.style_hits + 7u)
            fprintf(stderr, "geometry reuse hits=%zu/%zu misses=%zu/%zu resets=%zu/%zu\n",
                before.style_hits, after.style_hits, before.style_misses,
                after.style_misses, before.full_resets, after.full_resets);
        /* Untouched siblings keep their exact styles during forced geometry
           builds, while every author change above remains visible. */
        CHECK(after.style_hits >= before.style_hits + 7u);
        before = after;
        /* Resource completion can already have queued the next stylesheet
           publication. A geometry read still uses the installed cascade. */
        nav->style_rebuild_required = true;
        CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
            "(()=>{const link=document.createElement('link');link.rel='stylesheet';"
            "link.href='/pending.css';document.head.appendChild(link);"
            "const n=document.getElementById('first');n.style.width='160px';"
            "globalThis.pocSummary=String(n.offsetWidth)})()",
            "<geometry-pending-resource>", &result));
        CHECK(strcmp(result.summary, "160") == 0);
        CHECK(script_runtime_has_pending_resource_mutations(nav->page.runtime));
        layout_reuse_cache_stats(nav->page.layout_reuse, &after);
        CHECK(after.full_resets == before.full_resets);
        CHECK(after.style_hits >= before.style_hits + 7u);
        CHECK(navigation_relayout(nav));
        /* Geometry reads need the same workspace policy as owner-driven
           publication. Optional cached styles must yield before its scratch
           build, without retiring the realm or losing the viewport. */
        layout_reuse_cache_stats(nav->page.layout_reuse, &before);
        CHECK(before.retained_bytes > 48u * 1024u);
        uint64_t fingerprint = nav->page.layout.text_fingerprint;
        int height = nav->page.layout.height;
        CHECK(navigation_set_scroll(nav, 123));
        size_t remaining = budget_remaining(nav->budget);
        CHECK(remaining > 600u * 1024u);
        void *pressure = budget_malloc(nav->budget, remaining - 600u * 1024u);
        CHECK(pressure != NULL);
        CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
            "(()=>{const n=document.getElementById('first');"
            "n.style.width='170px';const a=n.offsetWidth;n.style.width='160px';"
            "globalThis.pocSummary=[a,n.offsetWidth].join(',')})()",
            "<geometry-pressure-workspace>", &result));
        CHECK(strcmp(result.summary, "170,160") == 0);
        layout_reuse_cache_stats(nav->page.layout_reuse, &after);
        CHECK(after.retained_bytes < before.retained_bytes);
        CHECK(navigation_relayout(nav) && nav->page.runtime != NULL
            && nav->page.loaded && nav->page.layout.height == height
            && nav->page.layout.text_fingerprint == fingerprint
            && navigation_current(nav)->scroll_y == 123);
        budget_free(nav->budget, pressure);
        CHECK(browser_engine_shutdown(engine));
        browser_engine_destroy(engine);
    }
    for (unsigned sensitive = 0; sensitive < 3; sensitive++) {
        BrowserDeviceProfile profile;
        browser_device_profile_psp3000(&profile);
        BrowserConfig config;
        browser_config_init(&config, &profile);
        config.javascript.enabled = true;
        config.resources.enabled = false;
        char page[512], error[256] = {0};
        int length = snprintf(page, sizeof(page),
            "<!doctype html><style>body{margin:0}#card{width:100px;height:32px;"
            "background:#123456}%s</style><div id=card></div>",
            sensitive == 1 ? "#card[style*='opacity']{width:200px}"
                : sensitive == 2 ? "#card::before{content:attr(style)}" : "");
        BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
        CHECK(engine != NULL && browser_engine_commit_html(engine,
            "https://geometry-reuse.test/", page, (size_t) length, true));
        NavigationSession *nav = browser_engine_navigation(engine);
        ScriptResult result = {0};
        CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
            "(()=>{const n=document.getElementById('card');n.style.opacity='.8';"
            "const w=n.offsetWidth;for(let i=0;i<40;i++){n.style.opacity=String(i%2?.4:.6);"
            "if(n.offsetWidth!==w)throw Error('geometry changed')}"
            "globalThis.pocSummary=String(w)})()", "<opacity-geometry>", &result));
        CHECK(strcmp(result.summary, sensitive == 1 ? "200" : "100") == 0);
        CHECK(sensitive ? result.geometry_snapshot_builds > 20
            : result.geometry_snapshot_builds == 1 && result.geometry_snapshot_hits >= 40);
        LayoutDocument declined = {0};
        if (!sensitive) CHECK(!script_runtime_take_geometry_layout(
            nav->page.runtime, &nav->viewport, &declined));
        CHECK(script_runtime_has_pending_mutations(nav->page.runtime));
        CHECK(navigation_relayout(nav));
        bool translucent = false;
        for (size_t i = 0; i < nav->page.layout.count; i++) {
            const DrawCommand *command = &nav->page.layout.commands[i];
            if (command->type == DRAW_FILL_RECT && command->color == 0x123456
                && command->opacity_scale > 0 && command->opacity_scale < 256)
                translucent = true;
        }
        CHECK(translucent);
        CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
            "(()=>{const n=document.getElementById('card');n.style.width='130px';"
            "if(n.offsetWidth!==130)throw Error('stale width')})()",
            "<opacity-width-change>", &result));
        CHECK(result.geometry_snapshot_builds > 0);
        CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
            "(()=>{const n=document.getElementById('card');n.style.width='150px';"
            "n.style.opacity='.2';if(n.offsetWidth!==150)throw Error('lost invalidation')})()",
            "<opacity-mixed-change>", &result));
        CHECK(result.geometry_snapshot_builds > 0);
        CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
            "(()=>{const n=document.getElementById('card');"
            "n.style.opacity='.3; width:170px';void n.offsetWidth})()",
            "<opacity-nonnumeric>", &result));
        CHECK(result.geometry_snapshot_builds > 0);
        browser_engine_destroy(engine);
    }
    return 0;
}

/* A lazy loader writes an image's sources and its own data-* bookkeeping,
   then reads the box, image after image (lazysizes' data-autosize on
   eurogamer.net). Writes nothing lays out keep the geometry current: one
   build for the loop, not one per image. A selector that tests the
   attribute in the element's own compound keeps the geometry while the
   element's style stays the same; a match that changes, a combinator or
   :not() after or around the test, and attr() keep the rebuild, and every
   answer stays exact. */
static int test_inert_attribute_geometry_snapshot_reuse(void)
{
    static const char *const rules[] = {
        "",
        "#card[data-state=b]{width:200px}",
        "#card::before{content:attr(data-state)}",
        "img[srcset]{width:150px}",
        /* Subject tests whose match the writes never change. */
        "img[data-autosize]{display:block}img[src*=\"zdbb\"]{height:9px}"
        "#card[data-state]{height:32px}",
        "#card[data-state=b]+img{width:150px}",
        "#card{width:200px}#card:not([data-state=b]){width:100px}",
        /* eurogamer's shape: the :has() makes the write relational, but
           the attribute is tested only in the subject. */
        "div:has(+img)+img[data-autosize]{display:block}",
    };
    for (unsigned mode = 0; mode < 8; mode++) {
        BrowserDeviceProfile profile;
        browser_device_profile_psp3000(&profile);
        BrowserConfig config;
        browser_config_init(&config, &profile);
        config.javascript.enabled = true;
        config.resources.enabled = false;
        char page[512], script[1024], error[256] = {0};
        int length = snprintf(page, sizeof(page),
            "<!doctype html><style>body{margin:0}#card{width:100px;height:32px}"
            "img{display:block;width:120px;height:40px}%s</style>"
            "<div id=card></div><img id=pic alt=''>", rules[mode]);
        CHECK(length > 0 && (size_t) length < sizeof(page));
        BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
        CHECK(engine != NULL && browser_engine_commit_html(engine,
            "https://geometry-reuse.test/", page, (size_t) length, true));
        NavigationSession *nav = browser_engine_navigation(engine);
        int script_length = snprintf(script, sizeof(script),
            "(()=>{const M=%u,n=document.getElementById('card'),"
            "p=document.getElementById('pic');"
            "n.dataset.state='a';const w=n.offsetWidth;"
            "for(let i=0;i<40;i++){const s=i%%2?'a':'b';"
            "if(i%%3)n.setAttribute('data-state',s);else n.dataset.state=s;"
            "p.src='https://geometry-reuse.test/i'+i+'.png';"
            "p.setAttribute('srcset','x'+i+'.png 2x');"
            "p.setAttribute('sizes',i+'px');p.removeAttribute('data-done');"
            "p.dataset.autosize=String(i);"
            "if(n.offsetWidth!==((M===1||M===6)&&s==='b'?200:100))"
            "throw Error('card '+i);"
            "if(p.offsetWidth!==(M===3||(M===5&&s==='b')?150:120))"
            "throw Error('image '+i)}"
            "globalThis.pocSummary=String(w)})()", mode);
        CHECK(script_length > 0 && (size_t) script_length < sizeof(script));
        ScriptResult result = {0};
        CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime, script,
            "<attribute-geometry>", &result) && result.success);
        CHECK(strcmp(result.summary, "100") == 0);
        /* Mode 3's srcset match changes once, at the first write. */
        bool kept = mode == 0 || mode == 4 || mode == 7;
        CHECK(kept ? result.geometry_snapshot_builds == 1
                && result.geometry_snapshot_hits >= 80
            : mode == 3 ? result.geometry_snapshot_builds == 2
            : result.geometry_snapshot_builds > 20);
        LayoutDocument declined = {0};
        if (kept) CHECK(!script_runtime_take_geometry_layout(
            nav->page.runtime, &nav->viewport, &declined));
        CHECK(script_runtime_has_pending_mutations(nav->page.runtime));
        /* A box change in the same turn as a kept write is still seen. */
        CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
            "(()=>{const n=document.getElementById('card');"
            "n.dataset.state='c';n.style.width='130px';"
            "if(n.offsetWidth!==130)throw Error('lost invalidation');"
            "n.dataset.state='d';n.style.width='140px';n.dataset.state='e';"
            "if(n.offsetWidth!==140)throw Error('stale width')})()",
            "<attribute-mixed-change>", &result) && result.success);
        CHECK(result.geometry_snapshot_builds >= 2);
        CHECK(navigation_relayout(nav));
        script_length = snprintf(script, sizeof(script),
            "(()=>{if(document.getElementById('card').offsetWidth!==140"
            "||document.getElementById('pic').offsetWidth!==%d)"
            "throw Error('published')})()", mode == 3 ? 150 : 120);
        CHECK(script_length > 0 && (size_t) script_length < sizeof(script));
        CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime, script,
            "<attribute-published>", &result) && result.success);
        browser_engine_destroy(engine);
    }
    return 0;
}

/* jQuery measures an element without a box by writing position, visibility
   and display inline, reading its size and writing the old values back
   (jQuery.swap), element after element, and carousels toggle classes on
   their items between such reads. Under a display:none ancestor none of
   those writes can give anything a box: one build for the loop, not one
   per read. A :has() that sees the class keeps the rebuild, and so does an
   element that is hidden only by its own style (the swap shows it). */
static int test_hidden_subtree_geometry_snapshot_reuse(void)
{
    static const char *const rules[] = {
        ".pop{display:none}",
        ".pop{display:none}.box:has(.on){height:5px}",
        "#item{display:none}",
    };
    for (unsigned mode = 0; mode < 3; mode++) {
        BrowserDeviceProfile profile;
        browser_device_profile_psp3000(&profile);
        BrowserConfig config;
        browser_config_init(&config, &profile);
        config.javascript.enabled = true;
        config.resources.enabled = false;
        char page[512], script[1024], error[256] = {0};
        int length = snprintf(page, sizeof(page),
            "<!doctype html><style>body{margin:0}#card{width:100px;height:32px}"
            ".item{width:60px;height:10px}%s</style><div id=card></div>"
            "<div class=box><div class=pop><div id=item class=item>x</div>"
            "</div></div>", rules[mode]);
        CHECK(length > 0 && (size_t) length < sizeof(page));
        BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
        CHECK(engine != NULL && browser_engine_commit_html(engine,
            "https://geometry-reuse.test/", page, (size_t) length, true));
        NavigationSession *nav = browser_engine_navigation(engine);
        int script_length = snprintf(script, sizeof(script),
            "(()=>{const M=%u,n=document.getElementById('item'),"
            "c=document.getElementById('card'),s=n.style,w=c.offsetWidth;"
            "for(let i=0;i<20;i++){const o=[s.position,s.visibility,s.display];"
            "s.position='absolute';s.visibility='hidden';s.display='block';"
            "const a=n.offsetWidth;"
            "s.position=o[0];s.visibility=o[1];s.display=o[2];"
            "n.className=i%%2?'item on':'item';const b=n.offsetWidth;"
            "if(a!==(M===2?60:0)||b!==0)throw Error('item '+i+':'+a+','+b);"
            "if(c.offsetWidth!==w)throw Error('card '+i)}"
            "globalThis.pocSummary=String(w)})()", mode);
        CHECK(script_length > 0 && (size_t) script_length < sizeof(script));
        ScriptResult result = {0};
        CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime, script,
            "<hidden-geometry>", &result) && result.success);
        CHECK(strcmp(result.summary, "100") == 0);
        CHECK(mode == 0 ? result.geometry_snapshot_builds == 1
                && result.geometry_snapshot_hits >= 59
            : result.geometry_snapshot_builds >= 20);
        LayoutDocument declined = {0};
        if (mode == 0) CHECK(!script_runtime_take_geometry_layout(
            nav->page.runtime, &nav->viewport, &declined));
        CHECK(script_runtime_has_pending_mutations(nav->page.runtime));
        /* A box change in the same turn as a kept write is still seen, and
           so is the hidden ancestor becoming visible. */
        CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
            "(()=>{const n=document.getElementById('item'),"
            "c=document.getElementById('card');"
            "n.style.display='block';c.style.width='130px';"
            "if(c.offsetWidth!==130)throw Error('lost invalidation');"
            "n.className='item';n.parentNode.style.display='block';"
            "if(n.offsetWidth!==60)throw Error('stale hidden')})()",
            "<hidden-mixed-change>", &result) && result.success);
        CHECK(result.geometry_snapshot_builds >= 2);
        CHECK(navigation_relayout(nav));
        CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
            "(()=>{if(document.getElementById('card').offsetWidth!==130"
            "||document.getElementById('item').offsetWidth!==60)"
            "throw Error('published')})()",
            "<hidden-published>", &result) && result.success);
        browser_engine_destroy(engine);
    }
    return 0;
}

/* An element hidden with an ancestor has no box whatever size it authors,
   an inline element around blocks is as large as they are, and what a flex
   or grid container lays out computes to a block-level display. */
static int test_boxless_and_split_element_geometry(void)
{
    static const char page[] =
        "<!doctype html><meta name=viewport content='width=device-width'>"
        "<style>body{margin:0;font-size:16px}</style>"
        "<div style=display:none><img id=pic width=30 height=20>"
        "<div id=box style=width:50px;height:40px></div></div>"
        "<x-part id=part><div style=height:30px></div>"
        "<div style=height:20px;margin-top:5px></div></x-part>"
        "<div style=display:flex><b id=item>a</b>"
        "<x-c style=display:contents><b id=deep>b</b></x-c></div>"
        "<p><b id=plain>c</b></p>"
        "<progress id=bar max=4 value=1></progress>"
        "<meter id=met min=2 max=8 value=9></meter><dialog id=dlg>d</dialog>";
    static const char script[] =
        "(()=>{const q=i=>document.getElementById(i),"
        "r=e=>{const b=e.getBoundingClientRect();"
        "return [b.x,b.y,b.width,b.height].join()};"
        "const o=[r(q('pic')),q('pic').offsetWidth,q('box').clientHeight,"
        "q('box').getClientRects().length,r(q('part')),"
        "...['item','deep','plain'].map(i=>getComputedStyle(q(i)).display)]"
        ".join(' ');"
        "if(o!=='0,0,0,0 0 0 0 0,0,'+innerWidth+',55 block block inline')"
        "throw Error(o);"
        "const b=q('bar'),m=q('met'),v=[b.value,b.max,b.position,m.value,"
        "m.min,m.max,m.low,m.high,m.optimum].join();b.value=2;"
        "if(v!=='1,4,0.25,8,2,8,2,8,5'||b.getAttribute('value')!=='2')"
        "throw Error(v);"
        "q('dlg').showModal();"
        "const c=getComputedStyle(q('dlg'),'::backdrop').backgroundColor;"
        "if(c!=='rgba(0, 0, 0, 0.1)'&&c!=='rgba(0, 0, 0, 0.102)')"
        "throw Error(c)})()";
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.javascript.enabled = true;
    config.resources.enabled = false;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL && browser_engine_commit_html(engine,
        "https://boxless.test/", page, sizeof(page) - 1u, true));
    ScriptResult result = {0};
    bool ok = script_runtime_evaluate_diagnostic(
        browser_engine_navigation(engine)->page.runtime, script, "<boxless>",
        &result) && result.success;
    if (!ok) fprintf(stderr, "boxless geometry: %s\n", result.error);
    browser_engine_destroy(engine);
    CHECK(ok);
    return 0;
}

/* A forced geometry read after writes that cannot have moved a box reads
   the layout it has (geometry read proofs, docs/STYLE_INVALIDATION.md):
   class tokens no rule names, inline values equal to the cascade's, and
   content inserted and removed again before any read. Every guard keeps
   the build: an element shown by the swap, a selector or attr() that
   reads the written attribute from elsewhere, counters, list markers,
   :has(), more changed styles than the proof can hold, and a journal that
   stopped recording. Each case also checks the values read. */
/* `value` alternates between two different values, one per parity of
   the iteration `i`. */
#define GEOMETRY_PROOF_FLIP(value) \
    "const v=" value ",k='v'+i%2;" \
    "if(k in globalThis?globalThis[k]!==v:(globalThis[k]=v,false))" \
    "throw Error('value '+i+':'+v);" \
    "if(i===1&&globalThis.v0===v)throw Error('unchanged')"

#define GEOMETRY_PROOF_COLUMNS \
    "<div><div id=m><p>1</p><p>2</p><p>3</p><p>4</p><p>5</p><p>6</p>" \
    "</div></div>"

typedef struct {
    const char *rules;
    const char *body;
    /* One iteration `i` (writes and reads, throwing on a wrong value);
       `n` is #item, `s` its style, `c` #card, `b` .box, `t` #sib, `w`
       the card's starting width. */
    const char *step;
    unsigned iterations;
    bool holds;
} GeometryProofCase;

/* The check mode of the read proofs and the layout reuse behind them: the
   geometry script reads now is what a build from nothing, with no cache,
   lays out. */
static bool geometry_matches_fresh_build(NavigationSession *nav,
                                         const char *label)
{
    const LayoutDocument *held =
        script_runtime_geometry_reading(nav->page.runtime);
    LayoutDocument fresh = {0};
    if (held == NULL
        || !layout_build_context_reuse(
               &fresh, nav->budget, &nav->page.document,
               &nav->page.stylesheet, nav->fonts, &nav->page.images,
               &nav->viewport, NULL)) {
        fprintf(stderr, "%s: nothing to compare\n", label);
        layout_destroy(&fresh);
        return false;
    }
    bool same = fresh.height == held->height
        && fresh.node_box_count == held->node_box_count;
    if (!same)
        fprintf(stderr, "%s: height %d fresh %d, boxes %zu fresh %zu\n",
                label, held->height, fresh.height, held->node_box_count,
                fresh.node_box_count);
    for (size_t i = 0; same && i < fresh.node_box_count; i++) {
        const LayoutNodeBox *want = &fresh.node_boxes[i];
        if (want->node == NULL) continue;
        want = layout_box_for_node(&fresh, want->node);
        const LayoutNodeBox *have = layout_box_for_node(held, want->node);
        same = have != NULL && have->x == want->x && have->y == want->y
            && have->width == want->width && have->height == want->height
            && have->client_width == want->client_width
            && have->client_height == want->client_height
            && have->content_width == want->content_width
            && have->content_height == want->content_height;
        if (!same)
            fprintf(stderr, "%s: box %zu %d,%d %dx%d fresh %d,%d %dx%d\n",
                    label, i, have == NULL ? -1 : have->x,
                    have == NULL ? -1 : have->y,
                    have == NULL ? -1 : have->width,
                    have == NULL ? -1 : have->height,
                    want->x, want->y, want->width, want->height);
    }
    layout_destroy(&fresh);
    return same;
}

static int geometry_proof_case_builds(const GeometryProofCase *test,
                                      size_t *builds)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.javascript.enabled = true;
    config.resources.enabled = false;
    char page[8192], script[2048], error[256] = {0};
    /* Pages of fewer than 256 nodes keep no reuse cache. */
    char filler[2400];
    size_t at = 0;
    for (unsigned i = 0; i < 300; i++) at += (size_t) snprintf(
        filler + at, sizeof(filler) - at, "<i></i>");
    int length = snprintf(page, sizeof(page),
        "<!doctype html><style>body{margin:0}#card{width:100px;height:32px}"
        ".item{width:60px;height:10px}.sib{display:inline-block}"
        ".fill{display:none}%s</style>"
        "<div id=card></div><div class=box><div class=pop>"
        "<div id=item class=item>x</div><span id=sib class=sib>y</span>"
        "</div></div>%s<div class=fill>%s</div>", test->rules, test->body,
        filler);
    CHECK(length > 0 && (size_t) length < sizeof(page));
    BrowserEngine *engine = browser_engine_create(&config, error,
                                                  sizeof(error));
    CHECK(engine != NULL && browser_engine_commit_html(engine,
        "https://geometry-proof.test/", page, (size_t) length, true));
    NavigationSession *nav = browser_engine_navigation(engine);
    /* A relayout gives the page its reuse cache, as a load does. */
    CHECK(navigation_relayout(nav) && nav->page.layout_reuse != NULL);
    int script_length = snprintf(script, sizeof(script),
        "(()=>{const n=document.getElementById('item'),s=n.style,"
        "c=document.getElementById('card'),t=document.getElementById('sib'),"
        "b=document.querySelector('.box'),w=c.offsetWidth;"
        "for(let i=0;i<%u;i++){%s;"
        "if(c.offsetWidth!==w)throw Error('card '+i)}"
        "globalThis.pocSummary=String(w)})()", test->iterations, test->step);
    CHECK(script_length > 0 && (size_t) script_length < sizeof(script));
    ScriptResult result = {0};
    bool ran = script_runtime_evaluate_diagnostic(nav->page.runtime, script,
        "<geometry-proof>", &result) && result.success;
    if (!ran) fprintf(stderr, "geometry proof case %s failed: %s\n",
                      test->rules, result.error);
    CHECK(ran && strcmp(result.summary, "100") == 0);
    *builds = result.geometry_snapshot_builds;
    CHECK(geometry_matches_fresh_build(nav, test->step));
    /* What the reads saw is what the page publishes. */
    CHECK(navigation_relayout(nav));
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "(()=>{if(document.getElementById('card').offsetWidth!==100)"
        "throw Error('published')})()", "<geometry-proof-published>",
        &result) && result.success);
    browser_engine_destroy(engine);
    return 0;
}

/* An image that arrives after the layout a read would keep, with only a
   style-identical write pending: the read lays it out. */
static int test_geometry_proof_image_arrival(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.javascript.enabled = true;
    config.resources.enabled = false;
    static char page[4096];
    size_t at = (size_t) snprintf(page, sizeof(page),
        "<!doctype html><style>body{margin:0}.fill{display:none}</style>"
        "<div id=item>x</div><img id=im src='https://image.test/a.png'>"
        "<div class=fill>");
    for (unsigned i = 0; i < 300; i++)
        at += (size_t) snprintf(page + at, sizeof(page) - at, "<i></i>");
    at += (size_t) snprintf(page + at, sizeof(page) - at, "</div>");
    CHECK(at < sizeof(page));
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error,
                                                  sizeof(error));
    CHECK(engine != NULL && browser_engine_commit_html(engine,
        "https://geometry-image.test/", page, at, true));
    NavigationSession *nav = browser_engine_navigation(engine);
    CHECK(navigation_relayout(nav) && nav->page.layout_reuse != NULL);
    lxb_dom_node_t *image = test_reader_find_id(
        lxb_dom_interface_node(nav->page.document.html), "im");
    CHECK(image != NULL && nav->page.images.count == 0
          && images_reserve_capacity(&nav->page.images, nav->budget, 1));
    unsigned char *rgba = budget_malloc(nav->budget, 40u * 30u * 4u);
    CHECK(rgba != NULL);
    memset(rgba, 255, 40u * 30u * 4u);
    nav->page.images.items[0] = (ImageResource) {
        .node = image, .pixels = rgba, .width = 40, .height = 30,
        .source_width = 40, .source_height = 30, .owns_pixels = true};
    nav->page.images.count = 1;
    ScriptResult result = {0};
    bool ran = script_runtime_evaluate_diagnostic(nav->page.runtime,
        "(()=>{document.getElementById('item').className='on';"
        "const w=document.getElementById('im').offsetWidth;"
        "if(w!==40)throw Error('image '+w)})()",
        "<geometry-proof-image>", &result) && result.success;
    if (!ran) fprintf(stderr, "geometry proof image: %s\n", result.error);
    CHECK(ran);
    browser_engine_destroy(engine);
    return 0;
}

/* An ordinary inline write on a page whose selectors read [style]: the
   element and the subjects of those rules restyle, not its whole subtree.
   Every place such a rule can reach still follows the write both ways: a
   descendant, a sibling, a sibling's descendant, :has(), a custom property
   the rule declares, a structural selector and a pseudo-element. */
static int test_inline_style_selector_reach(void)
{
    static char page[24000];
    static const char head[] =
        "<!doctype html><style>body,p{margin:0}.b,.q{height:20px}"
        "#a[style*='0.5'] .b{height:50px}"
        "#s[style*='0.5']+div{height:60px}"
        "#t[style*='0.5']~div .c{height:70px}"
        "#h:has([style*='0.5']) .b{height:80px}"
        "#v[style*='0.5']{--q:90px}.q{height:var(--q,20px)}"
        "#n[style*='0.5']:nth-child(2) i{display:block;height:33px}"
        ".p::before{content:'';display:block;height:10px}"
        "#p[style*='0.5'] .p::before{height:44px}</style>"
        "<div id=a><section><div class=b>1</div></section></div>"
        "<section><div id=s>s</div><div class=b>2</div></section>"
        "<section><div id=t>t</div><div><p></p></div>"
        "<div><div class='b c'>3</div></div></section>"
        "<div id=h><div><i id=g>x</i></div><div class=b>4</div></div>"
        "<div id=v><section><div class=q>5</div></section></div>"
        "<section><b>.</b><div id=n><i>6</i></div></section>"
        "<div id=p><div class=p>7</div></div><div id=end>end</div><div id=f>";
    size_t at = (size_t) snprintf(page, sizeof(page), "%s", head);
    for (unsigned i = 0; i < 150; i++)
        at += (size_t) snprintf(page + at, sizeof(page) - at,
                                "<p><u>f</u></p>");
    at += (size_t) snprintf(page + at, sizeof(page) - at, "</div>");
    CHECK(at < sizeof(page));
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.javascript.enabled = true;
    config.resources.enabled = false;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error,
                                                  sizeof(error));
    CHECK(engine != NULL && browser_engine_commit_html(engine,
        "https://style-reach.test/", page, at, true));
    NavigationSession *nav = browser_engine_navigation(engine);
    CHECK(navigation_relayout(nav) && nav->page.layout_reuse != NULL);
    ScriptResult result = {0};
    static const struct { const char *id; int moves; } writes[] = {
        {"a", 30}, {"s", 40}, {"t", 50}, {"g", 60}, {"v", 70}, {"p", 34},
        /* The inline text line gives way to a 33 px block. */
        {"n", 0},
    };
    for (size_t i = 0; i < sizeof(writes) / sizeof(writes[0]); i++) {
        char script[640];
        for (unsigned on = 0; on < 2; on++) {
            int length = snprintf(script, sizeof(script),
                "(()=>{const e=document.getElementById('%s'),"
                "z=document.getElementById('end'),want=%d;"
                "if(%u===0){globalThis.base=z.offsetTop;"
                "e.style.opacity='0.5';const d=z.offsetTop-base;"
                "if(want?d!==want:d<=0)throw Error('on '+d)}"
                "else{e.style.opacity='1';const d=z.offsetTop-base;"
                "if(d!==0)throw Error('off '+d)}})()",
                writes[i].id, writes[i].moves, on);
            CHECK(length > 0 && (size_t) length < sizeof(script));
            bool ran = script_runtime_evaluate_diagnostic(nav->page.runtime,
                script, "<style-reach>", &result) && result.success;
            if (!ran) fprintf(stderr, "inline style reach %s: %s\n",
                              writes[i].id, result.error);
            CHECK(ran);
            CHECK(geometry_matches_fresh_build(nav, writes[i].id));
        }
    }
    /* The large container no such rule can reach: its write re-resolves
       itself, not its 300 descendants. */
    LayoutReuseStats before = {0}, after = {0};
    layout_reuse_cache_stats(nav->page.layout_reuse, &before);
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "document.getElementById('f').style.minHeight='9px';"
        "if(document.getElementById('f').offsetHeight<9)throw Error('f')",
        "<style-reach-container>", &result) && result.success);
    layout_reuse_cache_stats(nav->page.layout_reuse, &after);
    CHECK(geometry_matches_fresh_build(nav, "container"));
    size_t resolved = after.style_misses - before.style_misses;
    /* The container, the few subjects those rules key by tag, and the 150
       children, which re-key off the container's changed style. */
    if (resolved >= 200)
        fprintf(stderr, "inline style reach: %zu styles resolved again\n",
                resolved);
    CHECK(after.own_attribute_keyed == before.own_attribute_keyed + 1);
    CHECK(resolved < 200);
    /* A custom property still reaches every descendant that reads it. */
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "(()=>{const v=document.getElementById('v'),h=v.offsetHeight;"
        "v.style.setProperty('--q','55px');"
        "if(v.offsetHeight-h!==35)throw Error('--q '+(v.offsetHeight-h))})()",
        "<style-reach-variable>", &result) && result.success);
    CHECK(geometry_matches_fresh_build(nav, "custom property"));
    browser_engine_destroy(engine);
    return 0;
}

static int test_geometry_read_proofs(void)
{
    static const GeometryProofCase cases[] = {
        /* A class token no selector names, on a rendered element. */
        {"", "", "n.className=i%2?'item on':'item';"
         "if(n.offsetWidth!==60)throw Error('item')", 20, true},
        /* Inline values the cascade already gives it. */
        {"", "", "s.width=i%2?'60px':'';s.height=i%2?'10px':'';"
         "if(n.offsetWidth!==60)throw Error('item')", 20, true},
        /* The jQuery swap under a display:none ancestor (whose elements
           read their own size), after content inserted and removed again
           (the write-time check declines once a record asks for a
           conservative resource scan). */
        {".pop{display:none}", "",
         "const e=document.createElement('div');e.innerHTML='<b>z</b>';"
         "c.appendChild(e);c.removeChild(e);"
         "const o=[s.position,s.visibility,s.display];"
         "s.position='absolute';s.visibility='hidden';s.display='block';"
         "if(n.offsetWidth!==0)throw Error('swap');"
         "s.position=o[0];s.visibility=o[1];s.display=o[2];"
         "if(n.offsetWidth!==0)throw Error('hidden')", 20, true},
        /* Hidden only by its own style: the swap shows it. */
        {"#item{display:none}", "",
         "const o=[s.position,s.visibility,s.display];"
         "s.position='absolute';s.visibility='hidden';s.display='block';"
         "if(n.offsetWidth!==60)throw Error('swap');"
         "s.position=o[0];s.visibility=o[1];s.display=o[2];"
         "if(n.offsetWidth!==0)throw Error('hidden')", 20, false},
        /* A selector that reads the style attribute for a sibling. */
        {"[style*=absolute]+.sib{width:10px}", "",
         "s.position=i%2?'absolute':'';" GEOMETRY_PROOF_FLIP("t.offsetWidth"),
         20, false},
        /* attr() in a pseudo-element reads a data attribute. */
        {"#sib::before{content:attr(data-x)}", "",
         "t.dataset.x=i%2?'wwww':'';" GEOMETRY_PROOF_FLIP("t.offsetWidth"),
         20, false},
        /* A sibling combinator sees the class. */
        {".item.on+.sib{width:10px}", "",
         "n.className=i%2?'item on':'item';"
         GEOMETRY_PROOF_FLIP("t.offsetWidth"), 20, false},
        /* The class moves a counter another element prints. (Two reads:
           a later removal of the class still reads the old count.) */
        {".item.on{counter-increment:k 100}#sib::before{content:counter(k)}",
         "", "n.className=i%2?'item on':'item';"
         GEOMETRY_PROOF_FLIP("t.offsetWidth"), 2, false},
        /* A list item stops being one: the marker inside goes. */
        {"ol{list-style-position:inside;margin:0;padding:0}"
         ".li.off{display:block}",
         "<ol><li id=l class=li><span id=x class=sib>z</span></li></ol>",
         "const l=document.getElementById('l'),"
         "x=document.getElementById('x');l.className=i%2?'li off':'li';"
         GEOMETRY_PROOF_FLIP("x.offsetLeft"), 20, false},
        /* :has() sees the class. */
        {".box:has(.on){height:5px;overflow:hidden}", "",
         "n.className=i%2?'item on':'item';"
         GEOMETRY_PROOF_FLIP("b.offsetHeight"), 20, false},
        /* More changed styles than the proof holds, though all are equal. */
        {".box.on .c{width:60px}.c{width:60px;height:1px}",
         "<div class=box2>"
         "<p class=c></p><p class=c></p><p class=c></p><p class=c></p>"
         "<p class=c></p><p class=c></p><p class=c></p><p class=c></p>"
         "<p class=c></p><p class=c></p><p class=c></p><p class=c></p>"
         "<p class=c></p><p class=c></p><p class=c></p><p class=c></p>"
         "<p class=c></p><p class=c></p><p class=c></p><p class=c></p>"
         "<p class=c></p><p class=c></p><p class=c></p><p class=c></p>"
         "<p class=c></p><p class=c></p><p class=c></p><p class=c></p>"
         "<p class=c></p><p class=c></p><p class=c></p><p class=c></p>"
         "<p class=c></p><p class=c></p><p class=c></p><p class=c></p>"
         "</div>",
         "const d=document.querySelector('.box2');"
         "d.className=i%2?'box2 box on':'box2';"
         "if(d.firstChild.offsetWidth!==60)throw Error('c')", 20, false},
        /* A journal that overflowed no longer says what changed. */
        {"", "", "for(let j=0;j<700;j++){n.setAttribute('aria-k'+j,'1');"
         "n.removeAttribute('aria-k'+j)}"
         "if(n.offsetWidth!==60)throw Error('item')", 6, false},
        /* On a page with @container rules, hidden/unobserved data-* writes
           still keep geometry-proof intact, while a visible class/style write
           that can toggle container-type refuses and rebuilds. */
        {"@container (min-width: 10px) { .item { width: 40px; } }", "",
         "n.setAttribute('data-bookkeep', String(i));"
         "if(n.offsetWidth!==60)throw Error('cq-data')", 10, true},
        {"@container (min-width: 10px) { .item { width: 40px; } }"
         ".box.cq { container-type: inline-size; }", "",
         "b.className=i%2?'box cq':'box';"
         GEOMETRY_PROOF_FLIP("n.offsetWidth"), 10, false},
        /* Properties layout reads off the sheet, which no computed style
           holds: columns by class, inline, by an attribute selector and
           through a custom property. */
        {".cols{column-count:3}", GEOMETRY_PROOF_COLUMNS,
         "const m=document.getElementById('m');m.className=i%2?'cols':'';"
         GEOMETRY_PROOF_FLIP("m.offsetHeight"), 20, false},
        {"", GEOMETRY_PROOF_COLUMNS,
         "const m=document.getElementById('m');"
         "m.style.columnCount=i%2?'3':'';"
         GEOMETRY_PROOF_FLIP("m.offsetHeight"), 20, false},
        {"[data-c='1']{column-count:3}", GEOMETRY_PROOF_COLUMNS,
         "const m=document.getElementById('m');m.dataset.c=i%2;"
         GEOMETRY_PROOF_FLIP("m.offsetHeight"), 20, false},
        {"#m{column-count:var(--n,1)}", GEOMETRY_PROOF_COLUMNS,
         "const m=document.getElementById('m');"
         "m.parentNode.style.setProperty('--n',i%2?'3':'1');"
         GEOMETRY_PROOF_FLIP("m.offsetHeight"), 20, false},
        /* The intrinsic size of skipped contents, on a page with no column
           or anchor rule: by class, and by the whole style attribute. */
        {".cis{contain-intrinsic-size:10px 300px}",
         "<div id=m style='content-visibility:hidden'><p>x</p></div>",
         "const m=document.getElementById('m');m.className=i%2?'cis':'';"
         GEOMETRY_PROOF_FLIP("m.offsetHeight"), 20, false},
        {"", "<div id=m style='content-visibility:hidden'><p>x</p></div>",
         "const m=document.getElementById('m');m.setAttribute('style',"
         "'content-visibility:hidden'"
         "+(i%2?';contain-intrinsic-size:10px 300px':''));"
         GEOMETRY_PROOF_FLIP("m.offsetHeight"), 20, false},
        /* Which element is the anchor. */
        {".an{anchor-name:--a}#m{position:absolute;position-anchor:--a;"
         "top:anchor(bottom);left:0}",
         "<div id=q class=an>q</div><p>between</p><div id=r>r</div>"
         "<div id=m>m</div>",
         "const m=document.getElementById('m');"
         "document.getElementById('q').className=i%2?'an':'';"
         "document.getElementById('r').className=i%2?'':'an';"
         GEOMETRY_PROOF_FLIP("m.offsetTop"), 20, false},
        /* An ordinary inline write on a page with column rules still
           holds. */
        {".cols{column-count:3}", "",
         "s.width=i%2?'60px':'';"
         "if(n.offsetWidth!==60)throw Error('item')", 20, true},
        /* A custom property only a descendant's ::before reads. */
        {".w::before{content:'';display:block;height:var(--h,10px)}",
         "<section id=m><div><p class=w>t</p></div></section>",
         "const m=document.getElementById('m');"
         "m.style.setProperty('--h',i%2?'200px':'20px');"
         GEOMETRY_PROOF_FLIP("m.offsetHeight"), 20, false},
        /* Content a read laid out, removed before the next one. */
        {"", "",
         "const h=()=>document.documentElement.scrollHeight,"
         "m=document.createElement('div');m.style.height='777px';"
         "const v=h();document.body.appendChild(m);const y=h();m.remove();"
         "if(y<777||h()!==v)throw Error('height '+v+','+y+','+h())",
         20, false},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        size_t builds = 0;
        CHECK(geometry_proof_case_builds(&cases[i], &builds) == 0);
        bool expected = cases[i].holds ? builds <= 1
            : builds >= cases[i].iterations - 1u;
        if (!expected)
            fprintf(stderr, "geometry proof case %zu: %zu builds\n", i,
                    builds);
        CHECK(expected);
    }
    /* The kill switch restores a build per read. */
    CHECK(setenv("TILEFINCH_DISABLE_GEOMETRY_PROOF", "1", 1) == 0);
    size_t builds = 0;
    int failed = geometry_proof_case_builds(&cases[0], &builds);
    unsetenv("TILEFINCH_DISABLE_GEOMETRY_PROOF");
    CHECK(failed == 0 && builds >= cases[0].iterations - 1u);
    CHECK(test_inline_style_selector_reach() == 0);
    return test_geometry_proof_image_arrival();
}

/* A mixed generated-content expression also reads an attribute. Keeping a
   geometry snapshot after that attribute changes leaves pseudo text and its
   containing inline box at the old width until an unrelated relayout. */
static int test_generated_expression_attribute_invalidates_geometry(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.javascript.enabled = true;
    config.resources.enabled = false;
    static const char page[] =
        "<!doctype html><style>#n{display:inline-block;font-size:16px}"
        "#n::before{content:'label ' attr(data-state)}</style>"
        "<span id=n data-state=Z></span>";
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error,
                                                   sizeof(error));
    CHECK(engine != NULL && browser_engine_commit_html(
        engine, "https://generated-attr.test/", page, sizeof(page) - 1u,
        true));
    NavigationSession *nav = browser_engine_navigation(engine);
    CHECK(stylesheet_declarations_read_attribute(
        &nav->page.stylesheet, "data-state", 10u));
    CHECK(!stylesheet_declarations_read_attribute(
        &nav->page.stylesheet, "data-unrelated", 14u));
    ScriptResult result = {0};
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "(()=>{const n=document.getElementById('n');"
        "n.dataset.state='A';const a=n.offsetWidth;"
        "n.dataset.state='ABCDEFGHIJKLMNOPQRST';const b=n.offsetWidth;"
        "if(b<=a)throw Error('stale generated width '+a+','+b);"
        "globalThis.pocSummary=a+','+b})()",
        "<generated-attr-geometry>", &result) && result.success);
    CHECK(result.geometry_snapshot_builds >= 2);
    browser_engine_destroy(engine);
    return 0;
}

/* A class that sets counter-increment moves the count another element's
   ::before prints. Script-forced geometry builds with the page's reuse cache
   must follow the class both ways: removing it again used to leave the
   sibling at the incremented count's width. */
static int test_counter_class_toggle_geometry(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.javascript.enabled = true;
    config.resources.enabled = false;
    char page[4096], error[256] = {0};
    /* Pages of fewer than 256 nodes keep no reuse cache. */
    char filler[2400];
    size_t at = 0;
    for (unsigned i = 0; i < 300; i++) at += (size_t) snprintf(
        filler + at, sizeof(filler) - at, "<i></i>");
    int length = snprintf(page, sizeof(page),
        "<!doctype html><style>body{margin:0}.fill{display:none}"
        ".item.on{counter-increment:k 100}"
        "#sib::before{content:counter(k)}</style>"
        "<div id=item class=item>x</div>"
        "<span id=sib style=\"display:inline-block\">y</span>"
        "<div class=fill>%s</div>", filler);
    CHECK(length > 0 && (size_t) length < sizeof(page));
    BrowserEngine *engine = browser_engine_create(&config, error,
                                                  sizeof(error));
    CHECK(engine != NULL && browser_engine_commit_html(engine,
        "https://counter-toggle.test/", page, (size_t) length, true));
    NavigationSession *nav = browser_engine_navigation(engine);
    CHECK(navigation_relayout(nav) && nav->page.layout_reuse != NULL);
    ScriptResult result = {0};
    bool ran = script_runtime_evaluate_diagnostic(nav->page.runtime,
        "(()=>{const n=document.getElementById('item'),"
        "t=document.getElementById('sib'),off=t.offsetWidth;let on=-1;"
        "for(let i=0;i<6;i++){n.className=i%2?'item':'item on';"
        "const w=t.offsetWidth;if(i%2===0){if(on<0)on=w;"
        "if(w===off||w!==on)throw Error('on '+i+':'+w+' off '+off)}"
        "else if(w!==off)throw Error('off '+i+':'+w+' want '+off)}"
        "globalThis.pocSummary=off+','+on})()",
        "<counter-toggle-geometry>", &result) && result.success;
    if (!ran) fprintf(stderr, "counter toggle: %s\n", result.error);
    CHECK(ran);
    CHECK(result.geometry_snapshot_builds >= 5);
    /* The published layout agrees with the last read (class removed). */
    CHECK(navigation_relayout(nav));
    char check[160];
    const char *comma = strchr(result.summary, ',');
    CHECK(comma != NULL);
    int check_length = snprintf(check, sizeof(check),
        "(()=>{if(document.getElementById('sib').offsetWidth!==%.*s)"
        "throw Error('published')})()",
        (int) (comma - result.summary), result.summary);
    CHECK(check_length > 0 && (size_t) check_length < sizeof(check));
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime, check,
        "<counter-toggle-published>", &result) && result.success);
    browser_engine_destroy(engine);
    return 0;
}

/* The same counter move through other invalidations that discard the
   counter index: an appended style element that sets counter-increment,
   and a :has() answer that sets it. */
static int test_counter_has_and_appended_style_geometry(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.javascript.enabled = true;
    config.resources.enabled = false;
    char page[4096], error[256] = {0};
    /* Pages of fewer than 256 nodes keep no reuse cache. */
    char filler[2400];
    size_t at = 0;
    for (unsigned i = 0; i < 300; i++) at += (size_t) snprintf(
        filler + at, sizeof(filler) - at, "<i></i>");
    int length = snprintf(page, sizeof(page),
        "<!doctype html><style>body{margin:0}.fill{display:none}"
        "#box:has(.on){counter-increment:k 100}"
        "#sib::before{content:counter(k)}</style>"
        "<div id=box><i id=item>x</i></div>"
        "<span id=sib style=\"display:inline-block\">y</span>"
        "<div class=fill>%s</div>", filler);
    CHECK(length > 0 && (size_t) length < sizeof(page));
    BrowserEngine *engine = browser_engine_create(&config, error,
                                                  sizeof(error));
    CHECK(engine != NULL && browser_engine_commit_html(engine,
        "https://counter-has.test/", page, (size_t) length, true));
    NavigationSession *nav = browser_engine_navigation(engine);
    CHECK(navigation_relayout(nav) && nav->page.layout_reuse != NULL);
    /* A read sees an appended <style> at once (the in-place append); a
       removed one only after the relayout, by design
       (navigation_settle_read_sheets). Each round ends with the style gone
       and the class off. */
    ScriptResult result = {0};
    for (unsigned round = 0; round < 2; round++) {
        bool ran = script_runtime_evaluate_diagnostic(nav->page.runtime,
            "(()=>{const t=document.getElementById('sib'),off=t.offsetWidth;"
            "const was=globalThis.counterOff;"
            "if(was!==undefined&&off!==was)throw Error('off '+off+' was '+was);"
            "globalThis.counterOff=off;"
            "const s=document.createElement('style');"
            "s.textContent='#box{counter-increment:k 1000}';"
            "document.head.appendChild(s);const a=t.offsetWidth;"
            "if(a<=off)throw Error('appended '+a+' off '+off);"
            "s.remove()})()",
            "<counter-style-geometry>", &result) && result.success;
        if (!ran) fprintf(stderr, "counter appended style %u: %s\n", round,
                          result.error);
        CHECK(ran);
        CHECK(navigation_relayout(nav));
    }
    bool ran = script_runtime_evaluate_diagnostic(nav->page.runtime,
        "(()=>{const n=document.getElementById('item'),"
        "t=document.getElementById('sib'),off=t.offsetWidth;let on=-1;"
        "if(off!==globalThis.counterOff)"
        "throw Error('off '+off+' was '+globalThis.counterOff);"
        "for(let i=0;i<6;i++){n.className=i%2?'':'on';"
        "const w=t.offsetWidth;if(i%2===0){if(on<0)on=w;"
        "if(w===off||w!==on)throw Error('on '+i+':'+w+' off '+off)}"
        "else if(w!==off)throw Error('off '+i+':'+w+' want '+off)}})()",
        "<counter-has-geometry>", &result) && result.success;
    if (!ran) fprintf(stderr, "counter :has(): %s\n", result.error);
    CHECK(ran);
    CHECK(result.geometry_snapshot_builds >= 5);
    browser_engine_destroy(engine);
    return 0;
}

/* A feature probe in a hidden head has no layout box. If its cascade does
   depend on a container in the body, the resolved value still has to
   follow that size, including changes driven by the root's class. */
static int test_head_probe_style_read_skips_container_layout(void)
{
    for (unsigned mode = 0; mode < 3; mode++) {
        BrowserDeviceProfile profile;
        browser_device_profile_psp3000(&profile);
        BrowserConfig config;
        browser_config_init(&config, &profile);
        config.javascript.enabled = true;
        config.resources.enabled = false;
        char page[768], script[1024], error[256] = {0};
        int length = snprintf(page, sizeof(page),
            "<!doctype html><style>body{margin:0}html{color:rgb(0, 0, 0)}"
            "main{container-type:inline-size}"
            "@container (min-width:100px){p{color:rgb(1, 2, 3)}}"
            "%s%s</style><main><p id=t>t</p></main>",
            mode == 1 ? "main{width:400px}"
                : mode == 2 ? "main{width:400px}html.x main{width:250px}" : "",
            mode == 0 ? "" : "@container (min-width:300px){.probe{color:rgb(4, 5, 6)}}");
        CHECK(length > 0 && (size_t) length < sizeof(page));
        BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
        CHECK(engine != NULL && browser_engine_commit_html(engine,
            "https://head-probe.test/", page, (size_t) length, true));
        NavigationSession *nav = browser_engine_navigation(engine);
        CHECK(stylesheet_has_container_queries(&nav->page.stylesheet));
        int script_length = snprintf(script, sizeof(script),
            "(()=>{for(let i=0;i<40;i++){%s"
            "const d=document.createElement('div');"
            "d.className='probe';"
            "d.style.backgroundColor='rgb('+i+', 0, 0)';"
            "%s.appendChild(d);"
            "const s=getComputedStyle(d);%s"
            "const c=s.backgroundColor;d.remove();"
            "if(c!=='rgb('+i+', 0, 0)')throw Error('colour '+c)}})()",
            mode == 2 ? "document.documentElement.classList.toggle('x');" : "",
            mode == 0 ? "document.head" : "document.querySelector('main')",
            mode == 1 ? "if(s.color!=='rgb(4, 5, 6)')throw Error('body query '+s.color);"
                : mode == 2 ? "if(s.color!==(i%2?'rgb(4, 5, 6)':'rgb(0, 0, 0)'))"
                             "throw Error('root query '+s.color);" : "");
        CHECK(script_length > 0 && (size_t) script_length < sizeof(script));
        ScriptResult result = {0};
        bool evaluated = script_runtime_evaluate_diagnostic(nav->page.runtime,
            script, "<head-probe>", &result);
        if (!evaluated || !result.success)
            fprintf(stderr, "container feature probe %u: %s\n", mode, result.error);
        CHECK(evaluated && result.success);
        CHECK(mode == 0 ? result.geometry_snapshot_builds == 0
                        : result.geometry_snapshot_builds >= 20);
        /* A body element's container-dependent style still lays out. */
        CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
            "(()=>{document.getElementById('t').dataset.k='1';"
            "globalThis.pocSummary=getComputedStyle("
            "document.getElementById('t')).color})()",
            "<head-probe-body>", &result) && result.success);
        CHECK(strcmp(result.summary, "rgb(1, 2, 3)") == 0);
        browser_engine_destroy(engine);
    }
    return 0;
}

static int test_computed_style_local_container_dependency(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.javascript.enabled = true;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    static const char page[] = "<!doctype html><style>"
        "#box{container-type:inline-size;width:250px}"
        "#box.wide{width:400px}.fresh #free{color:rgb(4, 5, 6)}"
        "@container (min-width:300px){#parent{--ink:rgb(1, 2, 3)}}"
        "#t{color:var(--ink, rgb(0, 0, 0))}"
        "</style><div id=box><div id=parent><span id=t>t</span></div>"
        "<span id=u style='font-size:calc(10cqw + 1px)'>u</span></div>"
        "<div id=free>Independent</div>";
    CHECK(engine != NULL && browser_engine_commit_html(engine,
        "https://container-style.test/probe", page, sizeof(page)-1u, true));
    NavigationSession *nav = browser_engine_navigation(engine);
    size_t snapshots = nav->page.script_result.geometry_snapshot_builds;
    ScriptResult result = {0};
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "globalThis.box=document.getElementById('box');"
        "globalThis.read=(id,property)=>getComputedStyle(document.getElementById(id))[property];"
        "document.documentElement.className='fresh';"
        "box.className='wide';"
        "if(read('free','color')!=='rgb(4, 5, 6)')throw Error('stale independent style');",
        "<independent-container-read>", &result) && result.success);
    CHECK(result.geometry_snapshot_builds == snapshots);
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "if(read('t','color')!=='rgb(1, 2, 3)')throw Error('stale inherited query');",
        "<inherited-container-read>", &result) && result.success);
    CHECK(result.geometry_snapshot_builds > snapshots);
    snapshots = result.geometry_snapshot_builds;
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "box.className='';"
        "if(read('u','fontSize')!=='26px')throw Error('stale inline container unit');",
        "<container-unit-read>", &result) && result.success);
    CHECK(result.geometry_snapshot_builds > snapshots);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

/* The container-free trial (computed_style_resolve): on a page with
   container queries, a style-only read whose answer no container query or
   unit reaches skips the layout flush; one that any such rule reaches,
   through the element, an ancestor, a var() value, a unit or a registered
   length, still flushes and answers the new container size. */
static const char container_trial_page[] =
    "<!doctype html><style>body{margin:0}"
    "#box{container-type:inline-size;width:250px}#box.wide{width:400px}"
    "#free.on{opacity:0.25;visibility:hidden;display:inline}"
    "@container (min-width:300px){#own{color:rgb(1, 2, 3);"
    "visibility:hidden;font-size:20px}#wrap{--x:rgb(4, 5, 6)}"
    "#anc{font-size:30px}}"
    "@container (min-width:100px){#px:has(.extra){"
    "border-bottom-color:rgb(1, 2, 3)}}"
    ".v{color:var(--x, rgb(0, 0, 0))}"
    "@property --gap{syntax:'<length>';inherits:true;initial-value:0px}"
    "#g{--gap:2em;border-left:var(--gap) solid}"
    "#cu{--u:calc(10cqw + 1px);font-size:var(--u)}"
    "</style><div id=box%s><div id=own><span id=kid>k</span></div>"
    "<div id=wrap><i id=v1 class=v>a</i><i id=v2 class=v>b</i></div>"
    "<span id=inl style='font-size:calc(10cqw + 1px)'>u</span>"
    "<span id=cu>c</span><div id=anc><b id=g>g</b></div>"
    "<div id=px><span id=py>y</span></div></div>"
    "<div id=free>Independent</div>";

static BrowserEngine *container_trial_open(bool wide)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.javascript.enabled = true;
    char error[256] = {0}, page[1400];
    int length = snprintf(page, sizeof(page), container_trial_page,
                          wide ? " class=wide" : "");
    if (length <= 0 || (size_t) length >= sizeof(page)) return NULL;
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    if (engine == NULL) return NULL;
    if (!browser_engine_commit_html(engine, "https://container-trial.test/",
                                    page, (size_t) length, true)) {
        browser_engine_destroy(engine);
        return NULL;
    }
    return engine;
}

static bool container_trial_run(NavigationSession *nav, const char *label,
                                const char *source, ScriptResult *result)
{
    bool ran = script_runtime_evaluate_diagnostic(nav->page.runtime, source,
                                                  label, result)
        && result->success;
    if (!ran) fprintf(stderr, "%s: %s\n", label, result->error);
    return ran;
}

static int test_computed_style_container_trial(void)
{
    BrowserEngine *engine = container_trial_open(false);
    CHECK(engine != NULL);
    NavigationSession *nav = browser_engine_navigation(engine);
    CHECK(stylesheet_has_container_queries(&nav->page.stylesheet));
    ScriptResult result = {0};
    CHECK(container_trial_run(nav, "<trial-setup>",
        "globalThis.box=document.getElementById('box');"
        "globalThis.read=(id,p)=>getComputedStyle(document.getElementById(id))[p];"
        "globalThis.expect=(id,p,want)=>{const got=read(id,p);"
        "if(got!==want)throw Error(id+' '+p+' '+got+' want '+want)};"
        "box.offsetWidth", &result));
    size_t builds = result.geometry_snapshot_builds;
    /* An element no container rule reaches: no flush. Opacity is outside
       the twelve properties the uncached proof answers. */
    CHECK(container_trial_run(nav, "<trial-free>",
        "const free=document.getElementById('free');"
        "free.className='on';expect('free','opacity','0.25');"
        "free.className='';expect('free','visibility','visible');"
        "free.className='on';expect('free','display','inline');", &result));
    if (result.geometry_snapshot_builds != builds)
        fprintf(stderr, "trial free reads built %zu snapshots\n",
                result.geometry_snapshot_builds - builds);
    CHECK(result.geometry_snapshot_builds == builds);
    /* Each read is the first after the container crosses the query: own
       rules, inheritance, var() (the second through the variable cache),
       inline and var() container units, a registered em length under a
       container-dependent font size. Every one flushes. */
    static const char *const reads[][4] = {
        {"own", "color", "rgb(0, 0, 0)", "rgb(1, 2, 3)"},
        {"kid", "color", "rgb(0, 0, 0)", "rgb(1, 2, 3)"},
        {"kid", "visibility", "visible", "hidden"},
        {"kid", "fontSize", "16px", "20px"},
        {"v1", "color", "rgb(0, 0, 0)", "rgb(4, 5, 6)"},
        {"v2", "color", "rgb(0, 0, 0)", "rgb(4, 5, 6)"},
        {"inl", "fontSize", "26px", "41px"},
        {"cu", "fontSize", "26px", "41px"},
        {"g", "borderLeftWidth", "32px", "60px"},
    };
    for (size_t i = 0; i < sizeof(reads) / sizeof(reads[0]); i++) {
        for (unsigned wide = 0; wide < 2; wide++) {
            char source[256];
            /* Settle the other width first, then cross. */
            int length = snprintf(source, sizeof(source),
                "box.className='%s';box.offsetWidth;box.className='%s';"
                "expect('%s','%s','%s')", wide ? "" : "wide",
                wide ? "wide" : "", reads[i][0], reads[i][1],
                reads[i][2 + wide]);
            CHECK(length > 0 && (size_t) length < sizeof(source));
            CHECK(container_trial_run(nav, "<trial-crossing>", source,
                                      &result));
        }
    }
    /* v2 after v1, the container unchanged and only an unrelated element
       written: the variable cache still holds --x from v1's lookup, and
       the read still flushes. */
    CHECK(container_trial_run(nav, "<trial-var-hit>",
        "box.className='wide';expect('v1','color','rgb(4, 5, 6)');"
        "document.getElementById('free').className='';", &result));
    builds = result.geometry_snapshot_builds;
    CHECK(container_trial_run(nav, "<trial-var-hit-read>",
        "expect('v2','color','rgb(4, 5, 6)')", &result));
    CHECK(result.geometry_snapshot_builds > builds);
    /* An entry cached while it consulted nothing, kept by its parent's key
       after :has() makes that parent match a container rule: the read
       flushes. */
    CHECK(container_trial_run(nav, "<trial-revalidated>",
        "expect('py','opacity','1');box.offsetWidth;"
        "const extra=document.createElement('i');extra.className='extra';"
        "document.getElementById('px').appendChild(extra);", &result));
    builds = result.geometry_snapshot_builds;
    CHECK(container_trial_run(nav, "<trial-revalidated-read>",
        "expect('py','opacity','1');"
        "expect('px','borderBottomColor','rgb(1, 2, 3)')", &result));
    CHECK(result.geometry_snapshot_builds > builds);
    /* A trial that found a consultation leaves nothing stale cached: after
       the crossing, every read matches a page opened wide. */
    static const char probe[] =
        "box.className='%s';box.offsetWidth;box.className='%s';"
        "pocSummary=['kid','own','v1','v2','g','cu','free','py']"
        ".map(id=>['color','visibility','fontSize','opacity',"
        "'borderLeftWidth','display'].map(p=>read(id,p)).join(',')).join(';')";
    char source[512], crossed[1024];
    int length = snprintf(source, sizeof(source), probe, "", "wide");
    CHECK(length > 0 && (size_t) length < sizeof(source));
    CHECK(container_trial_run(nav, "<trial-crossed>",
        "document.getElementById('free').className='';"
        "document.getElementById('px').textContent='';"
        "document.getElementById('px').innerHTML='<span id=py>y</span>'",
        &result));
    CHECK(container_trial_run(nav, "<trial-crossed-read>", source, &result));
    snprintf(crossed, sizeof(crossed), "%s", result.summary);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    engine = container_trial_open(true);
    CHECK(engine != NULL);
    nav = browser_engine_navigation(engine);
    CHECK(container_trial_run(nav, "<trial-fresh>",
        "globalThis.box=document.getElementById('box');"
        "globalThis.read=(id,p)=>getComputedStyle(document.getElementById(id))[p];"
        "globalThis.expect=(id,p,want)=>{const got=read(id,p);"
        "if(got!==want)throw Error(id+' '+p+' '+got+' want '+want)};"
        "pocSummary=['kid','own','v1','v2','g','cu','free','py']"
        ".map(id=>['color','visibility','fontSize','opacity',"
        "'borderLeftWidth','display'].map(p=>read(id,p)).join(',')).join(';')",
        &result));
    if (strcmp(crossed, result.summary) != 0)
        fprintf(stderr, "trial crossed %s\nfresh %s\n", crossed,
                result.summary);
    CHECK(strcmp(crossed, result.summary) == 0);
    /* A truncated layout: a container-free style-only read, written or
       not, does not complete it (no geometry snapshot); a used size does.
       The truncation is marked on the complete layout, which the read path
       cannot tell apart. */
    CHECK(nav->page.layout.content_limit_y == 0);
    builds = result.geometry_snapshot_builds;
    nav->page.layout.content_limit_y = nav->page.layout.height;
    CHECK(container_trial_run(nav, "<trial-truncated>",
        "expect('free','opacity','1');"
        "document.getElementById('free').className='on';"
        "expect('free','opacity','0.25');", &result));
    if (result.geometry_snapshot_builds != builds)
        fprintf(stderr, "trial truncated layout completed\n");
    CHECK(result.geometry_snapshot_builds == builds);
    CHECK(container_trial_run(nav, "<trial-truncated-used>",
        "pocSummary=read('box','width')", &result));
    if (strcmp(result.summary, "400px") != 0
        || result.geometry_snapshot_builds == builds)
        fprintf(stderr, "trial truncated used width=%s builds %zu->%zu\n",
                result.summary, builds, result.geometry_snapshot_builds);
    CHECK(strcmp(result.summary, "400px") == 0
          && result.geometry_snapshot_builds > builds);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

/* Custom properties take the same trial: a lookup that reaches no rule
   inside @container answers without the flush; one set inside @container,
   inherited, or substituted through var(), answers the new container
   size. */
static int test_computed_style_container_trial_custom(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.javascript.enabled = true;
    char error[256] = {0};
    static const char page[] = "<!doctype html><style>"
        "#box{container-type:inline-size;width:250px}#box.wide{width:400px}"
        "#free.on{--f:on}@container (min-width:300px){#cw{--c:on}}"
        "#ck{--e:var(--c, off)}"
        "</style><div id=box><div id=cw><span id=ck>k</span></div></div>"
        "<div id=free>f</div>";
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL && browser_engine_commit_html(engine,
        "https://container-trial.test/custom", page, sizeof(page) - 1u, true));
    NavigationSession *nav = browser_engine_navigation(engine);
    ScriptResult result = {0};
    CHECK(container_trial_run(nav, "<custom-setup>",
        "globalThis.box=document.getElementById('box');"
        "globalThis.read=(id,n)=>getComputedStyle(document.getElementById(id))"
        ".getPropertyValue(n).trim();"
        "globalThis.expect=(id,n,want)=>{const got=read(id,n);"
        "if(got!==want)throw Error(id+' '+n+' '+got+' want '+want)};"
        "box.offsetWidth", &result));
    size_t builds = result.geometry_snapshot_builds;
    CHECK(container_trial_run(nav, "<custom-free>",
        "document.getElementById('free').className='on';"
        "expect('free','--f','on')", &result));
    if (result.geometry_snapshot_builds != builds)
        fprintf(stderr, "trial custom free read built %zu snapshots\n",
                result.geometry_snapshot_builds - builds);
    CHECK(result.geometry_snapshot_builds == builds);
    static const char *const reads[][4] = {
        {"cw", "--c", "", "on"},
        {"ck", "--c", "", "on"},
        {"ck", "--e", "off", "on"},
    };
    for (size_t i = 0; i < sizeof(reads) / sizeof(reads[0]); i++) {
        for (unsigned wide = 0; wide < 2; wide++) {
            char source[256];
            int length = snprintf(source, sizeof(source),
                "box.className='%s';box.offsetWidth;box.className='%s';"
                "expect('%s','%s','%s')", wide ? "" : "wide",
                wide ? "wide" : "", reads[i][0], reads[i][1],
                reads[i][2 + wide]);
            CHECK(length > 0 && (size_t) length < sizeof(source));
            CHECK(container_trial_run(nav, "<custom-crossing>", source,
                                      &result));
        }
    }
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

/* The image takes width from a flex sibling that is a query container.
   A different width is not by itself a reason to lay the page out twice. */
static int test_image_publication_container_queries(void)
{
    for (unsigned crossed = 0; crossed < 2; crossed++) {
        BrowserDeviceProfile profile;
        browser_device_profile_psp3000(&profile);
        BrowserConfig config;
        browser_config_init(&config, &profile);
        config.javascript.enabled = true;
        config.resources.enabled = true;
        config.progressive_first_paint = false;
        char error[256] = {0}, page[768];
        int length = snprintf(page, sizeof(page),
            "<!doctype html><style>body{margin:0}"
            "#row{display:flex;width:480px}#box{flex:1;container-type:inline-size}"
            "#pic{flex:none}#t{height:10px}"
            "@container (width > %dpx){#t{height:30px}}"
            "</style><div id=row><div id=box><div id=t></div></div>"
            "<img id=pic></div>", crossed ? 300 : 100);
        CHECK(length > 0 && (size_t) length < sizeof(page));
        BrowserEngine *engine = browser_engine_create(&config, error,
                                                      sizeof(error));
        CHECK(engine != NULL && browser_engine_commit_html(engine,
            "https://container-image.test/", page, (size_t) length, true));
        NavigationSession *nav = browser_engine_navigation(engine);
        lxb_dom_node_t *root = lxb_dom_interface_node(nav->page.document.html);
        lxb_dom_node_t *box = test_reader_find_id(root, "box");
        lxb_dom_node_t *target = test_reader_find_id(root, "t");
        lxb_dom_node_t *image = test_reader_find_id(root, "pic");
        CHECK(box != NULL && target != NULL && image != NULL);
        const LayoutNodeBox *before = layout_box_for_node(&nav->page.layout, box);
        CHECK(nav->page.stylesheet.container_state_complete
              && before != NULL && before->width == 480);
        ScriptResult result = {0};
        CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
            "document.getElementById('pic').src='data:image/png;base64,"
            "iVBORw0KGgoAAAANSUhEUgAAAPoAAAABCAAAAADS0uw7AAAADElEQVR42mNgGLEAAAD7"
            "AAEEc13AAAAAAElFTkSuQmCC';",
            "<container-image-arrival>", &result) && result.success
            && navigation_relayout(nav));
        const LayoutNodeBox *after = layout_box_for_node(&nav->page.layout, box);
        const LayoutNodeBox *child = layout_box_for_node(&nav->page.layout, target);
        CHECK(image_resource_available(images_find_node(&nav->page.images, image))
              && after != NULL && after->width == 230
              && child != NULL && child->height == (crossed ? 10 : 30));
        CHECK(nav->page.layout.performance.resumable_passes
              == (crossed ? 2u : 1u));
        CHECK(browser_engine_shutdown(engine));
        browser_engine_destroy(engine);
    }
    return 0;
}

static int test_computed_style_tracks_container_geometry(void)
{
    CHECK(test_computed_style_container_trial() == 0);
    {
        BrowserEngine *trial = container_trial_open(false);
        CHECK(trial != NULL);
        NavigationSession *page = browser_engine_navigation(trial);
        ScriptResult run = {0};
        CHECK(container_trial_run(page, "<focus-setup>",
            "const host=document.createElement('div');document.body.appendChild(host);"
            "host.attachShadow({mode:'open'}).innerHTML='<slot></slot>';"
            "const a=document.createElement('button'),b=document.createElement('button');"
            "const style=document.createElement('style');"
            "style.textContent='body:focus-within {padding-top:2px}';"
            "document.head.appendChild(style);document.body.append(a,b);"
            "a.addEventListener('blur',()=>{});a.focus();a.offsetWidth;", &run));
        CHECK(navigation_relayout(page));
        CHECK(container_trial_run(page, "<settle-focus>", "b.offsetWidth", &run));
        size_t before = run.geometry_snapshot_builds;
        CHECK(container_trial_run(page, "<focus-switch>",
            "b.focus();if(document.activeElement!==b)throw Error('focus');", &run));
        CHECK(run.geometry_snapshot_builds == before);
        CHECK(browser_engine_shutdown(trial));
        browser_engine_destroy(trial);
    }
    CHECK(test_computed_style_container_trial_custom() == 0);
    CHECK(test_computed_style_local_container_dependency() == 0);
    CHECK(computed_style_container_geometry_case(false) == 0);
    CHECK(computed_style_container_geometry_case(true) == 0);
    CHECK(test_image_publication_container_queries() == 0);
    return 0;
}

/* getComputedStyle() reports resolved values, and only for the properties
   the engine supports. Every expectation here is an exact value: a test that
   merely required "not empty" would pass on a table of initial values while
   the cascade, inheritance and used sizes were all wrong. */
static int test_computed_grid_columns(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.javascript.enabled = true;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL);
    static const char page[] = "<!doctype html><style>body{margin:0}"
        "#g{display:grid;width:480px;gap:20px;grid-template-columns:"
        "repeat(auto-fill,minmax(200px,1fr))}"
        "#named{display:grid;width:480px;grid-template-columns:"
        "[first] 1fr [middle] 2fr [last]}"
        "#inline{display:inline-grid;width:480px;grid-template-columns:1fr 2fr}"
        "#sub{display:grid;grid-column:span 2;grid-template-columns:subgrid [local]}"
        "</style><div id=g><b>A</b><b>B</b><b>C</b></div>"
        "<div id=named><b>A</b><b>B</b></div>"
        "<div id=inline><b>A</b><b>B</b></div>"
        "<div style='display:grid;width:480px;grid-template-columns:1fr 2fr'>"
        "<div id=sub><b>A</b><b>B</b></div></div>"
        "<div style='display:grid;width:480px;grid-template-columns:1fr 2fr'>"
        "<a id=item style='padding:5px 10%;min-height:35px'></a></div>"
        "<center><p id=clipped style='position:absolute;height:fit-content;"
        "clip:rect(0,0,0,0)'>A</p></center>";
    CHECK(browser_engine_commit_html(engine, "https://grid-values.test/",
                                     page, sizeof(page) - 1, true));
    NavigationSession *nav = browser_engine_navigation(engine);
    CHECK(nav->page.runtime != NULL);
    ScriptResult result = {0};
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "globalThis.g=document.getElementById('g');"
        "pocSummary=getComputedStyle(g).gridTemplateColumns",
        "<used-grid-columns>", &result));
    CHECK(strcmp(result.summary, "230px 230px") == 0);
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "g.style.width='310px';pocSummary=getComputedStyle(g).gridTemplateColumns",
        "<resized-grid-columns>", &result));
    CHECK(strcmp(result.summary, "310px") == 0);
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "g.style.width='550px';pocSummary=getComputedStyle(g).gridTemplateColumns",
        "<resized-grid-columns>", &result));
    CHECK(strcmp(result.summary, "265px 265px") == 0);
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "pocSummary=getComputedStyle(document.getElementById('named')).gridTemplateColumns",
        "<named-grid-columns>", &result));
    CHECK(strcmp(result.summary, "[first] 160px [middle] 320px [last]") == 0);
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "pocSummary=getComputedStyle(document.getElementById('inline')).gridTemplateColumns",
        "<inline-grid-columns>", &result));
    CHECK(strcmp(result.summary, "160px 320px") == 0);
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "pocSummary=getComputedStyle(document.getElementById('sub')).gridTemplateColumns",
        "<subgrid-columns>", &result));
    CHECK(strcmp(result.summary, "subgrid [local] [] []") == 0);
    /* An inline element in a grid is a block, its padding refers to its
       area; a clipped box's content keyword is not a number of pixels. */
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "(()=>{const i=getComputedStyle(document.getElementById('item')),"
        "c=document.getElementById('clipped');pocSummary=[i.padding,i.width,"
        "i.height,c.getBoundingClientRect().height<100,"
        "getComputedStyle(c).textAlign].join()})()",
        "<grid-item-values>", &result));
    CHECK(strcmp(result.summary,
        "5px 16px,128px,35px,true,-webkit-center") == 0);
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "g.style.display='none';pocSummary=getComputedStyle(g).gridTemplateColumns",
        "<hidden-grid-columns>", &result));
    CHECK(strcmp(result.summary,
                 "repeat(auto-fill, minmax(200px, 1fr))") == 0);
    browser_engine_destroy(engine);
    return 0;
}

static int test_computed_style_resolved_values(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.javascript.enabled = true;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    static const char page[] =
        "<!doctype html><style>body{margin:0}"
        "#host{font-size:20px;line-height:1.5;text-align:right;direction:rtl;"
        "letter-spacing:2px;word-spacing:3px;list-style-type:square}"
        "#imp{line-height:30px!important;text-align:center!important}"
        "#flex{display:flex}#item{flex:2 3 40%;vertical-align:middle}"
        "#pct{line-height:150%;font-size:10px}#tab{tab-size:4}"
        "#half{width:50%;height:30px;padding:0 5px}"
        "#border{width:50%;box-sizing:border-box;padding:0 5px}"
        "#pctpad{width:50%;padding:0 10%}"
        "#pseudo{width:200px;height:100px}"
        "#pseudo::before{content:'b';display:block;width:20px;height:10px}"
        "#zero{line-height:0}#zerounit{line-height:0px}"
        "#zerolines{line-height:0}"
        "#zerofont{font:10px/0 serif}"
        "#gone{display:none}#gonesized{display:none;width:40px}"
        "#grand{width:800px;padding:0 10%}"
        "#narrow{width:400px;padding:0 10%}"
        "#nested{padding-left:10%;width:50%}"
        "#padhost{width:400px;padding:0 50px}"
        "#padhost::before{content:'b';display:block;padding-left:10%;"
        "width:20px}"
        "#ttop{vertical-align:text-top}#tbot{vertical-align:text-bottom}"
        "#cb{position:relative;width:400px;padding:0 20px}#cbwrap{width:100px}"
        "#cbabs{position:absolute;top:0;left:0;width:50px;padding:0 10%}"
        "#cbfix{position:fixed;top:0;left:0;width:50px;padding-left:10%}"
        "#cbin,#cbfin{padding-left:10%;width:20px}"
        "#invalidzero{line-height:23px;line-height:0banana}"
        "#invalidangle{line-height:24px;line-height:0deg}"
        "#invalidpercent{line-height:25px;line-height:0%%}"
        "#lhp::before{content:'b';font-size:10px;line-height:3}"
        "#lhq::before{content:'b';font-size:10px;line-height:150%}"
        "#calc0{line-height:calc(0)}#calc0px{line-height:calc(0px)}"
        "#calcdiff{line-height:calc(10px - 10px)}"
        "#calcsix{line-height:calc(2px * 3)}"
        "@supports (mix-blend-mode: multiply){#supblend{color:red}}"
        "#supblur{-webkit-backdrop-filter:blur(2px)}"
        "#strut{line-height:20px}#strutzero{line-height:0}"
        "#strutnext{line-height:20px}"
        "#inlwrap{width:400px}#inlpad{padding-left:10%}"
        "#badunit{line-height:23px;line-height:1banana}"
        "#badunit2{line-height:1.5;line-height:12garbage;font-size:10px}"
        "#rad{border-radius:1px 2px 3px 4px;direction:rtl;cursor:pointer;"
        "background-size:50% auto;margin:1px auto 3px 4px}"
        "#rad::before{content:'r'}"
        "#under{text-decoration:underline}"
        "#struck{text-decoration:line-through}"
        "</style>"
        "<div id=host><span id=child>x</span></div>"
        "<div id=imp style='line-height:10px;text-align:left'>y</div>"
        "<div id=flex><div id=item>z</div><div id=plainitem>w</div></div>"
        "<div id=pct>p</div><pre id=tab>t</pre><div id=plain>q</div>"
        "<div id=inl style='line-height:inherit;"
        "letter-spacing:var(--nope, 1px);word-spacing:2em'>i</div>"
        "<div id=frac style='letter-spacing:.5px'><span id=fracchild>f</span></div>"
        "<div id=negfrac style='letter-spacing:calc(-.25px - .25px)'>f</div>"
        "<ol><li id=ordered>o</li></ol>"
        "<div id=half>h</div><div id=border>b</div>"
        "<div id=pctpad>p</div><div id=pseudo>s</div>"
        "<span id=sized style='width:100px;height:50px'>i</span>"
        "<div id=zero>z</div><div id=zerounit>z</div><div id=zerofont>z</div>"
        "<div id=gone>g</div><div id=gonesized>g</div>"
        "<div id=grand><div id=narrow><div id=nested>n</div></div></div>"
        "<div id=padhost>p</div>"
        "<span id=ttop>t</span><span id=tbot>t</span>"
        "<p id=under>u<span id=underchild>c</span></p>"
        "<p id=struck>s</p><a id=link href='/x'>l</a><div id=rad>r</div>"
        "<div id=cb><div id=cbwrap><div id=cbabs><div id=cbin>x</div></div>"
        "<div id=cbfix><div id=cbfin>y</div></div></div></div>"
        "<div id=supblend>s</div><div id=supblur>b</div>"
        "<div id=inlurl style='background:url(data:image/png;base64,AA) "
        "no-repeat;color:red;color:blue'>u</div>"
        "<div id=strut><span id=strutzero>t</span></div>"
        "<div id=strutnext>n</div>"
        "<div id=inlwrap><span><span><span id=inlpad>p</span></span>"
        "wrapper text</span></div>"
        "<div id=badunit>b</div><div id=badunit2>b</div>"
        "<div id=lhp>p</div><div id=lhq>q</div><div id=calc0>a</div>"
        "<div id=calc0px>b</div><div id=calcdiff>c</div>"
        "<div id=calcsix>d</div><div id=invalidzero>i</div>"
        "<div id=invalidangle>a</div><div id=invalidpercent>p</div>"
        "<div id=zerolines>Visible<br>overflow<br>text</div>"
        "<div id=empty-auto><span style='display:none'>Hidden</span></div>";
    CHECK(engine != NULL && browser_engine_commit_html(engine,
        "https://style-values.test/", page, sizeof(page) - 1, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    script_runtime_set_synchronous_layout_callback(navigation->page.runtime,
        computed_style_test_flush, navigation);
    ScriptResult result = {0};
    static const char source[] =
        "(()=>{const bad=[];"
        /* A real zero-height box is not a missing layout. No fallback style
           walk should run merely because a hidden descendant exists. */
        "{const original=getComputedStyle;let reads=0;"
        "globalThis.getComputedStyle=(...args)=>{reads++;return original(...args)};"
        "let rect;try{rect=document.getElementById('empty-auto').getBoundingClientRect()}"
        "finally{globalThis.getComputedStyle=original}"
        "if(rect.height!==0||reads!==0)bad.push('empty authoritative='+rect.height+':'+reads);}"
        "const want=(id,name,expected)=>{const got=getComputedStyle("
        "document.getElementById(id)).getPropertyValue(name);"
        "if(got!==expected)bad.push(id+'.'+name+'='+JSON.stringify(got));};"
        /* Authored through a stylesheet, then inherited. A unitless
           line-height is resolved against each element's own font size. */
        "for(const id of['host','child']){want(id,'line-height','30px');"
        "want(id,'text-align','right');want(id,'direction','rtl');"
        "want(id,'letter-spacing','2px');want(id,'word-spacing','3px');"
        "want(id,'list-style-type','square');}"
        "want('child','vertical-align','baseline');"
        /* Raw inline text must never stand in for the resolved value. */
        "want('imp','line-height','30px');want('imp','text-align','center');"
        "want('inl','line-height','normal');"
        "want('inl','letter-spacing','1px');"
        "want('frac','letter-spacing','0.5px');"
        "want('fracchild','letter-spacing','0.5px');"
        "want('negfrac','letter-spacing','-0.5px');"
        "want('inl','word-spacing','32px');"
        /* Scaled integer fields decode to CSS numbers. */
        "want('item','flex-grow','2');want('item','flex-shrink','3');"
        "want('item','flex-basis','40%');"
        "want('item','vertical-align','middle');"
        "want('plainitem','flex-grow','0');"
        "want('plainitem','flex-shrink','1');"
        "want('plainitem','flex-basis','auto');"
        "want('pct','line-height','15px');want('tab','tab-size','4');"
        /* Initial values, including `normal` where layout uses a number. */
        "want('plain','line-height','normal');"
        "want('plain','text-align','start');want('plain','direction','ltr');"
        "want('plain','letter-spacing','normal');"
        "want('plain','word-spacing','0px');"
        "want('plain','vertical-align','baseline');"
        "want('plain','writing-mode','horizontal-tb');"
        "want('plain','unicode-bidi','normal');want('plain','tab-size','8');"
        "want('plain','table-layout','auto');"
        "want('plain','list-style-type','disc');"
        "want('plain','aspect-ratio','auto');"
        "want('ordered','list-style-type','decimal');"
        /* An out-of-flow box resolves percentages against its containing
           block: the positioned ancestor's padding box (400 + 2 * 20), not
           the 100px static wrapper it sits in; a fixed box uses the initial
           containing block. Layout must place the content where CSSOM says
           the padding ends. */
        "want('cbabs','padding-left','44px');"
        "want('cbabs','padding','0px 44px');"
        "want('cbin','padding-left','5px');"
        "want('cbfin','padding-left','5px');"
        "want('invalidzero','line-height','23px');"
        "want('invalidangle','line-height','24px');"
        "want('invalidpercent','line-height','25px');"
        "const inset=(outer,inner)=>document.getElementById(inner)"
        ".getBoundingClientRect().left-document.getElementById(outer)"
        ".getBoundingClientRect().left;"
        "if(inset('cbabs','cbin')!==44)bad.push('abs layout='+"
        "inset('cbabs','cbin'));"
        "const fixedPad=getComputedStyle(document.getElementById('cbfix'))"
        ".paddingLeft;if(fixedPad!==Math.round(innerWidth/10)+'px'"
        "||inset('cbfix','cbfin')!==parseInt(fixedPad))"
        "bad.push('fixed='+fixedPad+' layout='+inset('cbfix','cbfin'));"
        /* A pseudo-element resolves a relative line-height against its own
           font size, like an element. */
        "for(const[id,expected]of[['lhp','30px'],['lhq','15px']]){"
        "const got=getComputedStyle(document.getElementById(id),'::before')"
        ".lineHeight;if(got!==expected)bad.push(id+'::before='+got);}"
        /* A zero line-height run must not collapse its parent's line: the
           block keeps its own line-height as a strut, so the next block
           starts below it. */
        "{const strut=document.getElementById('strut').getBoundingClientRect(),"
        "next=document.getElementById('strutnext').getBoundingClientRect();"
        "if(strut.height!==20||next.top!==strut.top+20)"
        "bad.push('strut='+strut.height+'/'+next.top);}"
        /* Inline wrappers are not containing blocks: the percentage refers
           to the nearest block container (400px), not the span's box. */
        "want('inlpad','padding-left','40px');"
        /* An unknown unit is invalid and must not overwrite the earlier
           valid declaration, nor read as pixels. */
        "want('badunit','line-height','23px');"
        "want('badunit2','line-height','15px');"
        /* A `;` inside url() does not end an inline declaration, and the
           last declaration of a name wins; rewriting one property keeps the
           others byte for byte. */
        "{const inl=document.getElementById('inlurl');"
        "if(inl.style.background!=='url(\"data:image/png;base64,AA\") no-repeat'"
        "||inl.style.color!=='blue')bad.push('inline='+inl.style.background"
        "+'/'+inl.style.color);inl.style.color='';"
        "if(inl.getAttribute('style')!=="
        "'background: url(data:image/png;base64,AA) no-repeat;')"
        "bad.push('inline-set='+inl.getAttribute('style'));}"
        /* @supports and CSS.supports agree with what the cascade retains
           and applies, including vendor aliases; values the engine does
           not act on stay unsupported. */
        "for(const[p,v]of[['backdrop-filter','blur(4px)'],"
        "['-webkit-backdrop-filter','blur(2px)'],['mix-blend-mode','multiply'],"
        "['mix-blend-mode','overlay'],['mix-blend-mode','difference'],"
        "['hyphens','auto'],['tab-size','4'],['tab-size','4px'],"
        "['font-kerning','none'],['font-variant-numeric','tabular-nums'],"
        "['font-variant-numeric','proportional-nums'],"
        "['text-rendering','optimizeLegibility'],['color-scheme','light dark'],"
        "['backface-visibility','hidden'],['transform-style','preserve-3d'],"
        "['border-image-source','linear-gradient(red, rgb(0,0,0))'],"
        "['contain-intrinsic-size','auto 300px'],['user-select','none'],"
        "['-webkit-user-select','TEXT'],['touch-action','PaN-X pAn-Y'],"
        "['resize','horizontal'],['text-wrap-style','balance'],"
        "['isolation','isolate'],['scroll-behavior','smooth'],"
        "['scrollbar-width','thin'],['scroll-snap-stop','always'],"
        "['break-inside','avoid-column'],['break-inside','revert-layer'],"
        "['backdrop-filter','saturate(2) blur(calc(1px + 1px))'],"
        "['clip-path','polygon(0 0,9px 0,0 9px)'],['clip-path','border-box'],"
        "['clip-path','inset(1px) border-box'],['display','-webkit-box'],"
        "['border-image','url(a.png) 30 stretch'],['mask','url()'],"
        "['border-image','linear-gradient(red,blue) 1 / 2px stretch'],"
        "['mask-position','initial'],['text-decoration-color','red'],"
        "['text-decoration-thickness','from-font'],"
        "['text-underline-offset','.25em']])"
        "if(!CSS.supports(p,v))bad.push('supports '+p);"
        "for(const[p,v]of[['mix-blend-mode','darkest'],['hyphens','banana'],"
        "['backdrop-filter','banana(1)'],['tab-size','-4px'],"
        "['clip-path','border-boxes'],['border-image','banana'],"
        "['border-image-repeat','banana'],"
        "['user-select','text auto'],['touch-action','pan-x pan-x'],"
        "['resize','horizont'],['text-wrap-style','balanced'],"
        "['isolation','isolated'],['scroll-behavior','smooth auto'],"
        "['scrollbar-width','thin!'],['scroll-snap-stop','normal always'],"
        "['break-inside','avoid-col']])"
        "if(CSS.supports(p,v))bad.push('over-supports '+p+':'+v);"
        "want('supblend','color','rgb(255, 0, 0)');"
        "want('supblur','backdrop-filter','blur(2px)');"
        /* A calculated zero is an authored zero, not `normal`. */
        "want('calc0','line-height','0px');"
        "want('calc0px','line-height','0px');"
        "want('calcdiff','line-height','0px');"
        "want('calcsix','line-height','6px');"
        /* A logical radius that was not authored maps to its physical
           corner: under rtl the inline start is the right-hand side. */
        "want('rad','border-start-start-radius','2px');"
        "want('rad','border-start-end-radius','1px');"
        "want('rad','border-end-start-radius','3px');"
        "want('rad','border-end-end-radius','4px');"
        "want('rad','background-size','50%');"
        "want('rad','margin','1px 0px 3px 4px');"
        /* A pseudo-element has the sparse properties too: inherited ones
           come from its originating element, the rest are initial. */
        "const radBefore=getComputedStyle(document.getElementById('rad'),"
        "'::before');"
        "for(const[name,expected]of[['cursor','pointer'],['tab-size','8'],"
        "['user-select','auto'],['scroll-margin-top','0px'],"
        "['border-end-end-radius','0px']])"
        "if(radBefore.getPropertyValue(name)!==expected)bad.push('before.'+"
        "name+'='+JSON.stringify(radBefore.getPropertyValue(name)));"
        /* Keywords layout treats as baseline still report as authored. */
        "want('ttop','vertical-align','text-top');"
        "want('tbot','vertical-align','text-bottom');"
        /* text-decoration-line is not inherited: a child of an underlined
           element draws the ancestor's line but declares none. Only the
           underline is retained; other lines are not painted either. */
        "want('under','text-decoration-line','underline');"
        "want('underchild','text-decoration-line','none');"
        "want('link','text-decoration-line','underline');"
        "want('plain','text-decoration-line','none');"
        "want('struck','text-decoration-line','line-through');"
        /* Width and height resolve to used pixels when there is a box. */
        /* No viewport declaration, so the page lays out at the 980 px
           fallback width. A percentage comes back in pixels. `width` names
           the content box by default and the border box under
           box-sizing:border-box, so both halves report 490px even though
           one of them also has 10px of padding outside that. */
        "want('plain','width','980px');"
        "want('half','width','490px');want('half','height','30px');"
        "want('border','width','490px');"
        "const auto=getComputedStyle(document.getElementById('plain')).height;"
        "if(!/^[1-9][0-9]*px$/.test(auto))bad.push('plain.height='+auto);"
        "if(getComputedStyle(document.getElementById('child')).width!=='auto')"
        "bad.push('inline width');"
        /* Percentage padding is a packed value until it is resolved against
           the containing block: 10% of 980 on each side. Subtracting the
           packed value once made this width 0px. */
        "want('pctpad','width','490px');"
        "want('pctpad','padding-left','98px');"
        "want('pctpad','padding','0px 98px');"
        "if(document.getElementById('pctpad').getBoundingClientRect().width"
        "!==686)bad.push('pctpad box');"
        /* Percentages chain: each level resolves against its own
           containing block's content box. #grand's 10% is of the 980px page;
           #narrow's is of #grand's 800px content box, not of its own 560px
           padding box (which is what a one-level approximation used, giving
           #nested 44px); #nested's is of #narrow's 400px content box. */
        "want('grand','padding-left','98px');want('grand','width','800px');"
        "want('narrow','padding-left','80px');want('narrow','width','400px');"
        "want('nested','padding-left','40px');want('nested','width','200px');"
        /* A pseudo-element's containing block is its originating element's
           content box (400px), not that element's parent (980px). */
        "const padded=getComputedStyle("
        "document.getElementById('padhost'),'::before');"
        "if(padded.paddingLeft!=='40px'||padded.width!=='20px')"
        "bad.push('pseudo padding='+padded.paddingLeft+'/'+padded.width);"
        /* A pseudo-element is not its originating element's box. */
        "const before=getComputedStyle("
        "document.getElementById('pseudo'),'::before');"
        "if(before.width!=='20px'||before.height!=='10px')"
        "bad.push('pseudo='+before.width+'x'+before.height);"
        "want('pseudo','width','200px');want('pseudo','height','100px');"
        /* Width and height do not apply to a non-replaced inline, so its
           authored values come back rather than its text box. */
        "want('sized','width','100px');want('sized','height','50px');"
        /* An authored zero is not the `normal` keyword. */
        "want('zero','line-height','0px');"
        "want('zerounit','line-height','0px');"
        "want('zerofont','line-height','0px');"
        "want('zerolines','height','0px');"
        /* No box: the computed value, which is `auto` when nothing is set. */
        "want('gone','width','auto');want('gone','height','auto');"
        "want('gonesized','width','40px');"
        /* The supported set: one list, no shorthands or aliases in it. */
        "const style=getComputedStyle(document.getElementById('plain'));"
        "const names=[...style];"
        "if(names.length!==style.length||names.length<150)"
        "bad.push('length='+style.length);"
        "if(names.join()!==[...names].sort().join()"
        "||new Set(names).size!==names.length)bad.push('order');"
        "for(const name of['flex','padding','overflow','gap',"
        "'-webkit-user-select'])"
        "if(names.includes(name))bad.push('enumerated '+name);"
        "for(const name of['height','lineHeight','line-height','cssFloat',"
        "'flexGrow','flex','--anything'])"
        "if(!(name in style))bad.push('missing '+name);"
        "if('bogusProperty' in style)bad.push('bogus');"
        "if(style[0]!==names[0]||style.item(names.length)!==''"
        "||Object.keys(style).length!==names.length)bad.push('indexed');"
        "const empty=names.filter(name=>style.getPropertyValue(name)==='');"
        "if(empty.length)bad.push('empty:'+empty.join('/'));"
        /* Registered but deliberately not enumerated: shorthands and legacy
           aliases are still attributes of the declaration, with values. */
        "for(const name of['border-image','border-radius','border-width',"
        "'flex','gap','overflow','overscroll-behavior','padding',"
        "'place-content','place-items','place-self','scroll-margin',"
        "'scroll-padding','text-wrap','-webkit-appearance',"
        "'-webkit-backdrop-filter','-webkit-user-select',"
        "'-webkit-text-size-adjust'])"
        "if(!(name in style)||style.getPropertyValue(name)===''"
        "||names.includes(name))bad.push('unlisted '+name);"
        /* The object is live across attachment, mutation and detachment,
           and a disconnected element has an empty declaration block. */
        "const node=document.createElement('div'),live=getComputedStyle(node);"
        "if(live.length!==0||live.display!==''||live.item(0)!==''"
        "||[...live].length!==0||!('display' in live))bad.push('detached');"
        "document.body.appendChild(node);"
        "if(live.length!==names.length||live.display!=='block'"
        "||live.textAlign!=='start')bad.push('attached');"
        "node.style.textAlign='center';"
        "if(live.textAlign!=='center')bad.push('mutated');"
        "node.remove();"
        "if(live.length!==0||live.display!=='')bad.push('removed');"
        "if(bad.length)throw Error(bad.join(' | '));})()";
    bool evaluated = script_runtime_evaluate_diagnostic(
        navigation->page.runtime, source, "<computed-resolved-values>",
        &result);
    if (!evaluated || !result.success)
        fprintf(stderr, "computed style: %s\n", result.error);
    CHECK(evaluated && result.success);
    /* Zero line-height overlaps the lines; it must not erase their glyph
       commands or advance the three baselines as normal-height lines. */
    size_t zero_ink_count = 0;
    int zero_ink_y = 0;
    for (size_t i = 0; i < navigation->page.layout.count; i++) {
        const DrawCommand *command = &navigation->page.layout.commands[i];
        if (command->type != DRAW_TEXT
            || (command->radius & LAYOUT_TEXT_ZERO_LINE_HEIGHT) == 0)
            continue;
        if ((command->text_length == 7
             && memcmp(command->text, "Visible", 7) == 0)
            || (command->text_length == 8
                && memcmp(command->text, "overflow", 8) == 0)
            || (command->text_length == 4
                && memcmp(command->text, "text", 4) == 0)) {
            CHECK(command->height > 0 && command->width > 0);
            if (zero_ink_count == 0) zero_ink_y = command->y;
            CHECK(command->y == zero_ink_y);
            zero_ink_count++;
        }
    }
    CHECK(zero_ink_count == 3);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

/* Every property the computed-style registry answers for, read from a fixture
   page which authors most of them, across ordinary elements, replaced and
   form content, a table cell, both pseudo-elements, display:none, and an SVG
   shape. The checked-in golden makes any change to a resolved value a
   reviewable diff; with `golden_path` NULL the dump is only written, which is
   how the golden is regenerated:

     tilefinch-browser-engine-tests --computed-style-dump FIXTURE OUTPUT */
static int computed_style_dump(const char *fixture_path,
                               const char *output_path,
                               const char *golden_path)
{
    static char page[16384];
    FILE *fixture = fopen(fixture_path, "rb");
    CHECK(fixture != NULL);
    size_t page_length = fread(page, 1, sizeof(page), fixture);
    fclose(fixture);
    CHECK(page_length > 0 && page_length < sizeof(page));

    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.javascript.enabled = true;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL && browser_engine_commit_html(engine,
        "https://style-dump.test/", page, page_length, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    script_runtime_set_synchronous_layout_callback(navigation->page.runtime,
        computed_style_test_flush, navigation);

    /* Enumerable longhands come from the declaration itself. The rest are
       names enumeration omits: registered shorthands and aliases, SVG
       presentation attributes, custom properties, and names nothing
       supports. Missing one here only narrows the dump. */
    static const char setup[] =
        "(()=>{const names=[...getComputedStyle(document.body)].concat(["
        "'-webkit-appearance','-webkit-backdrop-filter',"
        "'-webkit-text-size-adjust','-webkit-user-select','border-image',"
        "'border-radius','border-width','flex','gap','overflow',"
        "'overscroll-behavior','padding','place-content','place-items',"
        "'place-self','scroll-margin','scroll-padding','text-wrap',"
        "'transition-duration','fill','stroke','stroke-width',"
        "'--accent','--gap','--local','--missing','bogus-property','margin',"
        "'border','font','background']);"
        "const targets=[];for(const node of document.querySelectorAll('[id]'))"
        "targets.push([node.id,null]);"
        "targets.push(['host','::before'],['host','::after'],"
        "['plain','::before'],['lhpseudo','::before']);"
        "globalThis.__dump={names,targets};"
        "globalThis.pocSummary=names.length+' '+targets.length;})()";
    ScriptResult result = {0};
    CHECK(script_runtime_evaluate_diagnostic(
              navigation->page.runtime, setup, "<computed-style-dump>",
              &result) && result.success);
    unsigned name_count = 0, target_count = 0;
    CHECK(sscanf(result.summary, "%u %u", &name_count, &target_count) == 2
          && name_count >= 150 && target_count >= 10);

    FILE *output = fopen(output_path, "wb");
    CHECK(output != NULL);
    const unsigned chunk = 8;
    for (unsigned target = 0; target < target_count; target++) {
        for (unsigned first = 0; first < name_count; first += chunk) {
            char source[512];
            snprintf(source, sizeof(source),
                "(()=>{const[id,pseudo]=__dump.targets[%u],"
                "style=getComputedStyle(document.getElementById(id),pseudo);"
                "globalThis.pocSummary=(%u?'':'## '+id+(pseudo||'')+'\\n')+"
                "__dump.names.slice(%u,%u).map(name=>name+': '+"
                "JSON.stringify(style.getPropertyValue(name))).join('\\n');"
                "})()", target, first, first, first + chunk);
            bool evaluated = script_runtime_evaluate_diagnostic(
                navigation->page.runtime, source, "<computed-style-dump>",
                &result);
            if (!evaluated || !result.success)
                fprintf(stderr, "computed style dump: %s\n", result.error);
            /* A full summary buffer means a truncated chunk. */
            CHECK(evaluated && result.success
                  && strlen(result.summary) + 1 < sizeof(result.summary));
            fprintf(output, "%s\n", result.summary);
        }
    }
    fclose(output);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    if (golden_path == NULL) return 0;

    FILE *actual = fopen(output_path, "rb");
    FILE *golden = fopen(golden_path, "rb");
    CHECK(actual != NULL && golden != NULL);
    char actual_line[1024], golden_line[1024];
    char heading[128] = "";
    unsigned differences = 0;
    for (;;) {
        char *got = fgets(actual_line, sizeof(actual_line), actual);
        char *want = fgets(golden_line, sizeof(golden_line), golden);
        if (got == NULL && want == NULL) break;
        if (got != NULL && got[0] == '#')
            snprintf(heading, sizeof(heading), "%s", got);
        if (got == NULL || want == NULL || strcmp(got, want) != 0) {
            if (differences++ < 20)
                fprintf(stderr, "computed style golden: under %s  want %s"
                        "  got  %s", heading,
                        want == NULL ? "(end)\n" : want,
                        got == NULL ? "(end)\n" : got);
            if (got == NULL || want == NULL) break;
        }
    }
    fclose(actual);
    fclose(golden);
    if (differences != 0)
        fprintf(stderr, "computed style golden: %u line(s) differ; if the "
                "change is intended, regenerate with --computed-style-dump\n",
                differences);
    CHECK(differences == 0);
    return 0;
}

static char *geometry_refusal_page(size_t cells)
{
    static const char head[] =
        "<!doctype html><html><head><style>.cell{padding:1px;margin:1px}"
        "</style></head><body>";
    static const char cell[] = "<div class=cell>cell text</div>";
    size_t capacity = sizeof(head) + cells * (sizeof(cell) - 1u)
        + sizeof("</body></html>");
    char *page = malloc(capacity);
    if (page == NULL) return NULL;
    char *at = page;
    memcpy(at, head, sizeof(head) - 1u);
    at += sizeof(head) - 1u;
    for (size_t i = 0; i < cells; i++) {
        memcpy(at, cell, sizeof(cell) - 1u);
        at += sizeof(cell) - 1u;
    }
    memcpy(at, "</body></html>", sizeof("</body></html>"));
    return page;
}

/* A geometry read over a dirty layout builds one. When the budget refuses
   that build, the next read on the same inputs must not pay for another
   partial build ending at the same refusal: a loop over a page's cells would
   multiply a layout by its reads. */
static int test_geometry_refusal_not_retried_read_by_read(void)
{
    char *page = geometry_refusal_page(2000u);
    CHECK(page != NULL);
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.javascript.enabled = true;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL && browser_engine_commit_html(engine,
        "https://geometry-refusal.test/", page, strlen(page), true));
    free(page);
    NavigationSession *navigation = browser_engine_navigation(engine);
    ScriptRuntime *runtime = navigation->page.runtime;
    Budget *budget = navigation->budget;
    CHECK(runtime != NULL);

    /* Leave far less room than this page's layout needs. */
    document_note_connected_mutation(&navigation->page.document);
    size_t room = 96u * 1024u;
    CHECK(budget_remaining(budget) > room);
    void *ballast = budget_malloc(budget, budget_remaining(budget) - room);
    CHECK(ballast != NULL);
    size_t failures = budget->failure_count;
    CHECK(!script_runtime_flush_geometry_layout(runtime, &navigation->viewport));
    CHECK(budget->failure_count > failures);

    /* The same inputs and the same room: answered without building. */
    failures = budget->failure_count;
    size_t allocations = budget->allocation_count;
    for (int read = 0; read < 8; read++) {
        CHECK(!script_runtime_flush_geometry_layout(
            runtime, &navigation->viewport));
        CHECK(budget->failure_count == failures);
        CHECK(budget->allocation_count == allocations);
    }

    /* A DOM change is a new input, tried once. */
    document_note_connected_mutation(&navigation->page.document);
    CHECK(!script_runtime_flush_geometry_layout(runtime, &navigation->viewport));
    CHECK(budget->failure_count > failures);
    failures = budget->failure_count;
    CHECK(!script_runtime_flush_geometry_layout(runtime, &navigation->viewport));
    CHECK(budget->failure_count == failures);

    /* Room coming back is too, and script reads the current layout again. */
    budget_free(budget, ballast);
    CHECK(script_runtime_flush_geometry_layout(runtime, &navigation->viewport));
    browser_engine_destroy(engine);
    return 0;
}

/* A layout reuse cache is an accelerator: it must not cost script the current
   geometry. Across a range of room just short of this page's layout, each
   read after a resize answers the new height unless the cache is already
   gone and the build still does not fit. */
static int test_geometry_refusal_gives_up_reuse_cache(void)
{
    char *page = geometry_refusal_page(3000u);
    CHECK(page != NULL);
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.javascript.enabled = true;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL && browser_engine_commit_html(engine,
        "https://geometry-refusal.test/", page, strlen(page), true));
    free(page);
    NavigationSession *navigation = browser_engine_navigation(engine);
    Budget *budget = navigation->budget;
    size_t recoveries = 0;
    int height = 40;
    /* Above the pressure check that evicts the cache before the build. */
    for (size_t room = 2048u * 1024u; room >= 960u * 1024u;
         room -= 64u * 1024u) {
        CHECK(navigation_relayout(navigation));
        CHECK(navigation->page.layout_reuse != NULL);
        height++;
        char resize[128], read[128];
        snprintf(resize, sizeof(resize),
            "document.querySelector('.cell').style.height='%dpx'", height);
        snprintf(read, sizeof(read),
            "globalThis.pocSummary=String("
            "document.querySelector('.cell').offsetHeight)");
        ScriptResult result = {0};
        CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
            resize, "<resize>", &result) && result.success);
        CHECK(budget_remaining(budget) > room);
        void *ballast = budget_malloc(budget, budget_remaining(budget) - room);
        CHECK(ballast != NULL);
        size_t failures = budget->failure_count;
        memset(&result, 0, sizeof(result));
        CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
            read, "<read>", &result) && result.success);
        bool refused = budget->failure_count > failures;
        bool current = atoi(result.summary) == height + 2;
        budget_free(budget, ballast);
        if (!current) CHECK(navigation->page.layout_reuse == NULL);
        if (refused && current && navigation->page.layout_reuse == NULL) {
            recoveries++;
            break;
        }
    }
    /* The range does reach builds which only fit once the cache is gone. */
    CHECK(recoveries > 0);
    browser_engine_destroy(engine);
    return 0;
}

/* Stylesheet transitions reach getComputedStyle through the cascade, and a
   page waiting on transitionend gets it whether the listener came before or
   after the class change, through an ancestor's class, or from an inline
   (Swiper-style) transition; `transition: none` and display:none give none. */
static int test_css_transition_lifecycle(void)
{
    static const char page[] =
        "<!doctype html><html><head><style>"
        ".panel{opacity:1;transition:opacity 40ms ease-in 10ms,transform 60ms}"
        ".panel.hide{opacity:0}.panel.move{transform:translateX(10px)}"
        ".menu{transition:all 50ms}body.open .menu{opacity:.5}"
        ".none{transition:none}.none.hide{opacity:0}"
        "#long{transition:-webkit-transform .3s cubic-bezier(.2,.8,.2,1),"
        "opacity 300ms steps(4,end)}"
        "#inl{transition:opacity 1s}"
        ".delegated.ready .leaf{transform:translateX(10px);"
        "transition:transform 40ms}"
        ".delegated.ready.shift .leaf{transform:translateX(20px)}"
        "#flushed{width:120px}"
        "</style></head><body>"
        "<div id=a class=panel>a</div><div id=b class=panel>b</div>"
        "<div id=c class=menu>c</div><div id=d class=none>d</div>"
        "<div id=e class=panel>e</div><div id=long>l</div>"
        "<div id=inl style='transition: color 2s linear 1s'>i</div>"
        "<div id=sw>s</div>"
        "<section id=parent class=delegated><div class=leaf>x</div></section>"
        "<section id=late class=delegated><div class=leaf>x</div></section>"
        "<section id=concealed class=delegated style='display:none'>"
        "<div class=leaf>x</div></section>"
        "<section id=covered class=delegated><div class=leaf>x</div></section>"
        "<section id=flushed class='delegated ready' style='display:none'>"
        "<div class=leaf>x</div></section>"
        "<div style='width:120px'><div id=forced-auto style='display:none'>"
        "auto-sized child</div></div>"
        "</body></html>";
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.javascript.enabled = true;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL && browser_engine_commit_html(engine,
        "https://transition.test/", page, sizeof(page) - 1u, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    /* Use the actual committed browser wiring, not the synthetic flush
       callback used by the detailed transition timing checks below. */
    ScriptResult forced_result = {0};
    CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
        "(()=>{const n=document.getElementById('forced-auto');"
        "n.style.display='block';const first=n.offsetWidth;"
        "n.parentNode.style.width='160px';"
        "globalThis.pocSummary=[first,n.offsetWidth,n.offsetWidth].join(',');"
        "n.parentNode.style.width='120px';"
        "n.style.display='none'})()", "<committed-geometry-flush>",
        &forced_result) && forced_result.success);
    if (strcmp(forced_result.summary, "120,160,160") != 0)
        fprintf(stderr, "committed forced width=%s\n", forced_result.summary);
    CHECK(strcmp(forced_result.summary, "120,160,160") == 0);
    CHECK(script_runtime_has_pending_mutations(navigation->page.runtime));
    CHECK(script_runtime_flush_geometry_layout(navigation->page.runtime,
                                               &navigation->viewport));
    /* A same-generation read is allocation-free; refusal on a later build
       does not retire the realm or consume the browser's pending work. */
    ViewportContext different_viewport = navigation->viewport;
    different_viewport.css_width++;
    LayoutDocument declined_geometry = {0};
    CHECK(!script_runtime_take_geometry_layout(navigation->page.runtime,
        &different_viewport, &declined_geometry));
    budget_inject_failure_after(navigation->budget, 0);
    CHECK(script_runtime_flush_geometry_layout(navigation->page.runtime,
                                               &navigation->viewport));
    document_note_connected_mutation(&navigation->page.document);
    CHECK(!script_runtime_take_geometry_layout(navigation->page.runtime,
        &navigation->viewport, &declined_geometry));
    CHECK(!script_runtime_flush_geometry_layout(navigation->page.runtime,
                                                &navigation->viewport));
    budget_clear_failure_injection(navigation->budget);
    CHECK(navigation->page.loaded && navigation->page.runtime != NULL);
    CHECK(script_runtime_has_pending_mutations(navigation->page.runtime));
    CHECK(script_runtime_flush_geometry_layout(navigation->page.runtime,
                                               &navigation->viewport));
    /* The owner can publish the already-complete snapshot without admitting
       another layout. Old duplicate builds fail under this refusal. */
    budget_inject_failure_after(navigation->budget, 0);
    CHECK(navigation_relayout(navigation));
    budget_clear_failure_injection(navigation->budget);
    CHECK(navigation->page.loaded && navigation->page.layout.count != 0);
    CHECK(browser_engine_advance_runtime(engine, 16, 16, NULL));
    script_runtime_set_synchronous_layout_callback(navigation->page.runtime,
        computed_style_test_flush, navigation);
    static const char computed[] =
        "(()=>{const cs=(id,n)=>getComputedStyle("
        "document.getElementById(id)).getPropertyValue(n);"
        "const a=getComputedStyle(document.getElementById('a'));"
        "globalThis.pocSummary=[cs('a','transition'),"
        "a.transitionDuration+'/'+a.transitionDelay+'/'+a.transitionProperty"
        "+'/'+a.transitionTimingFunction,cs('long','transition'),"
        "cs('inl','transition'),cs('sw','transition')].join(' | ');})()";
    ScriptResult result = {0};
    CHECK(script_runtime_evaluate_diagnostic(
              navigation->page.runtime, computed, "<transition-computed>",
              &result) && result.success);
    static const char expected_computed[] =
        "opacity 0.04s ease-in 0.01s, transform 0.06s"
        " | 0.04s, 0.06s/0.01s, 0s/opacity, transform/ease-in, ease"
        " | -webkit-transform 0.3s cubic-bezier(0.2, 0.8, 0.2, 1),"
        " opacity 0.3s steps(4)"
        " | color 2s linear 1s | all";
    if (strcmp(result.summary, expected_computed) != 0)
        fprintf(stderr, "transition computed=%s\n", result.summary);
    CHECK(strcmp(result.summary, expected_computed) == 0);

    static const char lifecycle[] =
        "(()=>{const log=[],$=id=>document.getElementById(id);"
        "const done=()=>{globalThis.pocSummary=log.sort().join(',')};"
        "const listen=(id,type)=>$(id).addEventListener(type,event=>{"
        "log.push(id+':'+event.type+':'+event.propertyName+':'"
        "+event.elapsedTime);done()});"
        "listen('a','transitionend');listen('a','transitionrun');"
        "listen('a','transitionstart');$('a').classList.add('hide');"
        "$('b').classList.add('move');listen('b','transitionend');"
        "listen('c','transitionend');document.body.classList.add('open');"
        "listen('d','transitionend');$('d').classList.add('hide');"
        "listen('e','transitionend');listen('e','transitioncancel');"
        "$('e').classList.add('hide');"
        "setTimeout(()=>{$('e').style.display='none'},20);"
        "$('sw').addEventListener('transitionend',event=>{"
        "log.push('sw:'+event.propertyName);done()});"
        "$('sw').style.transitionDuration='80ms';"
        "$('sw').style.transform='translate3d(-100px, 0px, 0px)';"
        "$('parent').addEventListener('transitionend',event=>{"
        "log.push('parent:'+event.propertyName+':'"
        "+(event.target!==event.currentTarget));done()});"
        "$('parent').classList.add('ready');"
        "$('late').classList.add('ready');"
        "$('late').addEventListener('webkitTransitionEnd',event=>{"
        "log.push('late:'+event.propertyName+':'"
        "+(event.target!==event.currentTarget));done()});"
        "$('concealed').addEventListener('transitionend',event=>{"
        "log.push('concealed:'+event.propertyName);done()});"
        "$('concealed').classList.add('ready');"
        "setTimeout(()=>{$('concealed').style.display='block'},20);"
        "setTimeout(()=>{$('concealed').classList.add('shift')},80);"
        "$('flushed').addEventListener('transitionend',event=>{"
        "log.push('flushed:'+event.propertyName);done()});"
        "$('flushed').style.display='block';void $('flushed').offsetWidth;"
        "$('flushed').classList.add('shift');"
        "$('covered').addEventListener('transitionend',event=>{"
        "log.push('covered:end');done()});"
        "$('covered').addEventListener('transitioncancel',event=>{"
        "log.push('covered:cancel');done()});"
        "$('covered').classList.add('ready');"
        "setTimeout(()=>{$('covered').style.display='none'},20);"
        "log.push('TE:'+typeof TransitionEvent);done()})()";
    CHECK(script_runtime_evaluate_diagnostic(
              navigation->page.runtime, lifecycle, "<transition-lifecycle>",
              &result) && result.success);
    /* e is cancelled by the 20 ms timer, which fires on the 32 ms pump:
       22 ms into its opacity transition after the 10 ms delay. */
    static const char expected_events[] =
        "TE:function,a:transitionend:opacity:0.04,"
        "a:transitionrun:opacity:0,a:transitionstart:opacity:0,"
        "b:transitionend:transform:0.06,c:transitionend:opacity:0.05,"
        "concealed:transform,covered:cancel,"
        "e:transitioncancel:opacity:0.022,flushed:transform,late:transform:true,"
        "parent:transform:true,sw:transform";
    for (unsigned tick = 0; tick < 24
                            && strcmp(result.summary, expected_events) != 0;
         tick++) {
        CHECK(script_runtime_advance(navigation->page.runtime, 16, 16,
                                     &result));
    }
    if (strcmp(result.summary, expected_events) != 0)
        fprintf(stderr, "transition events=%s error=%s\n", result.summary,
                result.error);
    CHECK(result.success && strcmp(result.summary, expected_events) == 0);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

/* A transition test page: engine, navigation and a synchronous layout. */
typedef struct {
    BrowserEngine *engine;
    NavigationSession *navigation;
    ScriptRuntime *runtime;
} TransitionPage;

static bool transition_page_open(TransitionPage *page, const char *html,
                                 size_t length)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.javascript.enabled = true;
    /* Transition events are checked against scheduler milliseconds. The
       PSP profile's 16 ms advance target lets a turn start a further task
       only while wall time remains, so on a loaded host an event task slid
       to the next 10 ms advance (vn ended @30 instead of @20). The yield
       target is not what these tests are about. */
    config.javascript.execution_policy.maximum_advance_time_us = 0;
    char error[256] = {0};
    page->engine = browser_engine_create(&config, error, sizeof(error));
    if (page->engine == NULL || !browser_engine_commit_html(page->engine,
            "https://transition.test/", html, length, true)) return false;
    page->navigation = browser_engine_navigation(page->engine);
    page->runtime = page->navigation->page.runtime;
    script_runtime_set_synchronous_layout_callback(page->runtime,
        computed_style_test_flush, page->navigation);
    return true;
}

static bool transition_page_close(TransitionPage *page)
{
    bool shut = browser_engine_shutdown(page->engine);
    browser_engine_destroy(page->engine);
    return shut;
}

/* Evaluates source, then advances 16 ms frames until pocSummary is expected
   or ticks run out. Prints the mismatch. */
static bool transition_expect(TransitionPage *page, const char *label,
                              const char *source, unsigned elapsed_ms,
                              unsigned ticks, const char *expected)
{
    ScriptResult result = {0};
    if (source != NULL
        && (!script_runtime_evaluate_diagnostic(page->runtime, source, label,
                                                &result) || !result.success)) {
        fprintf(stderr, "%s: evaluation failed: %s\n", label, result.error);
        return false;
    }
    if (source == NULL
        && !script_runtime_evaluate_diagnostic(page->runtime,
               "globalThis.pocSummary", label, &result)) return false;
    for (unsigned tick = 0; tick < ticks
                            && strcmp(result.summary, expected) != 0;
         tick++) {
        if (!script_runtime_advance(page->runtime, elapsed_ms, 16, &result))
            return false;
    }
    if (strcmp(result.summary, expected) != 0) {
        fprintf(stderr, "%s:\n  want %s\n  got  %s\n  error %s\n", label,
                expected, result.summary, result.error);
        return false;
    }
    return true;
}

/* CSS animations, Element.animate() and KeyframeEffect validate easings
   through the native validator behind transition-timing-function, so all
   of them accept exactly the same values: an invalid easing drops an
   animation shorthand or longhand and makes the script APIs throw, and a
   valid one serializes the way getComputedStyle reports a transition's. */
static int test_easing_validation_agreement(void)
{
    static const char *const easings[] = {
        "EASE-IN", "step-end", "cubic-bezier(.2,.8,.2,1)", "steps(4, END)",
        "steps(2, jump-none)", "linear(0, .25 50%, 1)", "steps(foo)",
        "cubic-bezier(a,b,c,d)", "cubic-bezier(1.5, 0, 0, 1)", "steps(0)",
        "steps(1, jump-none)", "linear(1)", "bounce", "",
    };
    enum { EASINGS = sizeof(easings) / sizeof(easings[0]) };
    char html[8192];
    size_t used = (size_t) snprintf(html, sizeof(html), "%s",
        "<!doctype html><style>@keyframes p{from{opacity:0}to{opacity:1}}"
        "#bad{animation:p 1s steps(foo)}"
        "#fn{animation:p 1s cubic-bezier(.2,.8,.2,1)}"
        "#keep{animation:p 1s linear;"
        "animation-timing-function:cubic-bezier(2,0,0,1)}"
        "#long{animation:p 1s;"
        "animation-timing-function:STEPS(2, jump-none),ease}"
        "#list{animation:p 1s linear;"
        "animation-timing-function:ease-in,steps(foo)}"
        "#plain{animation:p 1s}");
    for (size_t i = 0; i < EASINGS; i++)
        used += (size_t) snprintf(html + used, sizeof(html) - used,
            "#t%zu{transition-timing-function:ease-out;"
            "transition-timing-function:%s}", i, easings[i]);
    used += (size_t) snprintf(html + used, sizeof(html) - used, "%s",
        "</style><body><div id=bad>a</div><div id=fn>b</div>"
        "<div id=keep>c</div><div id=long>d</div><div id=list>e</div>"
        "<div id=plain>f</div>");
    for (size_t i = 0; i < EASINGS; i++)
        used += (size_t) snprintf(html + used, sizeof(html) - used,
                                  "<i id=t%zu>x</i>", i);
    CHECK(used < sizeof(html) - 16u);
    TransitionPage page;
    CHECK(transition_page_open(&page, html, used));
    CHECK(transition_expect(&page, "<css-animation-easing>",
        "globalThis.pocSummary=['bad','fn','keep','long','list','plain']"
        ".map(id=>{const s=getComputedStyle(document.getElementById(id));"
        "return s.animationName==='p'?s.animationTimingFunction:'none'})"
        ".join('|')", 16, 1,
        "none|cubic-bezier(0.2, 0.8, 0.2, 1)|linear"
        "|steps(2, jump-none), ease|linear|ease"));
    /* Each easing: what a transition computes, what Element.animate()
       and KeyframeEffect make of it. A dropped transition declaration
       leaves ease-out, and then both script APIs must throw. */
    char probe[2048];
    used = (size_t) snprintf(probe, sizeof(probe),
        "(()=>{const easings=[");
    for (size_t i = 0; i < EASINGS; i++)
        used += (size_t) snprintf(probe + used, sizeof(probe) - used,
                                  "%s'%s'", i ? "," : "", easings[i]);
    used += (size_t) snprintf(probe + used, sizeof(probe) - used, "%s",
        "],out=[],box=document.getElementById('plain');"
        "const t=f=>{try{return f()}catch(e){return e instanceof TypeError?"
        "'TypeError':'other'}};"
        "easings.forEach((easing,i)=>{const computed=getComputedStyle("
        "document.getElementById('t'+i)).transitionTimingFunction;"
        "const effect=t(()=>new KeyframeEffect(null,[],{easing})"
        ".getTiming().easing);"
        "const animate=t(()=>{const a=box.animate([{opacity:0},"
        "{opacity:1}],{duration:10,easing});const v=a.effect"
        ".getTiming().easing;a.cancel();return v});"
        "const want=computed==='ease-out'?'TypeError':computed;"
        "if(effect!==want||animate!==want)out.push(easing+':'+computed+'/'"
        "+effect+'/'+animate)});"
        "globalThis.pocSummary=out.length?out.join(';'):'agree'})()");
    CHECK(used < sizeof(probe));
    CHECK(transition_expect(&page, "<easing-agreement>", probe, 16, 1,
                            "agree"));
    CHECK(transition_page_close(&page));
    return 0;
}

/* Element.animate() eases linearly unless told otherwise, as Web
   Animations defines an effect's default easing; getTiming() reports what
   the effect runs with. A keyframe's own easing shapes its interval, and
   offset and easing are keyframe members, never animated properties. A
   CSS animation still eases with ease (test_easing_validation_agreement's
   #plain). Each effect is read once its time passes a fifth of its
   duration: a linear one shows about that much progress, an eased one
   well under it. */
static int test_animate_default_easing(void)
{
    static const char html[] = "<!doctype html><body></body>";
    TransitionPage page;
    CHECK(transition_page_open(&page, html, sizeof(html) - 1u));
    bool ok = transition_expect(&page, "<animate-default-easing>",
        "(()=>{const D=4000,runs=[['plain',[{opacity:0},{opacity:1}],{}],"
        "['effect',[{opacity:0},{opacity:1}],{easing:'ease-in'}],"
        "['keyframe',[{opacity:0,easing:'ease-in'},{opacity:1}],{}],"
        "['offset',[{opacity:0,offset:0},{opacity:1,offset:1}],{}]];"
        "const live=runs.map(([name,frames,options])=>{const el=document."
        "createElement('div');document.body.appendChild(el);return[name,el,"
        "el.animate(frames,{duration:D,...options})]});const seen={};"
        "globalThis.pocSummary='';const probe=()=>{for(const[name,el,a]of "
        "live){if(name in seen||a.currentTime<D/5)continue;const t=a."
        "currentTime/D,o=parseFloat(getComputedStyle(el).opacity);seen[name]=name+':'+"
        "(o>0.8*t?'linear':'eased')+':'+a.effect.getTiming().easing+':'+"
        "(el.style.getPropertyValue('offset')+el.style.getPropertyValue("
        "'easing')||'-')}if(Object.keys(seen).length===live.length){"
        "globalThis.pocSummary=runs.map(([name])=>seen[name]).join(' ');"
        "clearInterval(timer)}};const timer=setInterval(probe,16)})()",
        16, 120,
        "plain:linear:linear:- effect:eased:ease-in:- "
        "keyframe:eased:linear:- offset:linear:linear:-");
    CHECK(transition_page_close(&page) && ok);
    return 0;
}

/* The computed value of each animation property after its animation ended:
   what the cascade picked, applied and kept. */
static int test_animation_cascade(void)
{
    static const char html[] =
        "<!doctype html><style>div{height:1px}@keyframes o{from{opacity"
        ":.1}to{opacity:.5}}@keyframes w{from{width:10px}to{width:40px;"
        "color:rgb(1,2,3);max-height:90px}}@keyframes h{from{opacity:.2"
        "}}#split{animation-name:o}.f{animation-duration:.1s;animation-"
        "fill-mode:forwards}.off{animation:o .1s forwards}#none{animati"
        "on:none}#two{animation:o .1s forwards,w .1s forwards}#back{ani"
        "mation:o .1s reverse forwards}#open{opacity:.7;animation:h .1s"
        " forwards}#late{animation:o 9s 5s both}#imp{opacity:.9!importa"
        "nt;animation:o .1s forwards}#ps::before{content:'x';animation:"
        "w .1s forwards}#plain{animation:o .1s}@media (min-width:1px){#"
        "med{animation:o .1s forwards}}@layer a,b;@layer b{#lay{animati"
        "on:w .1s forwards}}@layer a{#lay{animation:o .1s forwards}}</s"
        "tyle><body><div id=split class=f></div><div id=none class=off>"
        "</div><div id=two></div><div id=back></div><div id=open></div>"
        "<div id=late></div><div id=imp></div><div id=ps></div><div id="
        "plain></div><div id=med></div><div id=lay></div><div id=inl st"
        "yle=\"animation:o .1s forwards\"></div><div id=blk style=\"animat"
        "ion:o .1s forwards;opacity:.3\"></div>";
    TransitionPage page;
    CHECK(transition_page_open(&page, html, sizeof(html) - 1u));
    bool ok = transition_expect(&page, "<animation-cascade>",
        "(()=>{const g=(i,p)=>getComputedStyle(document.getElementById(i),p);"
        "setInterval(()=>{const two=g('two');globalThis.pocSummary=["
        "'split','none','two','back','open','late','imp','plain','med','lay',"
        "'inl','blk'].map(i=>g(i).opacity).concat(two.width,two.color,"
        "two.maxHeight,two.animationName,two.animationDuration,"
        "g('back').animation,g('split').animation,g('ps','::before').width,"
        "g('lay').width,document.getElementById('two').getAttribute('style'))"
        ".join('|')},16)})()", 16, 40,
        "0.5|1|0.5|0.1|0.7|0.1|0.9|1|0.5|1|0.5|0.5|40px|rgb(1, 2, 3)|90px"
        "|o, w|0.1s, 0.1s|0.1s reverse forwards o|0.1s forwards o|40px|40px|");
    CHECK(transition_page_close(&page) && ok);
    return 0;
}

/* transition_expect, laying the page out after each turn that asks for it. */
static bool animation_expect(TransitionPage *page, const char *label,
                             const char *source, unsigned ticks,
                             const char *expected)
{
    ScriptResult result = {0};
    bool ok = script_runtime_evaluate_diagnostic(page->runtime, source, label,
                                                 &result) && result.success;
    for (unsigned tick = 0; ok && tick < ticks
                            && strcmp(result.summary, expected) != 0; tick++) {
        ok = (!script_runtime_consume_relayout(page->runtime)
              || navigation_relayout(page->navigation))
            && script_runtime_advance(page->runtime, 16, 16, &result);
    }
    if (ok && strcmp(result.summary, expected) == 0) return true;
    fprintf(stderr, "%s:\n  want %s\n  got  %s\n  error %s\n", label,
            expected, result.summary, result.error);
    return false;
}

/* Animations run when an element gets a box, a class, a rule added by
   script or a closed shadow tree's sheet, and tell the page so in order. */
static int test_animation_events(void)
{
    static const char html[] =
        "<!doctype html><style>@keyframes o{from{opacity:.1}to{opacity:"
        ".5}}.hid{display:none}.run{animation:o .1s both}.loop{animatio"
        "n:o .1s 2}</style><body><div id=a class=\"run hid\">a</div><div "
        "id=b>b</div><div id=c class=run>c</div><div id=d>d</div><div i"
        "d=e>e</div>";
    TransitionPage page;
    CHECK(transition_page_open(&page, html, sizeof(html) - 1u));
    bool ok = animation_expect(&page, "<animation-events>",
        "(()=>{globalThis.pocSummary='';const R={};const L=[],g=i=>docu"
        "ment.getElementById(i);for(const t of ['start','iteration','en"
        "d','cancel'])addEventListener('animation'+t,e=>L.push((e.targe"
        "t.id||'?')+':'+t+':'+e.animationName+(t=='cancel'?'':':'+Math."
        "round(e.elapsedTime*1000))));const Z=t=>new Promise(r=>setTime"
        "out(r,t));(async()=>{await Z(300);R.first=L.splice(0).join();g"
        "('a').className='run';await Z(300);R.shown=L.splice(0).join()+"
        "getComputedStyle(g('a')).opacity;g('b').className='loop';await"
        " Z(400);R.loop=L.splice(0).join();g('c').className='';await Z("
        "100);g('c').className='run';await Z(30);g('c').className='';aw"
        "ait Z(300);R.cancel=L.splice(0).join();const s=document.create"
        "Element('style');document.head.append(s);s.sheet.insertRule('@"
        "keyframes n{to{opacity:.25}}',0);s.sheet.insertRule('#d{animat"
        "ion:n .1s forwards}',1);await Z(300);R.rule=L.splice(0).join()"
        "+getComputedStyle(g('d')).opacity;const r=g('e').attachShadow("
        "{mode:'closed'});r.innerHTML='<style>@keyframes k{to{opacity:."
        "4}}b{animation:k .1s forwards}</style><b id=in>q</b>';let S=''"
        ";r.addEventListener('animationend',e=>S=e.animationName);await"
        " Z(300);R.shadow=S+getComputedStyle(r.lastChild).opacity+L.spl"
        "ice(0).join();globalThis.pocSummary=Object.values(R).join(' ')"
        "})()})()", 400,
        "c:start:o:0,c:end:o:100 a:start:o:0,a:end:o:1000.5 "
        "b:start:o:0,b:iteration:o:100,b:end:o:200 c:start:o:0,c:cancel:o "
        "d:start:n:0,d:end:n:1000.25 k0.4");
    CHECK(transition_page_close(&page) && ok);
    return 0;
}

/* Every @keyframes rule and every animated element counts, however many. */
static int test_animation_counts(void)
{
    enum { NAMES = 40, ELEMENTS = 300 };
    static char html[24576];
    size_t used = (size_t) snprintf(html, sizeof(html), "<!doctype html><style>");
    for (unsigned i = 0; i < NAMES; i++)
        used += (size_t) snprintf(html + used, sizeof(html) - used,
            "@keyframes k%u{from{opacity:0}to{opacity:.%u}}"
            ".c%u{animation:k%u .1s forwards}", i, i + 10u, i, i);
    used += (size_t) snprintf(html + used, sizeof(html) - used, "</style><body>");
    for (unsigned i = 0; i < ELEMENTS; i++)
        used += (size_t) snprintf(html + used, sizeof(html) - used,
                                  "<i class=c%u>x</i>", i % NAMES);
    CHECK(used < sizeof(html) - 1u);
    TransitionPage page;
    CHECK(transition_page_open(&page, html, used));
    bool ok = transition_expect(&page, "<animation-counts>",
        "(()=>{let n=0;addEventListener('animationend',()=>n++);"
        "setInterval(()=>{globalThis.pocSummary=n+' '+[...document."
        "querySelectorAll('i')].filter((e,i)=>getComputedStyle(e).opacity"
        "!=='0.'+String(i%40+10).replace(/0$/,'')).length},50)})()", 16, 60,
        "300 0");
    CHECK(transition_page_close(&page) && ok);
    return 0;
}

/* A linear() easing of 60 stops (about 600 bytes serialized) is a valid
   transition-timing-function: the transition keeps it, reports it and
   ends with transitionend, and a CSS animation and Element.animate() take
   it too. It used to overflow the 48-byte computed easing (and the
   256-byte retained transition value), which dropped the declaration. One
   whose serialization passes STYLE_TIMING_FUNCTION_CAPACITY is still
   rejected, alike everywhere. */
static int test_long_linear_easing(void)
{
    char easing[1024], over[2048];
    size_t used = (size_t) snprintf(easing, sizeof(easing), "linear(0");
    for (unsigned i = 1; i < 59u; i++)
        used += (size_t) snprintf(easing + used, sizeof(easing) - used,
                                  ", %g %g%%", i * 0.0169, i * 1.69);
    used += (size_t) snprintf(easing + used, sizeof(easing) - used, ", 1)");
    CHECK(used < sizeof(easing) - 1u && used > 512u);
    used = (size_t) snprintf(over, sizeof(over), "linear(0");
    for (unsigned i = 1; i < 99u; i++)
        used += (size_t) snprintf(over + used, sizeof(over) - used,
                                  ", %g %g%%", i * 0.0101, i * 1.01);
    used += (size_t) snprintf(over + used, sizeof(over) - used, ", 1)");
    CHECK(used < sizeof(over) - 1u && used >= STYLE_TIMING_FUNCTION_CAPACITY);
    char html[8192];
    used = (size_t) snprintf(html, sizeof(html),
        "<!doctype html><style>@keyframes p{from{opacity:0}to{opacity:1}}"
        "#t{opacity:1;transition:opacity 40ms %s}#t.go{opacity:0}"
        "#o{transition:opacity 40ms ease-out;transition:opacity 40ms %s}"
        "#a{animation:p 1s %s}</style><body><div id=t>t</div>"
        "<div id=o>o</div><div id=a>a</div>", easing, over, easing);
    CHECK(used < sizeof(html));
    TransitionPage page;
    CHECK(transition_page_open(&page, html, used));
    char probe[8192];
    used = (size_t) snprintf(probe, sizeof(probe),
        "(()=>{const long='%s',over='%s',"
        "t=document.getElementById('t'),out=[];"
        "const timing=id=>getComputedStyle(document.getElementById(id))"
        ".transitionTimingFunction;"
        "out.push(timing('t')===long?'kept':'t='+timing('t').slice(0,40),"
        "timing('o'));"
        "const animate=easing=>{try{const a=t.animate([{opacity:1},"
        "{opacity:1}],{duration:10,easing});const v=a.effect.getTiming()"
        ".easing;a.cancel();return v===long?'long':v.slice(0,40)}catch(e){"
        "return e instanceof TypeError?'TypeError':'other'}};"
        "out.push(animate(long),animate(over));globalThis.pocSummary='';"
        "t.addEventListener('transitionend',()=>{const s=getComputedStyle("
        "document.getElementById('a')).animationTimingFunction;"
        "globalThis.pocSummary=out.concat('ended',s===long?'css-long':s)"
        ".join(' ')});"
        "t.classList.add('go')})()", easing, over);
    CHECK(used < sizeof(probe));
    bool ok = transition_expect(&page, "<long-linear-easing>", probe, 16, 40,
        "kept ease-out long TypeError ended css-long");
    CHECK(transition_page_close(&page) && ok);
    return 0;
}

/* Many simultaneous stylesheet transitions: starting them does not rescan
   the running set, at most 256 run at once, the oldest past that ends early
   rather than never, and every one ends and leaves the set. */
static int test_transition_clock_bounded(void)
{
    /* 60 watched elements (under the watcher's 64) times six sampled
       properties: 360 clocked transitions. The 104 evicted ones end early,
       so all 360 transitionend events arrive. */
    char html[8192];
    size_t used = (size_t) snprintf(html, sizeof(html), "%s",
        "<!doctype html><style>.x{position:relative;opacity:1;"
        "color:rgb(0,0,0);background-color:rgb(0,0,0);top:0;left:0;"
        "margin-top:0;transition:all 2s}.x.go{opacity:0;color:rgb(1,1,1);"
        "background-color:rgb(2,2,2);top:1px;left:1px;margin-top:1px}"
        "</style><body>");
    for (unsigned i = 0; i < 60u && used < sizeof(html) - 64u; i++)
        used += (size_t) snprintf(html + used, sizeof(html) - used,
                                  "<div class=x>%u</div>", i);
    used += (size_t) snprintf(html + used, sizeof(html) - used,
                              "</body>");
    TransitionPage page;
    CHECK(transition_page_open(&page, html, used));
    CHECK(transition_expect(&page, "<transition-bound-start>",
        "(()=>{const s=__tilefinchTransitionStats,all=[...document."
        "querySelectorAll('.x')];globalThis.__ends=0;"
        "for(const el of all)el.addEventListener('transitionend',()=>"
        "{__ends++});s.transitionRecordVisits=0;"
        "for(const el of all)el.classList.add('go');"
        "globalThis.pocSummary='started'})()", 16, 1, "started"));
    CHECK(transition_expect(&page, "<transition-bound-running>",
        "(()=>{const s=__tilefinchTransitionStats;globalThis.pocSummary="
        "(s.transitionsRunning===256&&s.transitionEvictions===104&&"
        "s.transitionRecordVisits<360)?'bounded':"
        "[s.transitionsRunning,s.transitionEvictions,"
        "s.transitionRecordVisits,__ends].join(',')})()", 16, 1,
        "bounded"));
    CHECK(transition_expect(&page, "<transition-bound-end>",
        "globalThis.__endCheck=()=>{const s=__tilefinchTransitionStats;"
        "globalThis.pocSummary=__ends===360&&s.transitionsRunning===0?"
        "'all-ended':String(__ends)+'/'+s.transitionsRunning};"
        "setInterval(__endCheck,50);__endCheck()", 100, 40, "all-ended"));
    CHECK(transition_page_close(&page));
    return 0;
}

/* Evaluates source and then check each 16 ms frame until check's summary is
   expected or ticks run out. Prints the mismatch. */
static bool transition_poll(TransitionPage *page, const char *source,
                            const char *check, unsigned ticks,
                            const char *expected)
{
    ScriptResult result = {0};
    if (source != NULL
        && (!script_runtime_evaluate_diagnostic(page->runtime, source,
                                                "<poll-source>", &result)
            || !result.success)) return false;
    for (unsigned tick = 0; tick <= ticks; tick++) {
        if (!script_runtime_evaluate_diagnostic(page->runtime, check,
                                                "<poll-check>", &result))
            return false;
        if (strcmp(result.summary, expected) == 0) return true;
        if (tick < ticks
            && !script_runtime_advance(page->runtime, 16, 16, &result))
            return false;
    }
    fprintf(stderr, "poll:\n  want %s\n  got  %s\n", expected,
            result.summary);
    return false;
}

/* An inline (frame-driven) transition that the running-transition bound
   completes early gets each event once and its effect stops at the end
   value. */
static int test_transition_eviction_inline_once(void)
{
    char html[8192];
    size_t used = (size_t) snprintf(html, sizeof(html), "%s",
        "<!doctype html><style>.x{position:relative;opacity:1;"
        "color:rgb(0,0,0);background-color:rgb(0,0,0);top:0;left:0;"
        "margin-top:0;transition:all 2s}.x.go{opacity:0;color:rgb(1,1,1);"
        "background-color:rgb(2,2,2);top:1px;left:1px;margin-top:1px}"
        "</style><body><div id=inl style='opacity:1;"
        "transition:opacity 2s linear'>i</div>");
    for (unsigned i = 0; i < 60u && used < sizeof(html) - 64u; i++)
        used += (size_t) snprintf(html + used, sizeof(html) - used,
                                  "<div class=x>%u</div>", i);
    used += (size_t) snprintf(html + used, sizeof(html) - used,
                              "</body>");
    TransitionPage page;
    CHECK(transition_page_open(&page, html, used));
    static const char show[] =
        "globalThis.pocSummary=__log.join(',')+'|'+"
        "__tilefinchTransitionStats.transitionEvictions";
    CHECK(transition_poll(&page,
        "(()=>{const el=document.getElementById('inl');globalThis.__log=[];"
        "for(const t of ['transitionrun','transitionstart','transitionend',"
        "'transitioncancel'])el.addEventListener(t,e=>__log.push(e.type."
        "slice(10)));for(const x of document.querySelectorAll('.x'))x."
        "addEventListener('transitionend',()=>{});el.style.opacity='0'})()",
        show, 12, "run,start|0"));
    /* 360 more: the inline one is the oldest and completes early. */
    CHECK(transition_poll(&page,
        "for(const x of document.querySelectorAll('.x'))x.classList.add('go')",
        show, 6, "run,start,end|105"));
    /* Later frames leave its end value in place. */
    CHECK(transition_poll(&page, NULL,
        "globalThis.__seen=(globalThis.__seen||0)+1;globalThis.pocSummary="
        "__seen>6?__log.join(',')+'|'+Number(document.getElementById('inl')"
        ".style.opacity):'wait'", 8, "run,start,end|0"));
    CHECK(transition_page_close(&page));
    return 0;
}

/* A style attribute or custom property is an inline declaration, never a
   stylesheet: changing one must not rebuild the page stylesheet (a full
   relayout re-parses every rule, images and fonts). A URL in the new value
   is discovered additively. */
static int test_inline_style_mutations_skip_stylesheet_rebuild(void)
{
    static const char html[] =
        "<!doctype html><style>.a{color:rgb(1,1,1)}"
        ".bg{background-image:var(--img)}</style>"
        "<body><div id=t class=a>t</div><div id=u class=bg>u</div></body>";
    TransitionPage page;
    CHECK(transition_page_open(&page, html, sizeof(html) - 1u));
    NavigationSession *navigation = page.navigation;
    size_t full_before = navigation->performance.full_relayouts,
        rebuilds_before = navigation->performance.mutation_resource_rebuilds;
    static const char *const steps[] = {
        "document.getElementById('t').setAttribute('style','color:red')",
        "document.getElementById('t').setAttribute('style',"
        "'background-image:url(/x.png)')",
        "document.getElementById('t').removeAttribute('style')",
        "document.getElementById('u').style.setProperty('--img','none')",
        "document.documentElement.style.setProperty('--k','1px')",
    };
    ScriptResult result = {0};
    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
        CHECK(script_runtime_evaluate_diagnostic(page.runtime, steps[i],
                                                 "<inline-style-step>",
                                                 &result)
              && result.success);
        if (script_runtime_consume_relayout(page.runtime))
            CHECK(navigation_relayout(navigation));
        if (navigation->performance.full_relayouts != full_before
            || navigation->performance.mutation_resource_rebuilds
                   != rebuilds_before)
            fprintf(stderr, "inline style step %zu rebuilt the sheet\n", i);
        CHECK(navigation->performance.full_relayouts == full_before
              && navigation->performance.mutation_resource_rebuilds
                     == rebuilds_before);
    }
    /* A <style> element change still rebuilds (or appends to) the sheet. */
    CHECK(script_runtime_evaluate_diagnostic(page.runtime,
              "document.querySelector('style').textContent+="
              "'.a{color:rgb(2,2,2)}'", "<style-text>", &result)
          && result.success);
    if (script_runtime_consume_relayout(page.runtime))
        CHECK(navigation_relayout(navigation));
    CHECK(navigation->performance.full_relayouts
              + navigation->performance.mutation_style_appends
          > full_before);
    CHECK(transition_page_close(&page));
    return 0;
}

/* __tilefinchTransitionSnapshot fills five fresh arrays (properties,
   durations, delays, values, and the result holding them with the rendered
   flag). It defines their elements: an author accessor on Array.prototype
   that throws (which used to fail an insertion part way, deterministically)
   never runs, and the result is complete. Its refusal paths are now reached
   only by a refused allocation. */
static int test_transition_snapshot_refusal_releases_arrays(void)
{
    static const char html[] =
        "<!doctype html><style>#a{transition:opacity 40ms,transform 60ms 5ms,"
        "color 1s}</style><body><div id=a>a</div></body>";
    TransitionPage page;
    CHECK(transition_page_open(&page, html, sizeof(html) - 1u));
    ScriptResult result = {0};
    CHECK(script_runtime_evaluate_diagnostic(page.runtime,
        "(()=>{const define=Object.defineProperty,remove=Reflect."
        "deleteProperty,snapshot=__tilefinchTransitionSnapshot,"
        "handle=document.getElementById('a').__handle,"
        "names=['opacity','transform','color','display'];let calls=0,r;"
        "for(let i=0;i<8;i++)define(Array.prototype,i,{configurable:true,"
        "set(){calls++;throw 1}});"
        "try{r=snapshot(handle,names)}finally{"
        "for(let i=0;i<8;i++)remove(Array.prototype,i)}"
        "const own=(o,k)=>Object.prototype.hasOwnProperty.call(o,k);"
        "const lists=Array.isArray(r)&&[0,1,2,3].every(i=>own(r,i)"
        "&&Array.isArray(r[i]));"
        "globalThis.pocSummary=calls+' '+(lists?r[0].length+','+r[1].length"
        "+','+r[2].length+','+r[3].length+','+own(r,4):'bad')})()",
        "<snapshot-setters>", &result) && result.success);
    if (strcmp(result.summary, "0 3,3,3,4,true") != 0)
        fprintf(stderr, "transition snapshot under setters: %s\n",
                result.summary);
    CHECK(strcmp(result.summary, "0 3,3,3,4,true") == 0);
    CHECK(transition_page_close(&page));
    return 0;
}

/* A page that has filled the author timer table still gets every
   transition event, and neither transition stays registered: #v changes a
   value that cannot be interpolated (the event clock), #o one that can (the
   effect frame). Then the page frees its timers and transitions again. */
static int transition_timer_exhaustion(unsigned free_slots)
{
    static const char html[] =
        "<!doctype html><body>"
        "<div id=v style='transition:visibility 40ms linear'>v</div>"
        "<div id=o style='transition:opacity 40ms linear'>o</div></body>";
    TransitionPage page;
    CHECK(transition_page_open(&page, html, sizeof(html) - 1u));
    bool ok = true;
    char source[2048];
    snprintf(source, sizeof(source),
        "(()=>{const $=id=>document.getElementById(id),log=[];"
        "globalThis.__phase=1;"
        "const done=()=>{const inline=['v','o'].map((id,at)=>"
        "__tilefinchInlineTransition($(id).__handle,"
        "at?'opacity':'visibility'));"
        "globalThis.pocSummary=log.slice().sort().join(',')+'|'+inline};"
        "for(const id of ['v','o'])for(const type of ['transitionrun',"
        "'transitionstart','transitionend'])$(id).addEventListener(type,"
        "event=>{log.push(__phase+id+':'+event.type.slice(10));done()});"
        "const fill=[];let id;while((id=setTimeout(()=>{},1e7)))"
        "fill.push(id);globalThis.__fill=fill;"
        "for(let i=0;i<%u;i++)clearTimeout(fill.pop());"
        "globalThis.__filled=fill.length;"
        "$('v').style.visibility='hidden';$('o').style.opacity='0';"
        "done()})()", free_slots);
    char label[64];
    snprintf(label, sizeof(label), "<timer-exhaustion free=%u>", free_slots);
    ok &= transition_expect(&page, label, source, 16, 24,
        "1o:end,1o:run,1o:start,1v:end,1v:run,1v:start|false,false");
    snprintf(label, sizeof(label), "<timer-exhaustion-recovery free=%u>",
             free_slots);
    ok &= transition_expect(&page, label,
        "(()=>{for(const id of __fill)clearTimeout(id);__phase=2;"
        "const $=id=>document.getElementById(id);"
        "$('v').style.visibility='visible';$('o').style.opacity='1'})()",
        16, 24,
        "1o:end,1o:run,1o:start,1v:end,1v:run,1v:start,"
        "2o:end,2o:run,2o:start,2v:end,2v:run,2v:start|false,false");
    CHECK(transition_page_close(&page) && ok);
    return 0;
}

/* animationend comes on the same clock as the timers that deliver it:
   scheduler milliseconds, whether or not the wall clock moved. The page has
   filled the author timer table in the second run, which must not strand
   the event: nothing would ever arm it again. */
static int animation_lifecycle_run(bool fill_timers)
{
    static const char html[] =
        "<!doctype html><style>@keyframes pop{from{opacity:0}to{opacity:1}}"
        ".on{animation:pop 60ms linear 1}"
        ".two{animation:pop 40ms linear 50ms 2}"
        "</style><body><div id=a>a</div><div id=b>b</div></body>";
    TransitionPage page;
    CHECK(transition_page_open(&page, html, sizeof(html) - 1u));
    char source[1024];
    snprintf(source, sizeof(source),
        "(()=>{const $=id=>document.getElementById(id),log={a:[],b:[]};"
        "const at=()=>__tilefinchSchedulerTime();let begun;"
        "for(const id of ['a','b'])for(const type of ['animationstart',"
        "'animationiteration','animationend'])$(id).addEventListener(type,e=>{"
        "log[id].push(e.type.slice(9)+'@'+Math.round((at()-begun)/10)*10);"
        "globalThis.pocSummary=log.a.join()+'|'+log.b.join()});"
        "%s"
        "globalThis.pocSummary='pending';begun=at();"
        "$('a').className='on';$('b').className='two';})()",
        fill_timers
            ? "const fill=[];let id;while((id=setTimeout(()=>{},1e7)))"
              "fill.push(id);globalThis.__fill=fill;"
            : "");
    ScriptResult result = {0};
    bool ok = script_runtime_evaluate_diagnostic(
        page.runtime, source, "<animation-lifecycle>", &result) && result.success;
    if (!ok) fprintf(stderr, "animation lifecycle: %s\n", result.error);
    /* Layout finds the animations: start times include its frame. */
    ok = ok && navigation_relayout(page.navigation);
    for (unsigned tick = 0; ok && tick < 40; tick++)
        ok = script_runtime_advance(page.runtime, 10, 16, &result);
    ok = ok && script_runtime_evaluate_diagnostic(
        page.runtime, "globalThis.pocSummary", "<animation-log>", &result);
    /* Each event lands within two pumps of its authored time. */
    const char *log = result.summary;
    bool shaped = ok && strstr(log, "start@") != NULL;
    int a_start = -1, a_end = -1, b_start = -1, b_iter = -1, b_end = -1;
    if (shaped) {
        shaped = sscanf(log, "start@%d,end@%d|start@%d,iteration@%d,end@%d",
                        &a_start, &a_end, &b_start, &b_iter, &b_end) == 5;
    }
    bool timed = shaped && a_start <= 20 && a_end >= 60 && a_end <= 80
        && b_start >= 50 && b_start <= 70 && b_iter >= 90 && b_iter <= 110
        && b_end >= 130 && b_end <= 150;
    if (!timed)
        fprintf(stderr, "animation lifecycle (fill=%d): got %s\n",
                fill_timers ? 1 : 0, log);
    CHECK(transition_page_close(&page) && timed);
    return 0;
}

static int test_animation_lifecycle_clock(void)
{
    int failed = animation_lifecycle_run(false);
    failed |= animation_lifecycle_run(true);
    return failed;
}

/* Transition events bubble to the document and the window. A listener up
   there is as good as one on the element: class-driven stylesheet
   transitions report run, start, end and cancel to it, past the watch bound
   and in a page that has filled the timer table. */
static int transition_document_listener_run(const char *target)
{
    char html[8192];
    int used = snprintf(html, sizeof(html),
        "<!doctype html><style>.tr{transition:opacity 40ms linear;opacity:0}"
        ".tr.on{opacity:1}.host.on .kid{transition:opacity 40ms linear;opacity:.5}"
        "</style><body><div id=a class=tr>a</div><div id=b class=tr>b</div>"
        "<div id=host class=host><i id=kid class=kid>k</i></div>"
        "<div id=gone class=tr>g</div>");
    for (unsigned i = 0; i < 200 && used > 0
         && (size_t) used < sizeof(html) - 64u; i++)
        used += snprintf(html + used, sizeof(html) - (size_t) used,
                         "<p id=t%u class=tr>t</p>", i);
    TransitionPage page;
    CHECK(transition_page_open(&page, html, (size_t) used));
    char source[1400];
    snprintf(source, sizeof(source),
        "(()=>{const $=id=>document.getElementById(id),log=[];"
        "const hear=e=>{log.push(e.target.id+':'+e.type.slice(10));"
        "globalThis.pocSummary=log.slice().sort().join()};"
        "for(const type of ['transitionrun','transitionstart','transitionend',"
        "'transitioncancel'])%s.addEventListener(type,hear);"
        "globalThis.__log=log;"
        "const fill=[];let id;while((id=setTimeout(()=>{},1e7)))fill.push(id);"
        "globalThis.pocSummary='pending';"
        "$('a').classList.add('on');$('host').classList.add('on');"
        /* The far end of the page, beyond the discovery walk and the watch bound. */
        "$('t199').classList.add('on');"
        "$('gone').classList.add('on');})()", target);
    char label[64];
    snprintf(label, sizeof(label), "<document-listener %s>", target);
    bool ok = transition_expect(&page, label, source, 16, 24,
        "a:end,a:run,a:start,gone:end,gone:run,gone:start,"
        "kid:end,kid:run,kid:start,t199:end,t199:run,t199:start");
    snprintf(label, sizeof(label), "<document-listener-cancel %s>", target);
    ok &= transition_expect(&page, label,
        "(()=>{__log.length=0;globalThis.pocSummary='pending';"
        "const b=document.getElementById('b');let once=false;"
        "b.addEventListener('transitionstart',()=>{if(once)return;once=true;"
        "b.classList.remove('on')});b.classList.add('on')})()",
        16, 24, "b:cancel,b:end,b:run,b:run,b:start,b:start");
    CHECK(transition_page_close(&page) && ok);
    return 0;
}

static int test_transition_document_listener(void)
{
    int failed = transition_document_listener_run("document");
    failed |= transition_document_listener_run("window");
    return failed;
}

/* What a page waits on when it writes, reads and writes again in one task,
   and the first change after a listener added before the page had styles. */
static int test_transition_first_change(void)
{
    static const char html[] =
        "<!doctype html><style>div{transition:opacity 40ms}.o{opacity:0}"
        "</style><div id=first>1</div><div id=fade>2</div><div id=back>3</div>"
        "<script>globalThis.log=[];for(const id of ['first','fade','back'])"
        "for(const type of ['transitionrun','transitionend','transitioncancel'])"
        "document.getElementById(id).addEventListener(type,e=>{"
        "log.push(e.target.id+':'+type.slice(10));"
        "pocSummary=log.slice().sort().join()})</script>";
    TransitionPage page;
    CHECK(transition_page_open(&page, html, sizeof(html) - 1u));
    CHECK(transition_expect(&page, "<transition-unsampled>",
        "document.getElementById('first').className='o'", 16, 24,
        "first:end,first:run"));
    /* Set without a transition, read, then faded in: the usual fade. */
    CHECK(transition_expect(&page, "<transition-reflow>",
        "(()=>{log.length=0;const s=document.getElementById('fade').style;"
        "s.transition='none';s.opacity='0';"
        "getComputedStyle(document.getElementById('fade')).opacity;"
        "s.transition='';s.opacity='1'})()", 16, 24, "fade:end,fade:run"));
    /* Undone before its first frame: nothing ran, so nothing is told. */
    CHECK(transition_expect(&page, "<transition-undone>",
        "(()=>{log.length=0;const back=document.getElementById('back');"
        "back.className='o';getComputedStyle(back).opacity;back.className='';"
        "let n=0;const wait=()=>++n<12?requestAnimationFrame(wait):"
        "(pocSummary='log '+log);wait()})()", 16, 40, "log "));
    CHECK(transition_page_close(&page));
    return 0;
}

static int test_transition_timer_exhaustion(void)
{
    int failed = transition_timer_exhaustion(0);
    failed |= transition_timer_exhaustion(1);
    return failed;
}

/* Transition event handlers run inside the effect frame. A transitionstart
   handler that retargets the property replaces the running effect; the frame
   must then leave the replacement alone rather than finish the old effect
   over it. #late: the first active frame arrives after the whole duration,
   so start and completion fall in one frame. #chain: each start retargets
   again, which must cost one frame per replacement, not a loop in one. */
static int test_transition_handler_replacement(void)
{
    static const char html[] =
        "<!doctype html><body>"
        "<div id=late style='transition:opacity 40ms linear 20ms'>l</div>"
        "<div id=chain style='transition:opacity 40ms linear'>c</div>"
        "</body>";
    TransitionPage page;
    CHECK(transition_page_open(&page, html, sizeof(html) - 1u));
    bool ok = true;
    ok &= transition_expect(&page, "<late-start-replacement>",
        "(()=>{const late=document.getElementById('late'),log=[];"
        "let replaced=false;"
        "const done=()=>{globalThis.pocSummary=log.join(',')+'|'+"
        "late.style.opacity+'/'+getComputedStyle(late).opacity+'|'+"
        "__tilefinchInlineTransition(late.__handle,"
        "'opacity')};"
        "for(const type of ['transitionrun','transitionstart',"
        "'transitionend','transitioncancel'])late.addEventListener(type,"
        "event=>{log.push(event.type.slice(10));"
        "if(type==='transitionstart'&&!replaced){replaced=true;"
        "late.style.opacity='0.2'}done()});"
        "late.style.opacity='0.5';done()})()", 16, 0, "run|0.5/1|true");
    /* The first frame fixes the delay's origin; the next one comes 200 ms
       later, past the delay and the whole duration. */
    ScriptResult step = {0};
    ok &= script_runtime_advance(page.runtime, 16, 16, &step)
          && script_runtime_advance(page.runtime, 200, 16, &step);
    ok &= transition_expect(&page, "<late-start-replacement-settled>", NULL,
        16, 24, "run,start,cancel,run,start,end|0.2/0.2|false");
    ok &= transition_expect(&page, "<chained-start-replacement>",
        "(()=>{const chain=document.getElementById('chain');"
        "let frame=0,starts=0,ends=0,most=0,inFrame=0,lastFrame=-1;"
        "const tick=()=>{frame++;if(frame<200)requestAnimationFrame(tick)};"
        "requestAnimationFrame(tick);"
        "chain.addEventListener('transitionstart',()=>{starts++;"
        "inFrame=frame===lastFrame?inFrame+1:1;lastFrame=frame;"
        "most=Math.max(most,inFrame);"
        "if(starts<=5)chain.style.opacity=String(starts/10)});"
        "chain.addEventListener('transitionend',()=>{ends++;"
        "globalThis.pocSummary='starts='+starts+' ends='+ends+"
        "' perFrame='+most+' opacity='+chain.style.opacity});"
        "globalThis.pocSummary='pending';"
        "chain.style.opacity='0';})()",
        16, 40, "starts=6 ends=1 perFrame=1 opacity=0.5");
    CHECK(transition_page_close(&page) && ok);
    return 0;
}

/* A negative delay starts a transition part-way through: a 100 ms
   transition delayed by -80 ms ends 20 ms after the change, and one delayed
   by the whole duration never runs. Times are scheduler milliseconds after
   the change, with 10 ms pumps; #v uses the event clock, #o the effect
   frame (16 ms animation frames, so its times are frame-quantized). */
static int test_transition_negative_delay(void)
{
    static const char html[] =
        "<!doctype html><body>"
        "<div id=vp style='transition:visibility 100ms linear 50ms'>a</div>"
        "<div id=vn style='transition:visibility 100ms linear -80ms'>b</div>"
        "<div id=vx style='transition:visibility 100ms linear -100ms'>c</div>"
        "<div id=op style='transition:opacity 100ms linear 50ms'>d</div>"
        "<div id=on style='transition:opacity 100ms linear -80ms'>e</div>"
        "<div id=ox style='transition:opacity 100ms linear -100ms'>f</div>"
        "</body>";
    TransitionPage page;
    CHECK(transition_page_open(&page, html, sizeof(html) - 1u));
    bool ok = true;
    ok &= transition_expect(&page, "<negative-delay>",
        "(()=>{const ids=['vp','vn','vx','op','on','ox'],times={},"
        "t0=__tilefinchNow;"
        "const done=()=>{globalThis.pocSummary=ids.map(id=>id+':'+"
        "(times[id]||[]).join('/')).join(' ')};"
        "for(const id of ids){const node=document.getElementById(id);"
        "for(const type of ['transitionstart','transitionend'])"
        "node.addEventListener(type,event=>{(times[id]||(times[id]=[]))"
        ".push(type.slice(10)+'@'+Math.round(__tilefinchNow-t0)+'e'"
        "+event.elapsedTime);done()});"
        "if(id[0]==='v')node.style.visibility='hidden';"
        "else node.style.opacity='0'}done()})()",
        10, 30,
        "vp:start@50e0/end@150e0.1 vn:start@10e0.08/end@20e0.1 vx:"
        " op:start@80e0/end@180e0.1 on:start@20e0.08/end@40e0.1 ox:");
    CHECK(transition_page_close(&page) && ok);
    return 0;
}

/* An inline colour transition between named colours (and the other colour
   forms the style engine parses) animates through rgba() values instead of
   jumping to the end value. It used to interpolate only #rgb, #rrggbb and
   numeric rgb()/rgba(). */
static int test_transition_named_colors(void)
{
    static const char html[] =
        "<!doctype html><body>"
        "<div id=n style='color:red;transition:color 200ms linear'>n</div>"
        "<div id=h style='color:hsl(0,100%,50%);"
        "transition:color 200ms linear'>h</div>"
        "<div id=a style='color:#ff000080;transition:color 200ms linear'>a"
        "</div></body>";
    TransitionPage page;
    CHECK(transition_page_open(&page, html, sizeof(html) - 1u));
    /* Each element's computed colour must pass through a value between
       its endpoints (red strictly between 255 and 0) and settle on blue. */
    static const char check[] =
        "(()=>{const out=[];for(const id of ['n','h','a']){"
        "const v=getComputedStyle(document.getElementById(id)).color,"
        "c=(v.match(/[0-9.]+/g)||[]).map(Number);"
        "if(c[0]>0&&c[0]<255&&c[2]>0&&c[2]<255)__mid[id]=true;"
        "out.push(id+':'+(__mid[id]?'mid':'none')+':'+"
        "(c[0]===0&&c[1]===0&&c[2]===255?'end':'run'))}"
        "globalThis.pocSummary=out.join(' ')})()";
    bool ok = transition_poll(&page,
        "(()=>{globalThis.__mid={};for(const id of ['n','h','a']){"
        "const el=document.getElementById(id);"
        "el.style.color=id==='a'?'rgba(0,0,255,0.5)':'blue'}})()",
        check, 40, "n:mid:end h:mid:end a:mid:end");
    CHECK(transition_page_close(&page) && ok);
    return 0;
}

/* Write, read, write: a getComputedStyle read between a reveal and the
   change that should animate is where a page expects the before-change
   style to be taken (the watcher's styleFlushed hook, which runs after a
   read's layout flush). On a page with a container query, a style-only
   read (opacity) of an element no container rule reaches could skip the
   flush (the container-free trial); while the watcher waits for that
   baseline the read still flushes and notifies it, so the transition
   starts as it did. */
static unsigned transition_read_flushes;

static bool transition_read_counting_flush(void *opaque)
{
    transition_read_flushes++;
    return navigation_relayout(opaque);
}

static int test_transition_style_read_baseline(void)
{
    static const char html[] =
        "<!doctype html><style>#box{container-type:inline-size}"
        "#t{display:none;opacity:0;transition:opacity 40ms linear}"
        "#t.on{opacity:1}@container (min-width:100px){#other{color:red}}"
        "</style><body><div id=box><div id=t>t</div></div></body>";
    TransitionPage page;
    CHECK(transition_page_open(&page, html, sizeof(html) - 1u));
    CHECK(stylesheet_has_container_queries(&page.navigation->page.stylesheet));
    script_runtime_set_synchronous_layout_callback(page.runtime,
        transition_read_counting_flush, page.navigation);
    transition_read_flushes = 0;
    ScriptResult result = {0};
    CHECK(script_runtime_evaluate_diagnostic(page.runtime,
        "(()=>{const t=document.getElementById('t'),log=[];"
        "globalThis.pocSummary='none';"
        "for(const type of ['transitionrun','transitionend'])"
        "t.addEventListener(type,e=>{log.push(e.type+':'+e.propertyName);"
        "globalThis.pocSummary=log.join(',')});"
        "t.style.display='block';"
        "if(getComputedStyle(t).opacity!=='0')throw Error('read');"
        "t.classList.add('on')})()",
        "<transition-read-baseline>", &result) && result.success);
    unsigned flushes = transition_read_flushes;
    bool ok = transition_expect(&page, "<transition-read-baseline-poll>",
        NULL, 16, 24, "transitionrun:opacity,transitionend:opacity");
    if (flushes == 0) fprintf(stderr, "transition read did not flush\n");
    CHECK(transition_page_close(&page) && ok && flushes != 0);
    return 0;
}

/* The stylesheet-transition watcher rescans only elements a batch's changes
   can reach, but every route a change takes must still start the
   transition: an ancestor's class (descendant combinator), a preceding
   sibling's class (sibling combinator), an attribute inside :has() on an
   element outside the watched subtree, and an ancestor's inline style
   (inheritance). An attribute no selector can connect to the watched
   elements snapshots none of them. */
static int test_transition_watch_scopes(void)
{
    static const char html[] =
        "<!doctype html><style>"
        ".t{transition:opacity 30ms,visibility 30ms}"
        "body.dim .a{opacity:.5}"
        "html[data-tone=dim] #d{opacity:.2}"
        "#flag.on+#list .b{opacity:.4}"
        "body:has(#u.hot) .c{opacity:.3}"
        "</style><body><div id=flag></div><div id=list>"
        "<div id=a class='t a'>a</div><div id=b class='t b'>b</div>"
        "<div id=c class='t c'>c</div><div id=d class=t>d</div></div>"
        "<div id=elsewhere><span id=u>u</span></div></body>";
    TransitionPage page;
    CHECK(transition_page_open(&page, html, sizeof(html) - 1u));
    bool ok = true;
    ok &= transition_expect(&page, "<watch-scopes-setup>",
        "(()=>{const log=[];globalThis.__clearTransitionLog=()=>log.length=0;"
        "globalThis.__census=()=>"
        "__tilefinchRootCensus.transitionSnapshots;"
        "for(const id of ['a','b','c','d'])document.getElementById(id)"
        ".addEventListener('transitionend',event=>{log.push(id+':'+"
        "event.propertyName);globalThis.pocSummary=log.sort().join(',')});"
        "globalThis.pocSummary='watching'})()", 16, 2, "watching");
    ScriptResult result = {0};
    ok &= script_runtime_advance(page.runtime, 16, 16, &result);
    ok &= transition_expect(&page, "<watch-scopes-unrelated>",
        "(()=>{const before=__census(),u=document.getElementById('u');"
        "for(let i=0;i<8;i++)u.setAttribute('data-n',String(i));"
        "Promise.resolve().then(()=>{globalThis.pocSummary="
        "'unrelated snapshots='+(__census()-before)})})()",
        16, 0, "unrelated snapshots=0");
    ok &= transition_expect(&page, "<watch-scopes-root-bookkeeping>",
        "(()=>{const before=__census();"
        "document.documentElement.dataset.inputElement='button';"
        "document.documentElement.dataset.inputClasses='action';"
        "Promise.resolve().then(()=>{globalThis.pocSummary="
        "'root snapshots='+(__census()-before)})})()",
        16, 0, "root snapshots=0");
    ok &= transition_expect(&page, "<watch-scopes-root-selector>",
        "document.documentElement.dataset.tone='dim'", 16, 8, "d:opacity");
    ok &= transition_expect(&page, "<watch-scopes-clear-log>",
        "__clearTransitionLog();globalThis.pocSummary='ready'", 16, 0, "ready");
    ok &= transition_expect(&page, "<watch-scopes-ancestor-class>",
        "document.body.classList.add('dim')", 16, 8, "a:opacity");
    ok &= transition_expect(&page, "<watch-scopes-sibling-class>",
        "document.getElementById('flag').classList.add('on')", 16, 8,
        "a:opacity,b:opacity");
    ok &= transition_expect(&page, "<watch-scopes-has>",
        "document.getElementById('u').classList.add('hot')", 16, 8,
        "a:opacity,b:opacity,c:opacity");
    ok &= transition_expect(&page, "<watch-scopes-inherited-style>",
        "document.getElementById('list').style.visibility='hidden'", 16, 8,
        "a:opacity,a:visibility,b:opacity,b:visibility,c:opacity,"
        "c:visibility,d:visibility");
    CHECK(transition_page_close(&page) && ok);
    return 0;
}

/* Delegated frameworks register several transition types and both phases on
   the same root. Only the first registration needs descendant discovery;
   later DOM/style mutations still discover newly transitioning children. */
static int test_transition_listener_discovery_reuse(void)
{
    static const char html[] =
        "<!doctype html><style>.t{transition:opacity 30ms}</style>"
        "<body><div id=root></div></body>";
    TransitionPage page;
    CHECK(transition_page_open(&page, html, sizeof(html) - 1u));
    bool ok = transition_expect(&page, "<listener-discovery-reuse>",
        "(()=>{const root=document.getElementById('root');"
        "for(let i=0;i<24;i++){const child=document.createElement('div');"
        "child.className='t';root.appendChild(child)}"
        "const count=()=>__tilefinchRootCensus.transitionDiscoveryVisits||0;"
        "const before=count();root.addEventListener('transitionend',()=>{});"
        "const initial=count()-before,registered=count();"
        "for(const type of ['transitionrun','transitionstart','transitionend',"
        "'transitioncancel'])for(const capture of [false,true])"
        "root.addEventListener(type,()=>{},capture);"
        "globalThis.pocSummary='initial='+initial+' repeat='+"
        "(count()-registered)})()",
        16, 2, "initial=24 repeat=0");
    ok &= transition_expect(&page, "<listener-discovery-new-child>",
        "(()=>{const root=document.getElementById('root');"
        "const child=document.createElement('div');child.id='late';"
        "child.className='t';root.appendChild(child);"
        "root.addEventListener('transitionend',event=>{"
        "if(event.target===child)globalThis.pocSummary='late:'+"
        "event.propertyName});globalThis.pocSummary='added'})()",
        16, 2, "added");
    ok &= transition_expect(&page, "<listener-discovery-new-transition>",
        "document.getElementById('late').style.opacity='0'",
        16, 6, "late:opacity");
    CHECK(transition_page_close(&page) && ok);
    return 0;
}

static int test_transition_discovery_uses_changed_subtree(void)
{
    static const char html[] =
        "<!doctype html><style>.t{transition:opacity 30ms}</style>"
        "<body><div id=unrelated></div><section id=changed><div id=late>"
        "child</div></section></body>";
    TransitionPage page;
    CHECK(transition_page_open(&page, html, sizeof(html) - 1u));
    bool ok = transition_expect(&page, "<discovery-subtree-setup>",
        "(()=>{const other=document.getElementById('unrelated');"
        "for(let i=0;i<160;i++)other.appendChild(document.createElement('div'));"
        "document.body.addEventListener('transitionend',event=>{"
        "if(event.target.id==='late')pocSummary='late:'+event.propertyName});"
        "pocSummary='ready'})()", 16, 2, "ready");
    ok &= transition_expect(&page, "<discovery-subtree-mutation>",
        "globalThis.discoveryBefore=__tilefinchRootCensus.transitionDiscoveryVisits;"
        "document.getElementById('late').className='t';pocSummary='changed'",
        16, 2, "changed");
    ok &= transition_expect(&page, "<discovery-subtree-count>",
        "pocSummary=(__tilefinchRootCensus.transitionDiscoveryVisits-"
        "discoveryBefore<8)?'bounded':'whole-root'", 16, 1, "bounded");
    ok &= transition_expect(&page, "<discovery-subtree-transition>",
        "document.getElementById('late').style.opacity='0'",
        16, 6, "late:opacity");
    CHECK(transition_page_close(&page) && ok);
    return 0;
}

#include <time.h>
static double transition_profile_now_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (double) now.tv_sec * 1000.0 + (double) now.tv_nsec / 1e6;
}

/* Host profile, not a gate: 64 elements that listen for transitionend, then
   batches of attribute changes, each its own script turn. "unrelated" sets
   a data attribute outside the watched elements; "ancestor" toggles a class
   on <body> that no rule names, which still reaches all of them. Reports the
   snapshots and computed-property reads a batch costs and its host time,
   against the same page with no listeners. */
static int profile_transition_watch(void)
{
    char html[8192];
    size_t used = (size_t) snprintf(html, sizeof(html),
        "<!doctype html><style>.t{transition:opacity 200ms}"
        "body.dim .t{opacity:.5}</style><body><div id=list>");
    for (unsigned i = 0; i < 64; i++)
        used += (size_t) snprintf(html + used, sizeof(html) - used,
                                  "<div class=t>%u</div>", i);
    used += (size_t) snprintf(html + used, sizeof(html) - used,
        "</div><div id=elsewhere><span id=u>u</span></div></body>");
    static const char *const kinds[] = { "unrelated", "ancestor" };
    static const char *const changes[] = {
        "document.getElementById('u').setAttribute('data-n','%u')",
        "document.body.classList.toggle('x%u')",
    };
    for (unsigned kind = 0; kind < 2; kind++)
    for (unsigned watched = 0; watched < 2; watched++) {
        TransitionPage page;
        CHECK(transition_page_open(&page, html, used));
        ScriptResult result = {0};
        char setup[256];
        snprintf(setup, sizeof(setup),
            "(()=>{if(%u)for(const node of document.querySelectorAll('.t'))"
            "node.addEventListener('transitionend',()=>{})})()", watched);
        CHECK(script_runtime_evaluate_diagnostic(page.runtime, setup,
                                                 "<profile-setup>", &result)
              && result.success);
        for (unsigned tick = 0; tick < 4; tick++)
            CHECK(script_runtime_advance(page.runtime, 16, 16, &result));
        static const char census[] =
            "globalThis.pocSummary=(__tilefinchRootCensus.transitionSnapshots"
            "||0)+' '+(__tilefinchRootCensus.transitionSnapshotReads||0)";
        CHECK(script_runtime_evaluate_diagnostic(page.runtime, census,
                                                 "<profile-census>", &result)
              && result.success);
        unsigned calls_before = 0, reads_before = 0;
        CHECK(sscanf(result.summary, "%u %u", &calls_before,
                     &reads_before) == 2);
        const unsigned batches = 200;
        double started = transition_profile_now_ms();
        for (unsigned batch = 0; batch < batches; batch++) {
            char source[128];
            /* Two alternating tokens keep <body>'s class list short. */
            snprintf(source, sizeof(source), changes[kind],
                     kind == 0 ? batch : batch % 2u);
            CHECK(script_runtime_evaluate_diagnostic(page.runtime, source,
                                                     "<profile-batch>",
                                                     &result)
                  && result.success);
        }
        double elapsed = transition_profile_now_ms() - started;
        CHECK(script_runtime_evaluate_diagnostic(page.runtime, census,
                                                 "<profile-census>", &result)
              && result.success);
        unsigned calls = 0, reads = 0;
        CHECK(sscanf(result.summary, "%u %u", &calls, &reads) == 2);
        calls -= calls_before;
        reads -= reads_before;
        fprintf(stderr, "transition watch profile: %-9s watched=%-2u "
                "snapshots/batch=%.1f reads/batch=%.1f host ms/batch=%.4f\n",
                kinds[kind], watched ? 64u : 0u, (double) calls / batches,
                (double) reads / batches, elapsed / batches);
        CHECK(transition_page_close(&page));
    }
    return 0;
}

/* An emergency break (word-break: break-all) fits graphemes with the same
   pair kerning the line is drawn with. Measured one at a time, a tightly
   kerned pair such as "AV" looked wider than it is and every line broke a
   grapheme early: 16 lines here instead of 11. */
static int test_emergency_break_uses_pair_kerning(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.javascript.enabled = true;
    CHECK(browser_config_set_font_paths(&config,
        TILEFINCH_TEST_SOURCE_DIR "/fonts/DejaVuSans-Latin.ttf",
        TILEFINCH_TEST_SOURCE_DIR "/fonts/DejaVuSerif-Latin.ttf",
        TILEFINCH_TEST_SOURCE_DIR "/fonts/DejaVuSans-Oblique-Latin.ttf",
        TILEFINCH_TEST_SOURCE_DIR "/fonts/DejaVuSans-Bold-Latin.ttf",
        TILEFINCH_TEST_SOURCE_DIR "/fonts/DejaVuSerif-Bold-Latin.ttf",
        TILEFINCH_TEST_SOURCE_DIR "/fonts/TilefinchSans-Regular.ttf",
        TILEFINCH_TEST_SOURCE_DIR "/fonts/TilefinchSans-Bold.ttf",
        1536u * 1024u));
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    static const char page[] =
        "<!doctype html><style>body{margin:0}</style>"
        "<div id=k style='width:64px;font:32px sans-serif;line-height:40px;"
        "word-break:break-all'>AVAVAVAVAVAVAVAVAVAVAVAVAVAVAVAV</div>";
    CHECK(engine != NULL && browser_engine_commit_html(engine,
        "https://kerning.test/", page, sizeof(page) - 1, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    script_runtime_set_synchronous_layout_callback(navigation->page.runtime,
        computed_style_test_flush, navigation);
    ScriptResult result = {0};
    CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
        "globalThis.pocSummary=String(document.getElementById('k')"
        ".getBoundingClientRect().height/40)", "<kerning>", &result)
        && result.success);
    CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
        "globalThis.pocSummary", "<kerning-read>", &result));
    if (strcmp(result.summary, "11") != 0)
        fprintf(stderr, "emergency-break lines=%s\n", result.summary);
    CHECK(strcmp(result.summary, "11") == 0);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

/* The page, native picker and Find must agree on a partial command,
   even when the rendered case differs from the source bytes. */
static int test_text_highlight_geometry(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.javascript.enabled = true;
    CHECK(browser_config_set_font_paths(&config,
        TILEFINCH_TEST_SOURCE_DIR "/fonts/DejaVuSans-Latin.ttf",
        TILEFINCH_TEST_SOURCE_DIR "/fonts/DejaVuSerif-Latin.ttf",
        TILEFINCH_TEST_SOURCE_DIR "/fonts/DejaVuSans-Oblique-Latin.ttf",
        TILEFINCH_TEST_SOURCE_DIR "/fonts/DejaVuSans-Bold-Latin.ttf",
        TILEFINCH_TEST_SOURCE_DIR "/fonts/DejaVuSerif-Bold-Latin.ttf",
        TILEFINCH_TEST_SOURCE_DIR "/fonts/TilefinchSans-Regular.ttf",
        TILEFINCH_TEST_SOURCE_DIR "/fonts/TilefinchSans-Bold.ttf",
        1536u * 1024u));
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    static const char page[] =
        "<!doctype html><meta name=viewport content='width=device-width'>"
        "<style>body{margin:0;font:24px sans-serif;text-transform:uppercase;"
        "letter-spacing:2px}</style><div id=t>iiiiwww</div>";
    CHECK(engine && browser_engine_commit_html(engine, "https://text.test/",
                                               page, sizeof(page)-1, true));
    NavigationSession *nav = browser_engine_navigation(engine);
    PageSelection selection;
    CHECK(browser_engine_selection_begin(engine, &selection, 0, 0)
          && browser_engine_selection_move(engine, &selection, SELECT_PREVIOUS_LETTER)
          && !strcmp(selection.preview.text, "i") && selection.preview.count == 1);
    PageFindIndex find = {0};
    Budget budget;
    budget_init(&budget, 16384);
    CHECK(page_find_build(&find, &budget, &nav->page.layout, "i"));
    PageFindRect rect;
    CHECK(page_find_match_rects(&find, &nav->page.layout, 0, &rect, 1) == 1);
    script_runtime_set_synchronous_layout_callback(nav->page.runtime,
        computed_style_test_flush, nav);
    ScriptResult result = {0};
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "(()=>{const n=document.getElementById('t').firstChild,r=document.createRange();"
        "r.setStart(n,0);r.setEnd(n,1);"
        "globalThis.pocSummary=String(r.getBoundingClientRect().width)})()",
        "<text-range>", &result) && result.success);
    int range = atoi(result.summary);
    int picked = selection.preview.rects[0].width;
    if (range != rect.width || picked != rect.width)
        fprintf(stderr, "text geometry: find=%d range=%d selection=%d\n",
                rect.width, range, picked);
    CHECK(range == rect.width && picked == rect.width && range > 0);
    page_find_clear(&find);
    CHECK(!budget.current && browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

/* An author exception ends only its own script, whatever its message says;
   fatal engine failures are recognised from what the script hit, not from
   error text a page controls. */
static int test_author_error_text_is_not_fatal(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.javascript.enabled = true;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    static const char page[] =
        "<!doctype html><script>throw new Error('allocation failed: out of "
        "memory limit, interrupted')</script>"
        "<script>globalThis.pocSummary='later-script-ran'</script>";
    CHECK(engine != NULL);
    bool committed = browser_engine_commit_html(engine,
        "https://author-error.test/", page, sizeof(page) - 1, true);
    if (!committed)
        fprintf(stderr, "author-error commit: %s\n",
                browser_engine_last_error(engine));
    CHECK(committed);
    NavigationSession *navigation = browser_engine_navigation(engine);
    CHECK(strcmp(navigation->page.script_result.summary,
                 "later-script-ran") == 0);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

/* The realm is created holding all but `leave_free` of the page Budget, so
   a large inline script meets the headroom a heavy page leaves. */
typedef struct {
    Budget *budget;
    BudgetReservation reservation;
    size_t leave_free;
    bool reserved;
} TestInlineHeadroomSeam;

static ScriptHeavyPolicy test_inline_headroom_at_realm(void *opaque,
                                                       const char *url)
{
    (void) url;
    TestInlineHeadroomSeam *seam = opaque;
    size_t remaining = budget_remaining(seam->budget);
    if (!seam->reserved && remaining > seam->leave_free)
        seam->reserved = budget_reservation_acquire(
            &seam->reservation, seam->budget, BUDGET_CATEGORY_RESOURCE,
            remaining - seam->leave_free);
    ScriptHeavyPolicy policy = {0};
    return policy;
}

/* A streamed inline script that the realm cannot compile is refused while
   its text arrives, once its text so far could not be admitted: the DOM
   never holds the rest (the script reads as empty), it is reported as
   pressure, nothing fails, and the scripts before and after it run.
   Before, the parser buffered the whole text and only the end tag
   refused it. */
static int test_streamed_inline_script_refused_while_streaming(void)
{
    static const char head[] =
        "<!doctype html><body><p id=ready>READY</p>"
        "<script>globalThis.firstRan=true</script>"
        "<script id=registry>globalThis.registry={";
    static const char tail[] =
        "};globalThis.registryRan=true</script>"
        "<script>globalThis.afterRan=true</script><p>after</p></body>";
    static const char label[] =
        "registry entry label text that a bundled module carries along with "
        "its code: a message, a class list, a route or a template fragment";
    enum { ENTRIES = 14000 };
    size_t capacity = sizeof(head) + ENTRIES * 256u + sizeof(tail);
    char *html = malloc(capacity);
    CHECK(html != NULL);
    size_t length = (size_t) snprintf(html, capacity, "%s", head);
    for (size_t i = 0; i < ENTRIES; i++)
        length += (size_t) snprintf(
            html + length, capacity - length,
            "%zu:function(e,t,n){var r=n(%zu),a='%s';"
            "e.exports={id:%zu,label:a,size:r.length+a.length}},",
            i, i / 2u, label, i);
    size_t script_bytes = length - (sizeof(head) - 1u);
    length += (size_t) snprintf(html + length, capacity - length, "%s",
                                tail);
    static const char url[] = "https://streamed-registry.test/";
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    CHECK(browser_config_apply_psp_app_defaults(&config));
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error,
                                                  sizeof(error));
    CHECK(engine != NULL);
    NavigationSession *navigation = browser_engine_navigation(engine);
    TestInlineHeadroomSeam seam = {
        .budget = navigation->budget, .leave_free = 6u * MIB
    };
    browser_engine_set_heavy_page_resolver(
        engine, test_inline_headroom_at_realm, &seam);
    char fixture[128];
    CHECK(write_document_replay(fixture, url, html, length, 200, "")
          && fetch_trace_replay_begin(fixture, error, sizeof(error)));
    (void) browser_engine_load_url_with_limits(engine, url, 4u * MIB, 4000,
                                               true);
    fetch_trace_end();
    remove_large_youtube_replay(fixture);
    size_t dom_peak =
        navigation->budget->categories[BUDGET_CATEGORY_DOM].peak;
    ScriptRuntime *runtime = navigation->page.runtime;
    ScriptResult probe = {0};
    bool probed = runtime != NULL && script_runtime_evaluate_diagnostic(
        runtime,
        "globalThis.pocSummary=[globalThis.firstRan===true,"
        "globalThis.registryRan===true,globalThis.afterRan===true,"
        "document.getElementById('registry').text.length,"
        "document.getElementById('ready').textContent].join()",
        "https://streamed-registry.test/probe.js", &probe);
    bool ok = probed && seam.reserved
        && strcmp(probe.summary, "true,false,true,0,READY") == 0
        && navigation->script_skipped_pressure == 1u
        && navigation->script_failed == 0u
        && dom_peak < script_bytes;
    if (!ok) {
        fprintf(stderr,
                "streamed refusal probed=%d reserved=%d summary=%s "
                "pressure=%zu failed=%zu dom-peak=%zu script=%zu\n",
                probed, seam.reserved, probe.summary,
                navigation->script_skipped_pressure,
                navigation->script_failed, dom_peak, script_bytes);
    }
    budget_reservation_release(&seam.reservation);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    free(html);
    CHECK(ok);
    return 0;
}

/* A streamed inline script compiled in place may write into the document
   (the parser inserts the written markup while the script runs) and
   rewrite and remove its own text: its functions, compiled lazily from
   their own stored copy, still run and print their source afterwards. */
static int test_streamed_inline_script_rewrites_itself(void)
{
    static const char head[] =
        "<!doctype html><body><p id=ready>READY</p><script id=writer>"
        "function lazyW(){return 'lazy-w'}/*";
    static const char tail[] =
        "*/document.write('<p id=written>written</p>');"
        "var me=document.currentScript;me.firstChild.data='changed';"
        "me.parentNode.removeChild(me);globalThis.outer=lazyW()</script>"
        "<script>globalThis.after=lazyW()+':'+String(lazyW)</script>"
        "<p>after</p></body>";
    enum { PAD = 64 * 1024 };
    size_t length = sizeof(head) - 1u + PAD + sizeof(tail) - 1u;
    char *html = malloc(length);
    CHECK(html != NULL);
    memcpy(html, head, sizeof(head) - 1u);
    memset(html + sizeof(head) - 1u, 'x', PAD);
    memcpy(html + sizeof(head) - 1u + PAD, tail, sizeof(tail) - 1u);
    static const char url[] = "https://rewriting-script.test/";
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    CHECK(browser_config_apply_psp_app_defaults(&config));
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error,
                                                  sizeof(error));
    char fixture[128];
    CHECK(engine != NULL
          && write_document_replay(fixture, url, html, length, 200, "")
          && fetch_trace_replay_begin(fixture, error, sizeof(error)));
    (void) browser_engine_load_url_with_limits(engine, url, 4u * MIB, 4000,
                                               true);
    fetch_trace_end();
    remove_large_youtube_replay(fixture);
    free(html);
    NavigationSession *navigation = browser_engine_navigation(engine);
    ScriptRuntime *runtime = navigation->page.runtime;
    CHECK(runtime != NULL);
    /* Collect the removed element, then call into its functions again. */
    (void) script_runtime_collect_and_trim(runtime);
    ScriptResult probe = {0};
    bool probed = script_runtime_evaluate_diagnostic(
        runtime,
        "globalThis.pocSummary=[globalThis.outer,globalThis.after,lazyW(),"
        "document.getElementById('written')?.textContent,"
        "document.getElementById('writer')===null].join()",
        "https://rewriting-script.test/probe.js", &probe);
    static const char expected[] =
        "lazy-w,lazy-w:function lazyW(){return 'lazy-w'},lazy-w,written,"
        "true";
    if (!probed || strcmp(probe.summary, expected) != 0)
        fprintf(stderr, "rewriting script: probed=%d summary=%s failed=%zu\n",
                probed, probe.summary, navigation->script_failed);
    CHECK(probed && strcmp(probe.summary, expected) == 0
          && navigation->script_failed == 0u);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

/* A frame taking part in a Cloudflare managed challenge gets a larger script
   heap, because the challenge interpreter does not fit the ordinary one. The
   signals are the top-level response's own `cf-mitigated: challenge` header
   and the challenge platform's document URL, so nothing a page writes can ask
   for the raise, and the top-level document never gets it. */
static int test_managed_challenge_script_heap(void)
{
    static const char page[] =
        "<!doctype html><title>Just a moment...</title>"
        "<script>globalThis.ran=true;</script><p>Verifying</p>";
    static const char platform_frame[] =
        "https://challenges.cloudflare.com/cdn-cgi/challenge-platform/h/g/"
        "turnstile/f/av0/rch/x/0x4AAAA/light/fbE/new/normal?lang=auto";
    static const char other_frame[] = "https://ads.example.test/frame";
    const size_t configured = 7u * MIB;
    const size_t raised = NAVIGATION_MANAGED_CHALLENGE_JS_HEAP_BYTES;
    const struct {
        const char *url;
        long status;
        const char *cf_mitigated;
        bool challenge_page;
    } cases[] = {
        { "https://ordinary-heap.test/", 200, "", false },
        /* A 403 from the same CDN that is not a challenge. */
        { "https://blocked-heap.test/", 403, "", false },
        { "https://challenge-heap.test/", 403, "challenge", true },
    };
    for (size_t at = 0; at < sizeof(cases) / sizeof(cases[0]); at++) {
        BrowserDeviceProfile profile;
        browser_device_profile_psp3000(&profile);
        BrowserConfig config;
        browser_config_init(&config, &profile);
        config.javascript.enabled = true;
        config.javascript.heap_limit = configured;
        char error[256] = {0};
        BrowserEngine *engine =
            browser_engine_create(&config, error, sizeof(error));
        char fixture[128];
        CHECK(engine != NULL
              && write_document_replay(fixture, cases[at].url, page,
                                       sizeof(page) - 1u, cases[at].status,
                                       cases[at].cf_mitigated)
              && fetch_trace_replay_begin(fixture, error, sizeof(error)));
        (void) browser_engine_load_url_with_limits(
            engine, cases[at].url, 1u * MIB, 1000, true);
        fetch_trace_end();
        NavigationSession *navigation = browser_engine_navigation(engine);
        ScriptRuntime *runtime =
            navigation == NULL ? NULL : navigation->page.runtime;
        CHECK(runtime != NULL);
        /* The top-level document keeps the configured heap even when it is
           the challenge page: its own script fits the ordinary limit. */
        CHECK(script_runtime_heap_remaining(runtime) <= configured);
        CHECK(navigation->managed_challenge_heap_raises == 0);
        CHECK(navigation_script_heap_limit(
                  navigation, SCRIPT_DOCUMENT_SCOPE_TOP_LEVEL, cases[at].url)
              == configured);
        CHECK(navigation_script_heap_limit(
                  navigation, SCRIPT_DOCUMENT_SCOPE_TOP_LEVEL, platform_frame)
              == configured);
        /* Every frame of a challenge page takes part in the challenge. */
        CHECK(navigation_script_heap_limit(
                  navigation, SCRIPT_DOCUMENT_SCOPE_CHILD_FRAME, other_frame)
              == (cases[at].challenge_page ? raised : configured));
        /* The platform's own frame is raised wherever it is embedded, which
           is how a Turnstile widget on an ordinary page is covered. */
        CHECK(navigation_script_heap_limit(
                  navigation, SCRIPT_DOCUMENT_SCOPE_CHILD_FRAME,
                  platform_frame) == raised);
        /* Never lowers, never stacks, and leaves disabled scripting alone. */
        size_t saved = navigation->js_memory_limit;
        navigation->js_memory_limit = 16u * MIB;
        CHECK(navigation_script_heap_limit(
                  navigation, SCRIPT_DOCUMENT_SCOPE_CHILD_FRAME,
                  platform_frame) == 16u * MIB);
        navigation->js_memory_limit = 0;
        CHECK(navigation_script_heap_limit(
                  navigation, SCRIPT_DOCUMENT_SCOPE_CHILD_FRAME,
                  platform_frame) == 0);
        navigation->js_memory_limit = saved;
        remove_large_youtube_replay(fixture);
        CHECK(browser_engine_shutdown(engine));
        browser_engine_destroy(engine);
    }
    /* Scheme, host and path prefix all have to match. */
    CHECK(navigation_url_is_challenge_platform(platform_frame));
    CHECK(!navigation_url_is_challenge_platform(
        "https://challenges.cloudflare.com/other"));
    CHECK(!navigation_url_is_challenge_platform(
        "https://challenges.cloudflare.com.evil.test/cdn-cgi/"
        "challenge-platform/"));
    CHECK(!navigation_url_is_challenge_platform(
        "http://challenges.cloudflare.com/cdn-cgi/challenge-platform/"));
    CHECK(!navigation_url_is_challenge_platform(
        "https://example.test/?next=https://challenges.cloudflare.com/"
        "cdn-cgi/challenge-platform/"));
    CHECK(!navigation_url_is_challenge_platform(NULL));
    CHECK(navigation_script_heap_limit(
              NULL, SCRIPT_DOCUMENT_SCOPE_CHILD_FRAME, platform_frame) == 0);
    return 0;
}

static int test_native_text_sync_does_not_relayout_twice(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.javascript.enabled = true;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL);
    static const char page[] =
        "<!doctype html><form action='/find'><input name=q type=search "
        "onclick='event.preventDefault()'>"
        "</form><script>let seen='';document.querySelector('input')"
        ".addEventListener('input',e=>{seen=e.target.value});</script>";
    CHECK(browser_engine_commit_html(engine, "https://search.test/", page,
              sizeof(page) - 1u, true) && browser_engine_focus_move(engine, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    size_t before = navigation->incremental_relayouts;
    CHECK(browser_engine_replace_text(engine, "psp", 3));
    CHECK(navigation->incremental_relayouts == before + 1u);
    ControllerAction action = {0};
    CHECK(browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_FORM_SUBMIT
          && strcmp(action.url, "https://search.test/find?q=psp") == 0);
    /* Implicit submission still honors the default button's click and the
       form's submit cancellation; only the input's duplicate click is gone. */
    static const char cancelled_button[] =
        "<!doctype html><form action='/find'><input name=q type=search>"
        "<button onclick='event.preventDefault()'>Find</button></form>";
    CHECK(browser_engine_commit_html(engine, "https://search.test/", cancelled_button,
              sizeof(cancelled_button) - 1u, true)
          && browser_engine_focus_move(engine, true)
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_NONE
          && action.activation_outcome == CONTROLLER_ACTIVATION_CANCELLED);
    static const char cancelled_form[] =
        "<!doctype html><form action='/find' onsubmit='event.preventDefault()'>"
        "<input name=q type=search></form>";
    CHECK(browser_engine_commit_html(engine, "https://search.test/", cancelled_form,
              sizeof(cancelled_form) - 1u, true)
          && browser_engine_focus_move(engine, true)
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_NONE
          && action.activation_outcome == CONTROLLER_ACTIVATION_CANCELLED);
    /* A disabled default button: Enter submits nothing, as in Chrome
       (HTML clicks the default button only when it is not disabled, and
       the no-submit-button rule does not apply to a form that has one),
       neither through the next enabled button nor as a one-field form. */
    static const char disabled_default[] =
        "<!doctype html><form action='/find'><input name=q type=search>"
        "<button name=go disabled>Find</button>"
        "<button name=other>Other</button></form>";
    action = (ControllerAction) {0};
    CHECK(browser_engine_commit_html(engine, "https://search.test/",
              disabled_default, sizeof(disabled_default) - 1u, true)
          && browser_engine_focus_move(engine, true));
    bool disabled_activated = browser_engine_activate(engine, &action);
    if (disabled_activated && action.type == CONTROLLER_ACTION_FORM_SUBMIT)
        fprintf(stderr, "disabled default button submitted %s\n",
                action.url);
    CHECK(!disabled_activated
          || action.type != CONTROLLER_ACTION_FORM_SUBMIT);
    /* A disabled button inside a disabled fieldset is disabled too. */
    static const char fieldset_default[] =
        "<!doctype html><form action='/find'><input name=q type=search>"
        "<fieldset disabled><button name=go>Find</button></fieldset>"
        "<button name=other>Other</button></form>";
    action = (ControllerAction) {0};
    CHECK(browser_engine_commit_html(engine, "https://search.test/",
              fieldset_default, sizeof(fieldset_default) - 1u, true)
          && browser_engine_focus_move(engine, true));
    disabled_activated = browser_engine_activate(engine, &action);
    if (disabled_activated && action.type == CONTROLLER_ACTION_FORM_SUBMIT)
        fprintf(stderr, "fieldset-disabled default button submitted %s\n",
                action.url);
    CHECK(!disabled_activated
          || action.type != CONTROLLER_ACTION_FORM_SUBMIT);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

/* User decision Q7 (2026-11-11): the PSP keyboard's Done on a field that
   is its form's only text-like field (the only field blocking HTML
   implicit submission) submits the form, as Enter does in Chrome: the
   submit event fires and can be cancelled, and the default button is
   clicked when the form has one. With two text-like fields Done only
   commits the text; START (Enter, browser_engine_activate) keeps the
   HTML rules. A textarea never submits, and a form whose default button
   is disabled is not submitted by Enter (Chrome's SubmitImplicitly). */
typedef struct {
    const char *name;
    const char *html;
    bool done_submits;
    /* The URL Enter submits to, or NULL when Enter submits nothing. */
    const char *submitted;
    bool cancelled;
} KeyboardDoneCase;

static int test_keyboard_done_implicit_submission(void)
{
#define EV_SUBMIT \
    " onsubmit=\"this.appendChild(Object.assign(document.createElement(" \
    "'input'),{type:'hidden',name:'ev',value:event.submitter?" \
    "event.submitter.name:'form'}))\""
    static const KeyboardDoneCase cases[] = {
        {"one field", "<form action='/find'" EV_SUBMIT
         "><input name=q type=search></form>",
         true, "https://search.test/find?q=psp&ev=form", false},
        {"one field, untyped input and hidden fields",
         "<form action='/find'" EV_SUBMIT "><input type=hidden name=h "
         "value=1><input name=q></form>",
         true, "https://search.test/find?h=1&q=psp&ev=form", false},
        {"one field, submit cancelled",
         "<form action='/find' onsubmit='event.preventDefault()'>"
         "<input name=q type=search></form>", true, NULL, true},
        {"one field and a checkbox, default button",
         "<form action='/find'" EV_SUBMIT "><input name=q>"
         "<input type=checkbox name=c checked>"
         "<button name=go value=1>Go</button>"
         "<button name=other value=2>Other</button></form>",
         true, "https://search.test/find?q=psp&c=on&go=1&ev=go", false},
        {"two fields, no button",
         "<form action='/login'><input name=u><input name=p type=password>"
         "</form>", false, NULL, false},
        {"two fields, submit button",
         "<form action='/login'" EV_SUBMIT "><input name=u>"
         "<input name=p type=password><button name=go value=1>Sign in"
         "</button></form>",
         false, "https://search.test/login?u=psp&p=&go=1&ev=go", false},
        {"textarea", "<form action='/post'><textarea name=t></textarea>"
         "</form>", false, NULL, false},
        {"disabled default button",
         "<form action='/find'><input name=q><button disabled name=go>Go"
         "</button><button name=other>Other</button></form>",
         false, NULL, false},
        {"no form", "<input name=q type=search>", false, NULL, false},
    };
#undef EV_SUBMIT
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.javascript.enabled = true;
    char error[256] = {0};
    BrowserEngine *engine =
        browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL);
    int failures = 0;
    for (size_t at = 0; at < sizeof(cases) / sizeof(cases[0]); at++) {
        const KeyboardDoneCase *c = &cases[at];
        char page[768];
        int length = snprintf(page, sizeof(page), "<!doctype html>%s",
                              c->html);
        CHECK(length > 0 && (size_t) length < sizeof(page));
        CHECK(browser_engine_commit_html(engine, "https://search.test/",
                                         page, (size_t) length, true)
              && browser_engine_focus_move(engine, true));
        CHECK(browser_engine_replace_text(engine, "psp", 3));
        ControllerTextInputInfo info = {0};
        bool text = browser_engine_text_input_info(engine, &info);
        bool done_submits = browser_engine_keyboard_done_submits(engine);
        ControllerAction action = {0};
        bool activated = browser_engine_activate(engine, &action);
        bool submitted = activated
            && action.type == CONTROLLER_ACTION_FORM_SUBMIT;
        bool cancelled = activated && action.type == CONTROLLER_ACTION_NONE
            && action.activation_outcome == CONTROLLER_ACTIVATION_CANCELLED;
        bool ok = text && info.editable
            && done_submits == c->done_submits
            && submitted == (c->submitted != NULL)
            && (!submitted || strcmp(action.url, c->submitted) == 0)
            && cancelled == c->cancelled;
        printf("keyboard done, %s: done_submits=%d enter=%s%s\n", c->name,
               (int) done_submits,
               submitted ? action.url : cancelled ? "cancelled" : "none",
               ok ? "" : "  <- unexpected");
        if (!ok) failures++;
    }
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    CHECK(failures == 0);
    return 0;
}

typedef struct {
    uint64_t now_us;
    unsigned publications;
    unsigned ends;
} OptionalFontInputProbe;

typedef struct {
    uint64_t last_us, maximum_gap_us;
    uint64_t interrupt_delay_us, requested_us, acknowledged_us;
    size_t checkpoints;
    char maximum_gap_phase[48];
    char last_phase[48], maximum_gap_from[48];
} FontPublicationTiming;

/* The engine paints authored focus only. Native focus is composited by the
   frontend; use the same bounded overlay as the interactive host lab. */
static bool paint_host_focus(BrowserEngine *engine)
{
    NavigationSession *navigation = browser_engine_navigation(engine);
    const NavigationEntry *entry = navigation_current(navigation);
    int x, y, width, height;
    if (entry == NULL || !controller_focused_rect(browser_engine_controller(engine),
            &x, &y, &width, &height)) return false;
    const ViewportContext *viewport = &navigation->page.layout.viewport;
    int left = viewport_css_to_device(viewport, x);
    int top = viewport_css_to_device(viewport, y - entry->scroll_y);
    int right = viewport_css_to_device(viewport, x + width);
    int bottom = viewport_css_to_device(viewport, y - entry->scroll_y + height);
    if (right <= left || bottom <= top || right <= 0 || bottom <= 0
        || left >= 480 || top >= 272) return false;
    size_t count = 0;
    uint16_t *pixels = browser_engine_framebuffer(engine, &count);
    render_paint_focus_outline(pixels, count, 480, 272, left, top,
                              right - left, bottom - top);
    return true;
}

static bool font_publication_timing(void *opaque, const char *phase, size_t work)
{
    FontPublicationTiming *timing = opaque;
    uint64_t now = tilefinch_platform_monotonic_time_us();
    if (timing->interrupt_delay_us != 0
        && strcmp(phase, "optional-font-publication") == 0 && work != 0)
        timing->requested_us = now + timing->interrupt_delay_us;
    uint64_t gap = now - timing->last_us;
    if (gap > timing->maximum_gap_us) {
        timing->maximum_gap_us = gap;
        snprintf(timing->maximum_gap_phase, sizeof(timing->maximum_gap_phase),
                 "%s", phase == NULL ? "unknown" : phase);
        snprintf(timing->maximum_gap_from, sizeof(timing->maximum_gap_from),
                 "%s", timing->last_phase);
    }
    timing->last_us = now;
    snprintf(timing->last_phase, sizeof(timing->last_phase), "%s", phase);
    timing->checkpoints++;
    if (timing->requested_us != 0 && now >= timing->requested_us
        && strncmp(phase, "layout", 6) == 0) {
        if (timing->acknowledged_us == 0) timing->acknowledged_us = now;
        return false;
    }
    return true;
}

/* Opt-in host profiler: replay real page CSS/DOM through the ordinary engine
   with device-style staged fonts. This is not a live-site CTest dependency. */
static int profile_replay_rasters(BrowserEngine *engine)
{
    const NavigationSession *navigation = browser_engine_navigation(engine);
    for (unsigned view = 0; view < 3; view++) {
        if (view == 0) (void) browser_engine_scroll_to_edge(engine, false);
        else if (view == 1) (void) browser_engine_scroll_by(
            engine, navigation->page.layout.height / 2);
        else (void) browser_engine_scroll_to_edge(engine, true);
        CHECK(browser_engine_render_frame(engine, NULL));
        size_t pixel_count = 0;
        const uint16_t *pixels = browser_engine_framebuffer(engine, &pixel_count);
        CHECK(pixels != NULL && pixel_count == 480u * 272u);
        printf("font-raster view=%u checksum=%llu\n", view,
            (unsigned long long) frame_checksum(pixels, pixel_count));
    }
    return 0;
}

typedef enum {
    PROFILE_REPLAY_SYNC, PROFILE_REPLAY_SCRIPTED,
    PROFILE_REPLAY_NATIVE, PROFILE_REPLAY_NATIVE_STRICT
} ProfileReplayMode;

static int profile_staged_font_replay(const char *trace, const char *url,
                                     uint64_t interrupt_delay_us, ProfileReplayMode incremental,
                                     const char *search_query, unsigned settle_runtime)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    if (incremental) {
        config.memory_limit = 32u * MIB;
        config.javascript.enabled = true;
        config.javascript.document_scripts_enabled = true;
        config.javascript.heap_limit = 7u * MIB;
        config.resources.enabled = true;
        config.resources.maximum_stylesheets = 24;
        config.resources.maximum_stylesheet_bytes = 2112u * 1024u;
        config.resources.maximum_stylesheet_file_bytes = 768u * 1024u;
    }
    if (search_query != NULL || settle_runtime) {
        /* Match installed-app admission, not the roomier profiling heap. */
        config.history_capacity = 4;
        config.session_cache_limit = 640u * 1024u;
        config.javascript.heap_limit = 5u * MIB;
        config.javascript.maximum_scripts = 256;
        config.javascript.maximum_total_bytes = 2u * MIB;
        config.javascript.runtime_timeout_ms = 60000;
        config.javascript.network_timeout_ms = 15000;
        config.resources.maximum_images = 24;
        config.resources.maximum_image_bytes = 1536u * 1024u;
        config.resources.maximum_image_file_bytes = 512u * 1024u;
        config.resources.maximum_decoded_image_bytes = 3u * MIB;
        config.resources.timeout_ms = 15000;
    }
    bool native = incremental == PROFILE_REPLAY_NATIVE
        || incremental == PROFILE_REPLAY_NATIVE_STRICT;
    if (native) {
        config.memory_limit = (incremental == PROFILE_REPLAY_NATIVE_STRICT ? 16u : 24u) * MIB;
        config.javascript.enabled = false;
        config.javascript.document_scripts_enabled = false;
        config.history_capacity = 4;
        config.session_cache_limit = 640u * 1024u;
        config.resources.maximum_images = 24;
        config.resources.maximum_image_bytes = 1536u * 1024u;
        config.resources.maximum_decoded_image_bytes = 3u * MIB;
    }
    CHECK(browser_config_set_font_paths(&config,
        TILEFINCH_TEST_SOURCE_DIR "/fonts/DejaVuSans-Latin.ttf",
        TILEFINCH_TEST_SOURCE_DIR "/fonts/DejaVuSerif-Latin.ttf",
        TILEFINCH_TEST_SOURCE_DIR "/fonts/DejaVuSans-Oblique-Latin.ttf",
        TILEFINCH_TEST_SOURCE_DIR "/fonts/DejaVuSans-Bold-Latin.ttf",
        TILEFINCH_TEST_SOURCE_DIR "/fonts/DejaVuSerif-Bold-Latin.ttf",
        TILEFINCH_TEST_SOURCE_DIR "/fonts/TilefinchSans-Regular.ttf",
        TILEFINCH_TEST_SOURCE_DIR "/fonts/TilefinchSans-Bold.ttf",
        1536u * 1024u));
    browser_config_set_staged_font_loading(&config, true);
    char error[256] = {0};
    CHECK(fetch_trace_replay_begin_response_keyed(trace, error, sizeof(error)));
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL && browser_engine_prepare_navigation_fonts(engine, "GET", url));
    uint64_t load_started = tilefinch_platform_monotonic_time_us(), first_preview_us = 0;
    if (incremental) {
        FontPublicationTiming load_timing = {
            .last_us = tilefinch_platform_monotonic_time_us()
        };
        TilefinchPlatformServices load_services = {
            .context = &load_timing, .cooperate = font_publication_timing
        };
        tilefinch_platform_set_services(&load_services);
        load_started = load_timing.last_us;
        uint64_t maximum_pump_us = 0;
        CHECK(browser_engine_begin_navigation_url(engine, url, 2u * MIB, 20000, true));
        (void) font_publication_timing(&load_timing, "navigation-begin-return", 0);
        if (native) {
            /* Replay opening verifies the captured body and may initialize
               host curl/proxy services. Report it, but do not confuse that
               host-only cost with an uninterrupted parser/layout slice. */
            printf("navigation-request request-begin-us=%llu\n",
                (unsigned long long) (load_timing.last_us - load_started));
            load_timing.maximum_gap_us = 0;
            load_timing.maximum_gap_phase[0] = '\0';
            load_timing.maximum_gap_from[0] = '\0';
        }
        BrowserNavigationJobQuota quota = { .load = {
            .fetch = { .maximum_body_bytes = 16u * 1024u,
                .maximum_body_callbacks = 1, .maximum_time_us = 2000 },
            .maximum_parser_body_bytes = 2048, .maximum_parser_time_us = 2000,
            .maximum_finalize_work_units = 2048, .maximum_finalize_time_us = 2000 } };
        BrowserNavigationJobStatus status = BROWSER_NAVIGATION_JOB_PENDING;
        for (size_t i = 0; i < 100000 && status == BROWSER_NAVIGATION_JOB_PENDING; i++) {
            uint64_t pump_started = tilefinch_platform_monotonic_time_us();
            status = browser_engine_pump_navigation(engine, &quota);
            uint64_t pump_us = tilefinch_platform_monotonic_time_us() - pump_started;
            if (pump_us > maximum_pump_us) maximum_pump_us = pump_us;
            (void) font_publication_timing(&load_timing, "navigation-pump-return", 0);
            BrowserProvisionalViewport preview = {0};
            if (!first_preview_us && browser_engine_provisional_viewport(engine, &preview))
                first_preview_us = tilefinch_platform_monotonic_time_us() - load_started;
        }
        tilefinch_platform_set_services(NULL);
        printf("navigation-responsiveness elapsed-us=%llu max-pump-us=%llu "
               "max-gap-us=%llu gap-ending-at=%s gap-starting-at=%s checkpoints=%zu\n",
            (unsigned long long) (tilefinch_platform_monotonic_time_us() - load_started),
            (unsigned long long) maximum_pump_us,
            (unsigned long long) load_timing.maximum_gap_us,
            load_timing.maximum_gap_phase, load_timing.maximum_gap_from,
            load_timing.checkpoints);
        CHECK(status == BROWSER_NAVIGATION_JOB_SUCCEEDED);
    } else CHECK(browser_engine_load_url(engine, url, true));
    if (interrupt_delay_us != 0) CHECK(browser_engine_focus_move(engine, true));
    CHECK(browser_engine_render_frame(engine, NULL));
    if (native) printf("navigation-preview available=%u first-preview-us=%llu first-frame-us=%llu\n",
        first_preview_us != 0, (unsigned long long) first_preview_us,
        (unsigned long long) (tilefinch_platform_monotonic_time_us() - load_started));
    if (interrupt_delay_us != 0) CHECK(paint_host_focus(engine));
    const NavigationSession *navigation = browser_engine_navigation(engine);
    if (native) {
        FontPublicationTiming idle = { .last_us = tilefinch_platform_monotonic_time_us() };
        TilefinchPlatformServices services = { .context = &idle, .cooperate = font_publication_timing };
        uint64_t maximum_idle = 0;
        for (unsigned tick = 0; tick < 128; tick++) {
            bool changed = false;
            idle.last_us = tilefinch_platform_monotonic_time_us();
            uint64_t start = idle.last_us;
            tilefinch_platform_set_services(&services);
            (void) browser_engine_run_idle_work(engine, &changed);
            (void) font_publication_timing(&idle, "idle-return", 0);
            tilefinch_platform_set_services(NULL);
            uint64_t elapsed = tilefinch_platform_monotonic_time_us() - start;
            if (elapsed > maximum_idle) maximum_idle = elapsed;
            CHECK(navigation->page.loaded && browser_engine_last_error(engine)[0] == '\0');
            if (changed) CHECK(browser_engine_render_frame(engine, NULL));
        }
        BrowserEngineMetrics metrics = {0};
        /* Include the top/middle/bottom renders in the peak, rather than
           reporting an artificially low pre-raster memory watermark. */
        CHECK(profile_replay_rasters(engine) == 0
            && browser_engine_metrics(engine, &metrics));
        printf("navigation-native limit-bytes=%zu peak-bytes=%zu retained-bytes=%zu "
            "max-idle-us=%llu max-gap-us=%llu gap-ending-at=%s gap-starting-at=%s\n",
            config.memory_limit, metrics.budget_peak, metrics.budget_current,
            (unsigned long long) maximum_idle, (unsigned long long) idle.maximum_gap_us,
            idle.maximum_gap_phase, idle.maximum_gap_from);
        CHECK(browser_engine_shutdown(engine)
            && browser_engine_metrics(engine, &metrics)
            && metrics.budget_current == 0 && metrics.budget_active_allocations == 0);
        browser_engine_destroy(engine);
        fetch_trace_end();
        return 0;
    }
    if (settle_runtime) {
        size_t initial_loaded = navigation->page.images.stats.loaded;
        size_t initial_deferred = navigation->page.deferred_image_count;
        size_t initial_heap_rejections = script_runtime_heap_rejections(navigation->page.runtime);
        CHECK(browser_engine_focus_move(engine, true)
            && browser_engine_render_frame(engine, NULL) && paint_host_focus(engine));
        uint64_t runtime_us = 0, maximum_runtime_us = 0;
        uint64_t idle_us = 0, maximum_idle_us = 0;
        uint64_t font_publication_us = 0, image_publication_us = 0;
        uint64_t startup_done_us = 0, startup_idle_us = 0;
        size_t completed_dynamic = 0;
        uint64_t settle_started = tilefinch_platform_monotonic_time_us();
        unsigned settle_ticks = settle_runtime == 1u ? 240u : settle_runtime;
        for (unsigned tick = 0; tick < settle_ticks; tick++) {
            size_t previous_failed = navigation->page.script_result.dynamic_scripts_failed;
            size_t previous_uncaught = navigation->page.script_result.uncaught_callback_errors;
            uint64_t start = tilefinch_platform_monotonic_time_us();
            bool advanced = browser_engine_advance_runtime(engine, 16, 4, NULL);
            if (!advanced)
                fprintf(stderr, "settle-advance-failure tick=%u error=%s\n",
                    tick, browser_engine_last_error(engine));
            CHECK(advanced);
            if (navigation->page.script_result.dynamic_scripts_failed != previous_failed
                || navigation->page.script_result.uncaught_callback_errors != previous_uncaught)
                fprintf(stderr, "settle-exception tick=%u failed=%zu uncaught=%zu error=%s callback=%s\n",
                    tick, navigation->page.script_result.dynamic_scripts_failed,
                    navigation->page.script_result.uncaught_callback_errors,
                    navigation->page.script_result.error,
                    navigation->page.script_result.last_uncaught_callback_error);
            uint64_t elapsed = tilefinch_platform_monotonic_time_us() - start;
            runtime_us += elapsed;
            if (elapsed > maximum_runtime_us) maximum_runtime_us = elapsed;
            const ScriptResult *current_result = &navigation->page.script_result;
            if (current_result->dynamic_scripts_completed > completed_dynamic) {
                completed_dynamic = current_result->dynamic_scripts_completed;
                startup_done_us = tilefinch_platform_monotonic_time_us() - settle_started;
                startup_idle_us = idle_us;
            }
            bool changed = false;
            size_t font_bytes = font_set_loaded_bytes(browser_engine_fonts(engine));
            size_t image_relayouts = navigation->performance.background_image_relayouts;
            start = tilefinch_platform_monotonic_time_us();
            (void) browser_engine_run_idle_work(engine, &changed);
            elapsed = tilefinch_platform_monotonic_time_us() - start;
            idle_us += elapsed;
            if (elapsed > maximum_idle_us) maximum_idle_us = elapsed;
            if (font_set_loaded_bytes(browser_engine_fonts(engine)) != font_bytes)
                font_publication_us += elapsed;
            if (navigation->performance.background_image_relayouts != image_relayouts)
                image_publication_us += elapsed;
            CHECK(navigation->page.loaded && browser_engine_last_error(engine)[0] == '\0');
        }
        const ScriptResult *result = &navigation->page.script_result;
        printf("navigation-settle initial-loaded=%zu initial-deferred=%zu "
            "runtime-us=%llu max-runtime-us=%llu idle-us=%llu max-idle-us=%llu "
            "dynamic-started=%zu completed=%zu failed=%zu error=\"%s\" "
            "final-loaded=%zu image-relayouts=%zu heap-rejections=%zu "
            "resource-us=%llu image-us=%llu relayout-us=%llu\n",
            initial_loaded, initial_deferred,
            (unsigned long long) runtime_us, (unsigned long long) maximum_runtime_us,
            (unsigned long long) idle_us, (unsigned long long) maximum_idle_us,
            result->dynamic_scripts_started, result->dynamic_scripts_completed,
            result->dynamic_scripts_failed, result->error,
            navigation->page.images.stats.loaded,
            navigation->performance.background_image_relayouts,
            script_runtime_heap_rejections(navigation->page.runtime) - initial_heap_rejections,
            (unsigned long long) navigation->performance.resource_us,
            (unsigned long long) navigation->performance.image_resource_us,
            (unsigned long long) navigation->performance.relayout_us);
        printf("navigation-startup last-dynamic-completion-us=%llu preceding-idle-us=%llu\n",
            (unsigned long long) startup_done_us, (unsigned long long) startup_idle_us);
        LayoutReuseStats reuse_stats;
        layout_reuse_cache_stats(navigation->page.layout_reuse, &reuse_stats);
        printf("navigation-publication font-us=%llu image-us=%llu counter-builds=%zu "
            "counter-hits=%zu cache-bytes=%zu fingerprint=%llu height=%d\n",
            (unsigned long long) font_publication_us,
            (unsigned long long) image_publication_us,
            reuse_stats.counter_index_builds, reuse_stats.counter_index_hits,
            reuse_stats.retained_bytes,
            (unsigned long long) navigation->page.layout.text_fingerprint,
            navigation->page.layout.height);
        if (result->error[0] != '\0') {
            script_runtime_report_memory(navigation->page.runtime, stderr);
            budget_quickjs_pool_report_rejects(stderr);
            fprintf(stderr, "navigation-startup-error callback=\"%s\" task=\"%s\"\n",
                result->last_uncaught_callback_error, result->last_uncaught_callback_task);
        }
        CHECK(result->error[0] == '\0' && result->uncaught_callback_errors == 0
            && result->dynamic_scripts_failed == 0
            && result->dynamic_scripts_started == result->dynamic_scripts_completed
            && browser_engine_focus_move(engine, true)
            && browser_engine_render_frame(engine, NULL) && paint_host_focus(engine));
        printf("navigation-selectors compounds=%llu candidates=%llu ancestor-rejections=%llu\n",
            (unsigned long long) navigation->page.stylesheet.selector_compound_calls,
            (unsigned long long) navigation->page.stylesheet.rule_index_candidates,
            (unsigned long long) navigation->page.stylesheet.rule_ancestor_filter_rejections);
        CHECK(profile_replay_rasters(engine) == 0);
        /* A rendered focus ring alone does not prove that its author handler
           ran. Refresh the result after dispatch and require allocation-free
           failure accounting across repeated post-initialization interaction.
           Previously the final focus callback could OOM after the last result
           check while this replay still returned success. */
        size_t interaction_rejections = script_runtime_heap_rejections(navigation->page.runtime);
        for (unsigned interaction = 0; interaction < 8; ++interaction) {
            CHECK(browser_engine_focus_move(engine, (interaction & 1u) == 0u)
                && browser_engine_render_frame(engine, NULL) && paint_host_focus(engine));
            CHECK(browser_engine_advance_runtime(engine, 16, 4, NULL));
            CHECK(navigation->page.script_result.error[0] == '\0'
                && navigation->page.script_result.uncaught_callback_errors == 0);
        }
        CHECK(script_runtime_heap_rejections(navigation->page.runtime) == interaction_rejections);
        printf("navigation-post-settle interactions=8 uncaught=0 heap-rejections=0\n");
        const Budget *load_budget = browser_engine_budget(engine);
        printf("navigation-memory current=%zu peak=%zu allocations=%zu frees=%zu\n",
            load_budget->current, load_budget->peak,
            load_budget->allocation_count, load_budget->free_count);
        for (size_t category = 0; category < BUDGET_CATEGORY_COUNT; category++) {
            const BudgetCategoryStats *stats = &load_budget->categories[category];
            printf("navigation-memory-category id=%zu current=%zu peak=%zu allocations=%zu frees=%zu\n",
                category, stats->current, stats->peak,
                stats->allocation_count, stats->free_count);
        }
        CHECK(browser_engine_shutdown(engine));
        browser_engine_destroy(engine);
        fetch_trace_end();
        return 0;
    }
    if (search_query != NULL) {
        lxb_dom_node_t *input = test_reader_find_id(
            lxb_dom_interface_node(navigation->page.document.html), "searchInput");
        CHECK(input != NULL && browser_engine_focus_node(engine, input));
        int x, y, width, height;
        CHECK(controller_focused_rect(browser_engine_controller(engine),
              &x, &y, &width, &height));
        x = viewport_css_to_device(&navigation->page.layout.viewport, x + 8);
        y = viewport_css_to_device(&navigation->page.layout.viewport,
            y - navigation_current(navigation)->scroll_y + height / 2);
        bool activate = false, changed = false;
        CHECK(browser_engine_pointer_event(engine, CONTROLLER_POINTER_DOWN,
                  x, y, &activate, &changed)
              && browser_engine_pointer_event(engine, CONTROLLER_POINTER_UP,
                  x, y, &activate, &changed)
              && activate && browser_engine_pointer_commit_click(engine));
        ControllerTextInputInfo input_info = {0};
        CHECK(browser_engine_text_input_info(engine, &input_info) && input_info.editable
              && browser_engine_replace_text(engine, search_query, strlen(search_query)));
        ControllerAction action = {0};
        CHECK(browser_engine_activate(engine, &action));
        printf("search-journey action=%d outcome=%d url=%s\n",
               action.type, action.activation_outcome, action.url);
        CHECK(action.type == CONTROLLER_ACTION_FORM_SUBMIT
              && strstr(action.url, "search=psp") != NULL
              && browser_engine_begin_navigation_action(engine, &action, 2u * MIB, 60000));
        BrowserNavigationJobQuota quota = { .load = {
            .fetch = { .maximum_body_bytes = 16384, .maximum_body_callbacks = 1,
                .maximum_time_us = 2000 }, .maximum_parser_body_bytes = 2048,
            .maximum_parser_time_us = 2000, .maximum_finalize_work_units = 2048,
            .maximum_finalize_time_us = 2000 } };
        BrowserNavigationJobStatus status = BROWSER_NAVIGATION_JOB_PENDING;
        for (unsigned pump = 0; pump < 100000 && status == BROWSER_NAVIGATION_JOB_PENDING; pump++)
            status = browser_engine_pump_navigation(engine, &quota);
        printf("search-journey status=%d title=%s error=%s\n", status,
               navigation->page.document.title, browser_engine_last_error(engine));
        CHECK(status == BROWSER_NAVIGATION_JOB_SUCCEEDED && navigation->page.loaded
              && strstr(navigation->page.document.title, "PSP") != NULL
              && browser_engine_render_frame(engine, NULL));
        bool found = false;
        for (size_t i = 0; i < navigation->page.layout.link_count; i++) {
            const LinkRegion *link = &navigation->page.layout.links[i];
            if (strstr(link->url, "/wiki/PlayStation_Portable") == NULL) continue;
            CHECK(browser_engine_focus_node(engine, link->node)
                  && browser_engine_render_frame(engine, NULL) && paint_host_focus(engine));
            found = true;
            break;
        }
        CHECK(found);
        puts("search-journey result-link-visible=1");
        CHECK(browser_engine_shutdown(engine));
        browser_engine_destroy(engine);
        fetch_trace_end();
        return 0;
    }
    printf("font-profile initial-bytes=%zu commands=%zu\n",
           font_set_loaded_bytes(browser_engine_fonts(engine)), navigation->page.layout.count);
    if (incremental) {
        const ExternalImageStats *stats = &navigation->page.images.stats;
        printf("navigation-images deferred=%zu loaded=%zu traversal=%lluus node=%lluus pseudo=%lluus drain=%lluus\n",
            navigation->page.deferred_image_count, stats->loaded,
            (unsigned long long) stats->traversal_us,
            (unsigned long long) stats->node_style_resolve_us,
            (unsigned long long) stats->pseudo_style_resolve_us,
            (unsigned long long) stats->drain_us);
    }
    LayoutReuseStats before = {0}, after = {0};
    FontPublicationTiming timing = { .interrupt_delay_us = interrupt_delay_us };
    TilefinchPlatformServices services = { .context = &timing,
        .cooperate = font_publication_timing };
    size_t publications = 0;
    for (size_t i = 0; i < 512 && publications == 0; i++) {
        CHECK(browser_engine_advance_runtime(engine, 16, 4, NULL));
        /* Borrow face identities only; the engine remains their sole owner.
           Count the old display list because publication replaces that list. */
        FontSet previous_fonts = *browser_engine_fonts(engine);
        size_t font_requests[32][4] = {{0}};
        for (size_t at = 0; at < navigation->page.layout.count; at++) {
            const DrawCommand *command = &navigation->page.layout.commands[at];
            if (command->type != DRAW_TEXT || command->font_family >= 32) continue;
            unsigned variant = (draw_command_font_italic(command) ? 1u : 0u)
                | (draw_uses_bold_face(command) ? 2u : 0u);
            font_requests[command->font_family][variant]++;
        }
        size_t loaded_bytes = font_set_loaded_bytes(browser_engine_fonts(engine));
        size_t relayouts = navigation->incremental_relayouts;
        size_t before_pixel_count = 0;
        const uint16_t *before_pixels = browser_engine_framebuffer(engine, &before_pixel_count);
        uint64_t before_checksum = frame_checksum(before_pixels, before_pixel_count);
        layout_reuse_cache_stats(navigation->page.layout_reuse, &before);
        timing.maximum_gap_us = 0;
        timing.checkpoints = 0;
        timing.last_us = tilefinch_platform_monotonic_time_us();
        uint64_t start = timing.last_us;
        tilefinch_platform_set_services(&services);
        bool changed = false;
        (void) browser_engine_run_idle_work(engine, &changed);
        uint64_t returned_us = tilefinch_platform_monotonic_time_us();
        (void) font_publication_timing(&timing, "idle-return", 0);
        tilefinch_platform_set_services(NULL);
        if (timing.acknowledged_us != 0) {
            CHECK(navigation->page.loaded && navigation->layout_build_cancelled
                && font_set_loaded_bytes(browser_engine_fonts(engine)) == loaded_bytes
                && navigation->incremental_relayouts == relayouts && !changed);
            printf("font-interruption requested-after-us=%llu acknowledgement-us=%llu "
                   "drain-us=%llu total-response-us=%llu retained-page=1\n",
                (unsigned long long) interrupt_delay_us,
                (unsigned long long) (timing.acknowledged_us - timing.requested_us),
                (unsigned long long) (returned_us - timing.acknowledged_us),
                (unsigned long long) (returned_us - timing.requested_us));
            /* Dispatch only after rollback releases the private layout.
               A selected node is not enough: require new framebuffer pixels. */
            CHECK(browser_engine_focus_move(engine, true));
            BrowserRenderJobStatus render_status = BROWSER_RENDER_JOB_PENDING;
            unsigned render_slices = 0;
            while (render_status == BROWSER_RENDER_JOB_PENDING && render_slices < 128) {
                render_status = browser_engine_render_frame_bounded(engine, 1000, 1);
                render_slices++;
            }
            CHECK(paint_host_focus(engine));
            uint64_t rendered_us = tilefinch_platform_monotonic_time_us();
            size_t pixel_count = 0;
            const uint16_t *pixels = browser_engine_framebuffer(engine, &pixel_count);
            CHECK(render_status == BROWSER_RENDER_JOB_COMPLETE
                  && pixel_count == before_pixel_count
                  && frame_checksum(pixels, pixel_count) != before_checksum
                  && font_set_loaded_bytes(browser_engine_fonts(engine)) == loaded_bytes);
            printf("font-input-feedback render-us=%llu request-to-pixels-us=%llu "
                   "render-slices=%u pixels-changed=1\n",
                (unsigned long long) (rendered_us - returned_us),
                (unsigned long long) (rendered_us - timing.requested_us), render_slices);
            publications++;
            break;
        }
        if (font_set_loaded_bytes(browser_engine_fonts(engine)) > loaded_bytes
            && navigation->incremental_relayouts != relayouts) {
            publications++;
            layout_reuse_cache_stats(navigation->page.layout_reuse, &after);
            size_t text_commands = 0, changed_faces = 0;
            const WebFontSet *web_fonts = stylesheet_web_font_set(
                &navigation->page.stylesheet);
            for (unsigned family = 0; family < 32; family++) {
                for (unsigned variant = 0; variant < 4; variant++) {
                    size_t count = font_requests[family][variant];
                    if (count == 0) continue;
                    bool bold = (variant & 2u) != 0;
                    const FontFace *old_face = font_context_face_at_weight(
                        &previous_fonts, web_fonts, (FontFamily) family,
                        (variant & 1u) != 0, bold, bold ? 700u : 400u);
                    const FontFace *new_face = font_context_face_at_weight(
                        browser_engine_fonts(engine), web_fonts, (FontFamily) family,
                        (variant & 1u) != 0, bold, bold ? 700u : 400u);
                    bool changed_face = (old_face == NULL ? NULL : old_face->data)
                        != (new_face == NULL ? NULL : new_face->data);
                    text_commands += count;
                    if (changed_face) changed_faces += count;
                }
            }
            printf("font-usage text-commands=%zu changed-face-commands=%zu\n",
                   text_commands, changed_faces);
            printf("font-publication elapsed-us=%llu max-gap-us=%llu gap-ending-at=%s checkpoints=%zu "
                   "style-hits=%zu style-misses=%zu parent-misses=%zu evictions=%zu resets=%zu flow-us=%llu "
                   "ascii-segments=%llu fingerprint=%llu height=%d\n",
                (unsigned long long) (returned_us - start),
                (unsigned long long) timing.maximum_gap_us, timing.maximum_gap_phase,
                timing.checkpoints,
                after.style_hits - before.style_hits,
                after.style_misses - before.style_misses,
                after.style_parent_misses - before.style_parent_misses,
                after.style_evictions - before.style_evictions,
                after.full_resets - before.full_resets,
                (unsigned long long) navigation->page.layout.performance.flow_us,
                (unsigned long long) navigation->page.layout.performance.ascii_text_segments,
                (unsigned long long) navigation->page.layout.text_fingerprint,
                navigation->page.layout.height);
        }
    }
    if (publications != 1) fprintf(stderr,
        "font-profile final-bytes=%zu dirty=%d loaded=%d error=%s\n",
        font_set_loaded_bytes(browser_engine_fonts(engine)),
        script_runtime_has_pending_mutations(navigation->page.runtime),
        navigation->page.loaded, browser_engine_last_error(engine));
    CHECK(publications == 1 && navigation->page.loaded);
    CHECK(interrupt_delay_us == 0 || timing.acknowledged_us != 0);
    if (interrupt_delay_us == 0) {
        /* Raster comparison is deliberately outside the publication timer. */
        CHECK(profile_replay_rasters(engine) == 0);
    }
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    fetch_trace_end();
    return 0;
}

static uint64_t optional_font_probe_clock(void *opaque)
{
    return ((OptionalFontInputProbe *) opaque)->now_us;
}

static bool optional_font_probe_cooperate(void *opaque, const char *phase,
                                          size_t work)
{
    OptionalFontInputProbe *probe = opaque;
    if (strcmp(phase, "optional-font-publication") != 0) return true;
    if (work == 0) { probe->ends++; return true; }
    /* A new cursor/input sample wins before any metrics are changed. */
    return ++probe->publications != 1;
}

static int test_promoted_page_preserves_style_reuse(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL && fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/tests/fixtures/http-font-promotion",
        error, sizeof(error)) && browser_engine_load_url(engine,
        "https://font-promotion.test/page", true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    LayoutReuseCache *cache = navigation->page.layout_reuse;
    lxb_dom_node_t *node = lxb_dom_interface_node(navigation->page.document.html->body);
    ComputedStyle style;
    CHECK(cache != NULL && node != NULL);
    (void) layout_reuse_cache_resolve_style(cache, &navigation->page.stylesheet,
        navigation->fonts, node, NULL, &style);
    CHECK(layout_reuse_cache_resolve_style(cache, &navigation->page.stylesheet,
        navigation->fonts, node, NULL, &style));
    layout_reuse_cache_prepare(cache, &navigation->page.stylesheet,
        navigation->fonts, navigation->images, navigation->viewport.css_width);
    CHECK(layout_reuse_cache_resolve_style(cache, &navigation->page.stylesheet,
        navigation->fonts, node, NULL, &style));
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    fetch_trace_end();
    return 0;
}

static int test_smart_font_pressure_preempts_startup(void)
{
    BrowserConfig config;
    browser_config_init(&config, NULL);
    config.memory_limit = 16u * MIB;
    config.javascript.enabled = config.javascript.document_scripts_enabled = true;
    config.resources.enabled = true;
    config.resources.web_font_mode = WEB_FONTS_ON;
    static const char page[] = "<!doctype html><style>"
        "@font-face{font-family:Optional;src:url(/late.ttf)}"
        "a{font-family:Optional,sans-serif}</style><a href=/next>Readable link</a>"
        "<script>var late=document.createElement('script');late.src='/late.js';"
        "document.head.appendChild(late);</script>";
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL && browser_engine_commit_html(engine,
        "https://font-pressure.test/", page, sizeof(page)-1, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    Budget *budget = browser_engine_budget(engine);
    CHECK(script_runtime_has_pending_startup_scripts(navigation->page.runtime)
        && fonts_external_loader_pending(&navigation->page.external_font_loader)
        && browser_engine_set_web_font_mode(engine, WEB_FONTS_SMART));
    size_t remaining = budget_remaining(budget);
    CHECK(remaining > 1536u * 1024u);
    void *pressure = budget_malloc(budget, remaining - 1536u * 1024u);
    CHECK(pressure != NULL);
    bool changed = false;
    (void) browser_engine_run_idle_work(engine, &changed);
    CHECK(navigation->page.loaded && navigation->page.web_font_pressure_fallback
        && navigation->page.web_font_fallback_attempted
        && !fonts_external_loader_pending(&navigation->page.external_font_loader)
        && navigation->page.script_result.runtime_ticks < 128u
        && script_runtime_has_pending_startup_scripts(navigation->page.runtime)
        && browser_engine_render_frame(engine, NULL)
        && browser_engine_focus_move(engine, true));
    budget_free(budget, pressure);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

static int test_sibling_focus_retains_unrelated_matches(void)
{
    BrowserConfig config;
    browser_config_init(&config, NULL);
    config.memory_limit = 16u * MIB;
    config.javascript.enabled = config.javascript.document_scripts_enabled = true;
    char page[16384];
    size_t used = (size_t) snprintf(page, sizeof(page),
        "<!doctype html><style>body{margin:0;background:white}"
        "p{margin:4px}span{color:#333}"
        "a{display:block;width:180px;height:40px;margin:12px;background:white}"
        "a:focus{color:#900;border:5px solid #0077b6;box-shadow:0 0 0 3px #0077b6}"
        "input:focus~button{color:red}a:focus~a{color:green}"
        "[data-tilefinch-focus]~a{padding-top:2px}");
    for (unsigned i = 0; i < 64; i++)
        used += (size_t) snprintf(page + used, sizeof(page) - used,
                                 ".unused%u{color:black}", i);
    used += (size_t) snprintf(page + used, sizeof(page) - used, "</style>");
    for (unsigned i = 0; i < 128; i++)
        used += (size_t) snprintf(page + used, sizeof(page) - used,
                                 "<p><span>Unrelated text %u</span></p>", i);
    used += (size_t) snprintf(page + used, sizeof(page) - used,
        "<a id=first href=/one><span>First</span></a>"
        "<a id=second href=/two><span>Second</span></a><script>void 0</script>");
    CHECK(used < sizeof(page));
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL && browser_engine_commit_html(engine,
        "https://focus-paint.test/", page, used, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    size_t before = navigation->incremental_relayouts;
    LayoutReuseStats old_stats, new_stats;
    layout_reuse_cache_stats(navigation->page.layout_reuse, &old_stats);
    CHECK(browser_engine_focus_move(engine, true)
        && navigation->incremental_relayouts == before + 1);
    CHECK(browser_engine_focus_move(engine, true)
        && navigation->incremental_relayouts == before + 2
        && browser_engine_render_frame(engine, NULL));
    layout_reuse_cache_stats(navigation->page.layout_reuse, &new_stats);
    CHECK(new_stats.style_hits > old_stats.style_hits
          && new_stats.full_resets == old_stats.full_resets);
    size_t count = 0;
    const uint16_t *pixels = browser_engine_framebuffer(engine, &count);
    uint64_t fast = frame_checksum(pixels, count);
    layout_reuse_cache_reset(navigation->page.layout_reuse);
    CHECK(navigation_relayout(navigation) && browser_engine_refresh_render_shell(engine)
        && browser_engine_render_frame(engine, NULL));
    pixels = browser_engine_framebuffer(engine, &count);
    CHECK(frame_checksum(pixels, count) == fast);
    static const char variable_css[] =
        "a:focus{--focus-ink:#084}a span{color:var(--focus-ink,#333)}"
        "body:has(a:focus) p{padding-left:2px}";
    CHECK(stylesheet_add_css(&navigation->page.stylesheet, variable_css,
        sizeof(variable_css)-1) && navigation_relayout(navigation));
    layout_reuse_cache_stats(navigation->page.layout_reuse, &old_stats);
    CHECK(browser_engine_focus_move(engine, false)
        && browser_engine_refresh_render_shell(engine)
        && browser_engine_render_frame(engine, NULL));
    layout_reuse_cache_stats(navigation->page.layout_reuse, &new_stats);
    CHECK(new_stats.full_resets > old_stats.full_resets);
    pixels = browser_engine_framebuffer(engine, &count);
    fast = frame_checksum(pixels, count);
    layout_reuse_cache_reset(navigation->page.layout_reuse);
    CHECK(navigation_relayout(navigation) && browser_engine_refresh_render_shell(engine)
        && browser_engine_render_frame(engine, NULL));
    pixels = browser_engine_framebuffer(engine, &count);
    CHECK(frame_checksum(pixels, count) == fast);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

static int test_required_rebuild_pressure_keeps_static_document(void)
{
    BrowserConfig config;
    browser_config_init(&config, NULL);
    config.memory_limit = 16u * MIB;
    config.javascript.enabled = config.javascript.document_scripts_enabled = true;
    static const char page[] = "<!doctype html><style>p{margin:0}</style>"
        "<a href=/next>Next page</a><p>Original readable text</p>"
        "<script>globalThis.retained=new Uint8Array(512*1024)</script>";
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL && browser_engine_commit_html(engine,
        "https://rebuild-pressure.test/", page, sizeof(page)-1, true));
    NavigationSession *n = browser_engine_navigation(engine);
    ScriptResult result = {0};
    CHECK(script_runtime_evaluate_diagnostic(n->page.runtime,
        "for(let i=0;i<600;i++){let p=document.createElement('p');"
        "p.textContent='Updated readable row '+i+' '+('text '.repeat(30));"
        "document.body.appendChild(p)}", "<required-update>", &result));
    n->style_rebuild_required = true;
    Budget *budget = browser_engine_budget(engine);
    size_t original_limit = budget->limit;
    budget->limit = budget->current + 128u*1024u;
    CHECK(navigation_relayout(n));
    CHECK(n->page.loaded && n->page.runtime == NULL
        && n->page.script_degradation_observed
        && n->page.layout.count > 600 && n->page.layout.link_count >= 1);
    budget->limit = original_limit;
    CHECK(browser_engine_refresh_render_shell(engine)
        && browser_engine_render_frame(engine, NULL)
        && browser_engine_focus_move(engine, true));
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

static int test_staged_optional_fonts_relayout_before_repaint(void)
{
    CHECK(test_promoted_page_preserves_style_reuse() == 0);
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.session_cache_limit = 256u * 1024u;
    config.maximum_document_bytes = 64u * 1024u;
    config.tile_capacity = 2;
    char sans[512], serif[512], italic[512], bold[512];
    char serif_bold[512], metric[512], metric_bold[512];
    snprintf(sans, sizeof(sans), "%s/fonts/DejaVuSans-Latin.ttf",
             TILEFINCH_TEST_SOURCE_DIR);
    snprintf(serif, sizeof(serif), "%s/fonts/DejaVuSerif-Latin.ttf",
             TILEFINCH_TEST_SOURCE_DIR);
    snprintf(italic, sizeof(italic),
             "%s/fonts/DejaVuSans-Oblique-Latin.ttf",
             TILEFINCH_TEST_SOURCE_DIR);
    snprintf(bold, sizeof(bold), "%s/fonts/DejaVuSans-Bold-Latin.ttf",
             TILEFINCH_TEST_SOURCE_DIR);
    snprintf(serif_bold, sizeof(serif_bold),
             "%s/fonts/DejaVuSerif-Bold-Latin.ttf",
             TILEFINCH_TEST_SOURCE_DIR);
    snprintf(metric, sizeof(metric), "%s/fonts/TilefinchSans-Regular.ttf",
             TILEFINCH_TEST_SOURCE_DIR);
    snprintf(metric_bold, sizeof(metric_bold),
             "%s/fonts/TilefinchSans-Bold.ttf",
             TILEFINCH_TEST_SOURCE_DIR);
    CHECK(browser_config_set_font_paths(
              &config, sans, serif, italic, bold, serif_bold,
              metric, metric_bold, 1536u * 1024u));
    browser_config_set_staged_font_loading(&config, true);
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    CHECK(!browser_engine_baseline_fonts_ready(engine)
          && browser_engine_prepare_native_home_font(engine)
          && browser_engine_native_home_font(engine) != NULL
          && browser_engine_native_home_font(engine)->loaded
          && (browser_engine_font_face(engine, FONT_METRIC_SANS) == NULL
              || !browser_engine_font_face(engine, FONT_METRIC_SANS)->loaded)
          && !browser_engine_baseline_fonts_ready(engine));
    for (size_t i = 0;
         i < 4 && !browser_engine_baseline_fonts_ready(engine); i++) {
        CHECK(browser_engine_pump_baseline_fonts(engine));
    }
    CHECK(browser_engine_baseline_fonts_ready(engine));
    static const char page[] =
        "<!doctype html><style>body{margin:0}#probe{display:block;"
        "font:700 22px serif;width:180px}</style><body>"
        "<a id=probe autofocus data-tilefinch-provider-media "
        "href='https://www.youtube.com/watch?v=TFTEST00001'>"
        "Metric-sensitive text wraps across this bounded box</a>"
        "<input value='Search'>"
        "<p style='font:italic 16px sans-serif'>Italic face</p>"
        "<p style='font:bold 16px sans-serif'>Bold face</p>";
    CHECK(browser_engine_commit_html(
        engine, "https://font.test/", page, sizeof(page) - 1u, true)
          && browser_engine_focus_move(engine, true));
    size_t relayouts_before =
        browser_engine_navigation(engine)->incremental_relayouts;
    size_t visual_changes = 0;
    size_t pending_slices = 0;
    bool interrupted_staging = false;
    size_t baseline_font_bytes = font_set_loaded_bytes(browser_engine_fonts(engine));
    for (size_t i = 0; i < 64; i++) {
        bool visual_changed = false;
        bool pending = browser_engine_run_idle_work(
            engine, &visual_changed);
        if (visual_changed) {
            visual_changes++;
            CHECK(browser_engine_render_frame(engine, NULL));
        }
        if (pending) pending_slices++;
        if (visual_changes == 0) {
            CHECK(font_set_loaded_bytes(browser_engine_fonts(engine)) == baseline_font_bytes
                  && browser_engine_navigation(engine)->incremental_relayouts == relayouts_before);
        }
        /* Reclaim both a completed private face and the next partial read. */
        if (pending && i == 6 && !interrupted_staging) {
            BrowserOptionalMemoryReclaim font_reclaim = {0};
            CHECK(browser_engine_reclaim_optional_memory(
                      engine, &font_reclaim)
                  && font_reclaim.font_staging_bytes > 128u * 1024u
                  && font_reclaim.total_bytes
                         >= font_reclaim.font_staging_bytes);
            interrupted_staging = true;
        }
        const FontFace *serif_face = browser_engine_font_face_variant(
            engine, FONT_SERIF, false, true);
        if (font_set_face_is_bold(
                browser_engine_fonts(engine), serif_face)) break;
    }
    CHECK(interrupted_staging && pending_slices >= 2 && visual_changes == 1
          && browser_engine_navigation(engine)->incremental_relayouts
                 == relayouts_before + 1u
          && font_set_face_is_bold(
                 browser_engine_fonts(engine),
                 browser_engine_font_face_variant(
                     engine, FONT_SERIF, false, true)));
    ControllerAction action = {0};
    CHECK(browser_engine_activate(engine, &action));
    /* Untrusted commit_html pages cannot forge data-tilefinch-provider-media,
       while focus still lands on the exact link after staged font relayout. */
    CHECK(action.type == CONTROLLER_ACTION_NAVIGATE
          && !action.prefer_native_media
          && strcmp(action.url,
                    "https://www.youtube.com/watch?v=TFTEST00001") == 0);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);

    /* A failed combined publication must retain the fallback layout, refuse
       the optional batch once, and release every private font allocation. */
    engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL && browser_engine_commit_html(
        engine, "https://font.test/", page, sizeof(page) - 1u, true));
    baseline_font_bytes = font_set_loaded_bytes(browser_engine_fonts(engine));
    int fallback_height = browser_engine_navigation(engine)->page.layout.height;
    relayouts_before = browser_engine_navigation(engine)->incremental_relayouts;
    navigation_test_refuse_next_same_document_relayout();
    for (size_t i = 0; i < 64; i++) {
        bool changed = false;
        (void) browser_engine_run_idle_work(engine, &changed);
    }
    CHECK(browser_engine_navigation(engine)->page.loaded
          && browser_engine_navigation(engine)->page.layout.height == fallback_height
          && browser_engine_navigation(engine)->incremental_relayouts == relayouts_before
          && font_set_loaded_bytes(browser_engine_fonts(engine)) == baseline_font_bytes
          && browser_engine_last_error(engine)[0] == '\0'
          && browser_engine_render_frame(engine, NULL)
          && browser_engine_shutdown(engine));
    browser_engine_destroy(engine);

    /* A supervisor cancel at a cooperate checkpoint (Circle pressed while
       the idle pump publishes the batch) is not a refusal: the faces return
       to staging with the fallback layout intact and publish on a later
       pump instead of being marked failed for the rest of the page. */
    engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL);
    for (size_t i = 0;
         i < 4 && !browser_engine_baseline_fonts_ready(engine); i++) {
        CHECK(browser_engine_pump_baseline_fonts(engine));
    }
    CHECK(browser_engine_baseline_fonts_ready(engine)
          && browser_engine_commit_html(
              engine, "https://font.test/", page, sizeof(page) - 1u, true)
          && browser_engine_focus_move(engine, true));
    baseline_font_bytes = font_set_loaded_bytes(browser_engine_fonts(engine));
    fallback_height = browser_engine_navigation(engine)->page.layout.height;
    relayouts_before = browser_engine_navigation(engine)->incremental_relayouts;
    tilefinch_test_faults()->cancel_next_layout_cooperate = true;
    OptionalFontInputProbe input_probe = { .now_us = 1000000 };
    TilefinchPlatformServices input_services = {
        .context = &input_probe,
        .monotonic_time_us = optional_font_probe_clock,
        .cooperate = optional_font_probe_cooperate
    };
    tilefinch_platform_set_services(&input_services);
    bool cancelled_once = false;
    visual_changes = 0;
    for (size_t i = 0; i < 64; i++) {
        input_probe.now_us += 50000;
        bool changed = false;
        (void) browser_engine_run_idle_work(engine, &changed);
        if (changed) {
            visual_changes++;
            CHECK(browser_engine_render_frame(engine, NULL));
        }
        CHECK(browser_engine_navigation(engine)->page.loaded
              && browser_engine_last_error(engine)[0] == '\0');
        if (!cancelled_once
            && !tilefinch_test_faults()->cancel_next_layout_cooperate) {
            cancelled_once = true;
            CHECK(!changed
                  && browser_engine_navigation(engine)->page.layout.height
                         == fallback_height
                  && browser_engine_navigation(engine)->incremental_relayouts
                         == relayouts_before
                  && font_set_loaded_bytes(browser_engine_fonts(engine))
                         == baseline_font_bytes);
            CHECK(browser_engine_render_frame(engine, NULL) && paint_host_focus(engine));
            size_t count = 0;
            const uint16_t *pixels = browser_engine_framebuffer(engine, &count);
            uint64_t before = frame_checksum(pixels, count);
            CHECK(browser_engine_focus_move(engine, true)
                  && browser_engine_render_frame(engine, NULL) && paint_host_focus(engine));
            pixels = browser_engine_framebuffer(engine, &count);
            CHECK(frame_checksum(pixels, count) != before
                  && font_set_loaded_bytes(browser_engine_fonts(engine))
                         == baseline_font_bytes);
        }
        if (font_set_face_is_bold(
                browser_engine_fonts(engine),
                browser_engine_font_face_variant(
                    engine, FONT_SERIF, false, true))) break;
    }
    tilefinch_platform_set_services(NULL);
    CHECK(input_probe.publications == 3 && input_probe.ends == 3
          && cancelled_once && visual_changes == 1
          && browser_engine_navigation(engine)->incremental_relayouts
                 == relayouts_before + 1u
          && font_set_loaded_bytes(browser_engine_fonts(engine))
                 > baseline_font_bytes
          && font_set_face_is_bold(
                 browser_engine_fonts(engine),
                 browser_engine_font_face_variant(
                     engine, FONT_SERIF, false, true))
          && browser_engine_render_frame(engine, NULL)
          && browser_engine_shutdown(engine));
    browser_engine_destroy(engine);

    /* A page whose layout cost more than the publication limit keeps its
       fallback faces: no staging reads, no batch relayout, no error. */
    /* The device entry point uses only browser_config_init; the guards
       must be on by default there, not only in the memory-profile helper. */
    CHECK(config.fonts.maximum_publication_work_units == 200000u
          && config.resources.maximum_publication_work_units == 200000u
          && config.startup_resource_deferral_us == 3000000u);
    BrowserConfig guarded = config;
    guarded.fonts.maximum_publication_work_units = 1u;
    engine = browser_engine_create(&guarded, error, sizeof(error));
    CHECK(engine != NULL);
    for (size_t i = 0;
         i < 4 && !browser_engine_baseline_fonts_ready(engine); i++) {
        CHECK(browser_engine_pump_baseline_fonts(engine));
    }
    CHECK(browser_engine_baseline_fonts_ready(engine)
          && browser_engine_commit_html(
              engine, "https://font.test/", page, sizeof(page) - 1u, true)
          && browser_engine_focus_move(engine, true));
    baseline_font_bytes = font_set_loaded_bytes(browser_engine_fonts(engine));
    fallback_height = browser_engine_navigation(engine)->page.layout.height;
    relayouts_before = browser_engine_navigation(engine)->incremental_relayouts;
    CHECK(browser_engine_navigation(engine)->page.layout.layout_work_units > 1u);
    for (size_t i = 0; i < 64; i++) {
        bool changed = false;
        (void) browser_engine_run_idle_work(engine, &changed);
        CHECK(!changed);
    }
    BrowserOptionalMemoryReclaim guard_reclaim = {0};
    CHECK(browser_engine_navigation(engine)->page.loaded
          && browser_engine_navigation(engine)->page.layout.height == fallback_height
          && browser_engine_navigation(engine)->incremental_relayouts == relayouts_before
          && font_set_loaded_bytes(browser_engine_fonts(engine)) == baseline_font_bytes
          && browser_engine_reclaim_optional_memory(engine, &guard_reclaim)
          && guard_reclaim.font_staging_bytes == 0
          && browser_engine_last_error(engine)[0] == '\0'
          && browser_engine_render_frame(engine, NULL));
    /* A per-page publication refusal is not a permanent failed font file.
       The following provider navigation must still admit its bold faces. */
    CHECK(browser_engine_prepare_navigation_fonts(engine, "GET",
              "https://www.youtube.com/results?search_query=fixture")
          && font_set_face_is_bold(browser_engine_fonts(engine),
              browser_engine_font_face_variant(engine, FONT_SANS, false, true))
          && browser_engine_shutdown(engine));
    browser_engine_destroy(engine);

    /* Queued startup scripts defer optional faces, but only for the
       configured wall-clock window: an external script that never arrives
       must not hold the batch until the runtime turn cap. */
    BrowserConfig deferred = config;
    deferred.javascript.enabled = true;
    deferred.javascript.document_scripts_enabled = true;
    deferred.startup_resource_deferral_us = 2000000u;
    static const char deferred_page[] =
        "<!doctype html><style>body{margin:0}#probe{display:block;"
        "font:700 22px serif;width:180px}</style><body>"
        "<p id=probe>Metric-sensitive text wraps across this bounded box</p>"
        "<p style='font:italic 16px sans-serif'>Italic face</p>"
        "<p style='font:bold 16px sans-serif'>Bold face</p>"
        "<script>var late=document.createElement('script');"
        "late.src='/late.js';document.head.appendChild(late);</script>";
    engine = browser_engine_create(&deferred, error, sizeof(error));
    CHECK(engine != NULL);
    for (size_t i = 0;
         i < 4 && !browser_engine_baseline_fonts_ready(engine); i++) {
        CHECK(browser_engine_pump_baseline_fonts(engine));
    }
    OptionalFontInputProbe deferral_clock = { .now_us = 5000000 };
    TilefinchPlatformServices deferral_services = {
        .context = &deferral_clock,
        .monotonic_time_us = optional_font_probe_clock
    };
    tilefinch_platform_set_services(&deferral_services);
    CHECK(browser_engine_baseline_fonts_ready(engine));
    bool deferred_committed = browser_engine_commit_html(
        engine, "https://font.test/", deferred_page,
        sizeof(deferred_page) - 1u, true);
    if (!deferred_committed)
        fprintf(stderr, "deferred commit failed: %s\n",
                browser_engine_last_error(engine));
    CHECK(deferred_committed && browser_engine_render_frame(engine, NULL));
    CHECK(browser_engine_navigation(engine)->page.runtime != NULL
          && script_runtime_has_pending_startup_scripts(
                 browser_engine_navigation(engine)->page.runtime));
    relayouts_before = browser_engine_navigation(engine)->incremental_relayouts;
    for (size_t i = 0; i < 32; i++) {
        deferral_clock.now_us += 50000;
        bool changed = false;
        CHECK(browser_engine_run_idle_work(engine, &changed) && !changed);
    }
    BrowserOptionalMemoryReclaim deferred_reclaim = {0};
    CHECK(browser_engine_navigation(engine)->incremental_relayouts == relayouts_before
          && browser_engine_reclaim_optional_memory(engine, &deferred_reclaim)
          && deferred_reclaim.font_staging_bytes == 0);
    deferral_clock.now_us += 2000000;
    visual_changes = 0;
    for (size_t i = 0; i < 64; i++) {
        bool changed = false;
        (void) browser_engine_run_idle_work(engine, &changed);
        if (changed) {
            visual_changes++;
            CHECK(browser_engine_render_frame(engine, NULL));
        }
        if (font_set_face_is_bold(
                browser_engine_fonts(engine),
                browser_engine_font_face_variant(
                    engine, FONT_SERIF, false, true))) break;
    }
    CHECK(visual_changes == 1
          && browser_engine_navigation(engine)->incremental_relayouts
                 == relayouts_before + 1u
          && script_runtime_has_pending_startup_scripts(
                 browser_engine_navigation(engine)->page.runtime)
          && browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    tilefinch_platform_set_services(NULL);

    /* A built-in provider has a known typography contract: its bold faces
       must be ready before the candidate can perform its first layout. A
       normal destination and provider Home keep staged loading. */
    engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL);
    while (!browser_engine_baseline_fonts_ready(engine))
        CHECK(browser_engine_pump_baseline_fonts(engine));
    CHECK(browser_engine_prepare_navigation_fonts(
              engine, "GET", "https://example.test/")
          && !font_set_face_is_bold(
                 browser_engine_fonts(engine),
                 browser_engine_font_face_variant(
                     engine, FONT_SANS, false, true)));
    CHECK(browser_engine_prepare_navigation_fonts(
              engine, "GET", "https://www.youtube.com/")
          && !font_set_face_is_bold(
                 browser_engine_fonts(engine),
                 browser_engine_font_face_variant(
                     engine, FONT_SANS, false, true)));
    static const char provider_home[] =
        "<!doctype html><style>b{font-weight:700}</style>"
        "<body><b>Search videos</b><input autofocus>";
    const char policy[] = "b{color:red}";
    NavigationSession *nav = browser_engine_navigation(engine);
    CHECK(nav != NULL
          && browser_engine_set_user_css(engine, policy, sizeof(policy) - 1)
          && nav->style_rebuild_required
          && browser_engine_set_user_css(engine, policy, sizeof(policy) - 1)
          && nav->style_rebuild_required);
    CHECK(browser_engine_commit_html(
              engine, "https://www.youtube.com/", provider_home,
              sizeof(provider_home) - 1u, true));
    CHECK(!nav->style_rebuild_required
          && browser_engine_set_user_css(engine, policy, sizeof(policy) - 1)
          && !nav->style_rebuild_required
          && !browser_engine_set_user_css(engine, NULL, sizeof(policy) - 1));
    for (size_t i = 0; i < 8; i++) {
        bool visual_changed = false;
        (void) browser_engine_run_idle_work(engine, &visual_changed);
        CHECK(!visual_changed);
    }
    CHECK(!font_set_face_is_bold(
        browser_engine_fonts(engine),
        browser_engine_font_face_variant(engine, FONT_SANS, false, true)));
    CHECK(browser_engine_prepare_navigation_fonts(
              engine, "GET",
              "https://m.youtube.com/results?search_query=fixture")
          && font_set_face_is_bold(
                 browser_engine_fonts(engine),
                 browser_engine_font_face_variant(
                     engine, FONT_SANS, false, true))
          && font_set_face_is_bold(
                 browser_engine_fonts(engine),
                 browser_engine_font_face_variant(
                     engine, FONT_METRIC_SANS, false, true))
          && browser_engine_set_user_css(engine, "b{color:tan}", sizeof(policy) - 1)
          && nav->style_rebuild_required
          && !memcmp(nav->user_css, "b{color:tan}", sizeof(policy) - 1)
          && browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

/* Bold text loads only the bold face its family draws with: sans-serif uses
   DejaVu Sans Bold and Arial/Helvetica use TilefinchSans Bold, so a page
   that uses one of them must not stage the other (77 or 98 KB). */
static int test_optional_bold_faces_follow_page_families(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.session_cache_limit = 256u * 1024u;
    config.maximum_document_bytes = 64u * 1024u;
    config.tile_capacity = 2;
    char sans[512], serif[512], italic[512], bold[512];
    char serif_bold[512], metric[512], metric_bold[512];
    snprintf(sans, sizeof(sans), "%s/fonts/DejaVuSans-Latin.ttf",
             TILEFINCH_TEST_SOURCE_DIR);
    snprintf(serif, sizeof(serif), "%s/fonts/DejaVuSerif-Latin.ttf",
             TILEFINCH_TEST_SOURCE_DIR);
    snprintf(italic, sizeof(italic),
             "%s/fonts/DejaVuSans-Oblique-Latin.ttf",
             TILEFINCH_TEST_SOURCE_DIR);
    snprintf(bold, sizeof(bold), "%s/fonts/DejaVuSans-Bold-Latin.ttf",
             TILEFINCH_TEST_SOURCE_DIR);
    snprintf(serif_bold, sizeof(serif_bold),
             "%s/fonts/DejaVuSerif-Bold-Latin.ttf",
             TILEFINCH_TEST_SOURCE_DIR);
    snprintf(metric, sizeof(metric), "%s/fonts/TilefinchSans-Regular.ttf",
             TILEFINCH_TEST_SOURCE_DIR);
    snprintf(metric_bold, sizeof(metric_bold),
             "%s/fonts/TilefinchSans-Bold.ttf",
             TILEFINCH_TEST_SOURCE_DIR);
    CHECK(browser_config_set_font_paths(
              &config, sans, serif, italic, bold, serif_bold,
              metric, metric_bold, 1536u * 1024u));
    browser_config_set_staged_font_loading(&config, true);

    static const char *const pages[] = {
        "<!doctype html><body><p style='font:bold 16px \"DejaVu Sans\"'>"
        "Named sans bold</p><p style='font:16px Arial'>Arial regular</p>",
        "<!doctype html><body><p style='font:700 16px Arial, sans-serif'>"
        "Arial bold</p><p style='font:16px \"DejaVu Sans\"'>Regular</p>",
    };
    for (size_t page = 0; page < 2; page++) {
        char error[256] = {0};
        BrowserEngine *engine = browser_engine_create(
            &config, error, sizeof(error));
        CHECK(engine != NULL);
        for (size_t i = 0;
             i < 4 && !browser_engine_baseline_fonts_ready(engine); i++)
            CHECK(browser_engine_pump_baseline_fonts(engine));
        CHECK(browser_engine_baseline_fonts_ready(engine)
              && browser_engine_commit_html(
                  engine, "https://font.test/", pages[page],
                  strlen(pages[page]), true));
        for (size_t i = 0; i < 64; i++) {
            bool changed = false;
            (void) browser_engine_run_idle_work(engine, &changed);
            if (changed) CHECK(browser_engine_render_frame(engine, NULL));
        }
        const FontSet *fonts = browser_engine_fonts(engine);
        bool generic = page == 0;
        if (fonts->sans_bold.loaded != generic
            || fonts->metric_sans_bold.loaded == generic)
            fprintf(stderr, "bold faces for page %zu: sans=%d metric=%d\n",
                    page, fonts->sans_bold.loaded,
                    fonts->metric_sans_bold.loaded);
        CHECK(fonts->sans_bold.loaded == generic
              && fonts->metric_sans_bold.loaded == !generic
              && !fonts->serif_bold.loaded
              && browser_engine_render_frame(engine, NULL)
              && browser_engine_shutdown(engine));
        browser_engine_destroy(engine);
    }
    return 0;
}

/* A deferred image whose request fails fires error (complete true); its
   one retry then succeeds and that new request fires load, once and
   after the error, with complete still true. The other images load once
   each. */
static int test_deferred_image_retry_fires_load(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.resources.enabled = true;
    config.resources.web_fonts_enabled = false;
    config.resources.maximum_images = 12;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error,
                                                  sizeof(error));
    CHECK(engine != NULL && fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/tests/fixtures/http-interactive-image-retry",
        error, sizeof(error)));
    CHECK(browser_engine_load_url(engine,
                                  "https://interactive-images.test/page",
                                  true));
    NavigationSession *nav = browser_engine_navigation(engine);
    CHECK(nav->page.loaded && nav->page.image_continuation_pending
          && nav->page.runtime != NULL);
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "globalThis.log=[];for(const i of document.images){"
        "i.onload=()=>log.push(i.id+':load:'+i.complete);"
        "i.onerror=()=>log.push(i.id+':error:'+i.complete)}",
        "<deferred-image-retry-listen>", &nav->page.script_result));
    lxb_dom_node_t *root = lxb_dom_interface_node(nav->page.document.html);
    lxb_dom_node_t *hero = test_reader_find_id(root, "hero");
    bool retried = false;
    for (unsigned pump = 0; nav->page.image_continuation_pending
                            && pump < 512; pump++) {
        bool changed = false;
        (void) browser_engine_run_deferred_image_work(engine, &changed);
        CHECK(browser_engine_advance_runtime(engine, 16, 4, NULL));
        for (size_t i = 0; nav->page.deferred_image_targets != NULL
                           && i < nav->page.deferred_image_count; i++)
            retried |= nav->page.deferred_image_targets[i].node == hero
                && nav->page.deferred_image_targets[i].retry_count == 1;
    }
    for (unsigned turn = 0; turn < 8; turn++)
        CHECK(browser_engine_advance_runtime(engine, 16, 4, NULL));
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "const hero=e=>e.startsWith('hero:');globalThis.pocSummary="
        "log.filter(hero).join(',')+'|'+log.filter(e=>!hero(e)).sort()"
        ".join(',')+'|'+document.getElementById('hero').complete",
        "<deferred-image-retry>", &nav->page.script_result));
    static const char expected[] =
        "hero:error:true,hero:load:true|last:load:true,tail:load:true|true";
    /* The recovered hero no longer holds a failure record (one of the
       bounded list's slots). */
    bool recovered = true;
    for (size_t i = 0; i < nav->page.images.failure_count; i++)
        recovered = recovered && nav->page.images.failures[i].node != hero;
    bool ok = retried && !nav->page.image_continuation_pending
        && image_resource_available(images_find_node(&nav->page.images, hero))
        && recovered
        && strcmp(nav->page.script_result.summary, expected) == 0;
    if (!ok)
        fprintf(stderr, "deferred-image-retry retried=%d pending=%d "
                "recovered=%d failures=%zu summary=\"%s\" want \"%s\"\n",
                retried, nav->page.image_continuation_pending, recovered,
                nav->page.images.failure_count,
                nav->page.script_result.summary, expected);
    fetch_trace_end();
    CHECK(browser_engine_shutdown(engine) && ok);
    browser_engine_destroy(engine);
    return 0;
}

static int test_deferred_image_relayout_requests_repaint(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.session_cache_limit = 256u * 1024u;
    config.maximum_document_bytes = 64u * 1024u;
    config.tile_capacity = 2;
    config.progressive_first_paint = false;
    config.resources.enabled = true;
    config.javascript.enabled = false;
    config.javascript.document_scripts_enabled = false;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    static const char page[] =
        "<!doctype html><style>html,body{margin:0;background:#000}"
        "img{display:block;width:24px;height:24px}</style><body>"
        "<a href=/first><img loading=lazy src=/hero.svg>First</a>"
        "<a href=/second><img loading=lazy src=/tail.svg>Second</a>";
    CHECK(engine != NULL);
    static const char blank[] =
        "<!doctype html><style>html,body{margin:0;background:#000}</style>";
    CHECK(browser_engine_commit_html(
              engine, "https://blank.test/", blank,
              sizeof(blank) - 1u, true)
          && browser_engine_render_frame(engine, NULL));
    size_t pixels = 0;
    const uint16_t *frame = browser_engine_framebuffer(engine, &pixels);
    uint64_t placeholder = frame_checksum(frame, pixels);

    bool trace_ready = fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR
            "/fixtures/http-deferred-document-images",
        error, sizeof(error));
    NavigationSession *navigation = browser_engine_navigation(engine);
    uint64_t generation = trace_ready ? navigation_begin(navigation) : 0;
    bool committed = trace_ready && navigation_commit_static_html(
        navigation, generation, "https://deferred-images.test/page", page,
        sizeof(page) - 1u, config.device.navigation_viewport_width,
        NULL, NULL, true);
    if (!trace_ready || !committed
        || browser_engine_navigation(engine)->page.images.stats.loaded != 0u
        || browser_engine_navigation(engine)->page.deferred_image_count
               != 2u) {
        fprintf(stderr,
                "deferred setup trace=%d committed=%d loaded=%zu "
                "deferred=%zu error=\"%s\"\n",
                trace_ready, committed,
                browser_engine_navigation(engine)->page.images.stats.loaded,
                browser_engine_navigation(engine)->page.deferred_image_count,
                browser_engine_last_error(engine));
    }
    bool initial_rendered = browser_engine_render_frame(engine, NULL);
    bool initial_focused = browser_engine_focus_move(engine, true);
    if (!initial_rendered || !initial_focused) {
        fprintf(stderr,
                "deferred focus setup rendered=%d focused=%d links=%zu "
                "controls=%zu\n",
                initial_rendered, initial_focused,
                browser_engine_navigation(engine)->page.layout.link_count,
                browser_engine_navigation(engine)->page.layout.control_count);
    }
    CHECK(trace_ready && committed
          && browser_engine_navigation(engine)->page.images.stats.loaded == 0u
          && browser_engine_navigation(engine)->page.deferred_image_count
                 == 2u
          && initial_rendered && initial_focused);
    size_t visual_changes = 0;
    bool input_during_relayout = false;
    for (size_t pumps = 0; pumps < 16u; pumps++) {
        bool visual_changed = false;
        bool pending = browser_engine_run_deferred_image_work(
            engine, &visual_changed);
        if (visual_changed) {
            visual_changes++;
            CHECK(browser_engine_render_frame(engine, NULL));
            if (!input_during_relayout) {
                ControllerAction during_load = {0};
                CHECK(browser_engine_focus_direction(
                          engine, CONTROLLER_FOCUS_DOWN)
                      && browser_engine_activate(engine, &during_load)
                      && during_load.type == CONTROLLER_ACTION_NAVIGATE
                      && strcmp(during_load.url,
                                "https://deferred-images.test/second") == 0
                      && browser_engine_focus_direction(
                             engine, CONTROLLER_FOCUS_UP));
                input_during_relayout = true;
            }
        }
        if (!pending) break;
    }
    frame = browser_engine_framebuffer(engine, &pixels);
    uint64_t painted = frame == NULL ? 0 : frame_checksum(frame, pixels);
    if (visual_changes != 1u
        || browser_engine_navigation(engine)->page.images.stats.loaded != 2u
        || painted == placeholder) {
        fprintf(stderr,
                "deferred repaint changes=%zu loaded=%zu "
                "placeholder=%llx painted=%llx relayouts=%zu/%zu "
                "background=%zu/%zu\n",
                visual_changes,
                browser_engine_navigation(engine)->page.images.stats.loaded,
                (unsigned long long) placeholder,
                (unsigned long long) painted,
                browser_engine_navigation(engine)->performance.fast_relayouts,
                browser_engine_navigation(engine)->performance.full_relayouts,
                browser_engine_navigation(engine)->performance
                    .background_images_loaded,
                browser_engine_navigation(engine)->performance
                    .background_image_relayouts);
    }
    CHECK(visual_changes == 1u
          && input_during_relayout
          && browser_engine_navigation(engine)->page.images.stats.loaded
                 == 2u
          && painted != placeholder);
    const TileCache *deferred_render =
        browser_engine_render_metrics_view(engine);
    CHECK(deferred_render != NULL
          && deferred_render->frames_rendered >= visual_changes + 1u);
    ControllerAction focus_action = {0};
    CHECK(browser_engine_activate(engine, &focus_action)
          && focus_action.type == CONTROLLER_ACTION_NAVIGATE
          && strcmp(focus_action.url,
                    "https://deferred-images.test/first") == 0);
    fetch_trace_end();
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

static lxb_dom_node_t *actionable_find_id(PocDocument *document,
                                          const char *identifier)
{
    if (document == NULL || document->html == NULL || identifier == NULL)
        return NULL;
    lxb_dom_node_t *root = lxb_dom_interface_node(document->html);
    lxb_dom_node_t *node = root;
    size_t identifier_length = strlen(identifier);
    size_t visited = 0;
    while (node != NULL && visited++ < 65536u) {
        size_t length = 0;
        const char *value = document_attribute(node, "id", &length);
        if (value != NULL && length == identifier_length
            && memcmp(value, identifier, length) == 0) return node;
        if (node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        while (node != NULL && node != root && node->next == NULL)
            node = node->parent;
        node = node == NULL || node == root ? NULL : node->next;
    }
    return NULL;
}

static bool actionable_has_attribute(lxb_dom_node_t *node,
                                      const char *name)
{
    size_t ignored = 0;
    return document_attribute(node, name, &ignored) != NULL;
}

static int test_same_document_and_script_free_defaults_on_clock(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    /* This fixture checks recovery from deliberately endless handlers, not
       a 20 ms deadline. Leave setup enough room under ASan/UBSan too: the
       old wrapper implementation also times out during its inline script. */
    config.javascript.runtime_timeout_ms = 200u;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);

    static const char fragment_page[] =
        "<!doctype html><title>Fragments</title>"
        "<base id=base href='/page'><style>"
        "body{margin:0}a,input{display:block;height:24px}.space{height:700px}"
        "#target{display:block;height:0}</style>"
        "<body data-tilefinch-reader-kind=article>"
        "<a id=jump href='#target'>Jump</a>"
        "<a id=named-jump href='#legacy'>Named</a>"
        "<a id=failed-link href='#other' "
        "onclick='event.preventDefault();while(true){}'>Failed link</a>"
        "<form action=/submitted "
        "onsubmit='event.preventDefault();while(true){}'>"
        "<button id=failed-submit>Submit</button></form>"
        "<a id=void href='javascript:void(0)' "
        "onclick=\"document.body.setAttribute('data-void','yes')\">Void</a>"
        "<a id=cancel href='#other' onclick=\"event.preventDefault()\">Cancel</a>"
        "<a id=same href='https://actions.test/page#target'>Same</a>"
        "<input id=partial type=checkbox "
        "onclick=\"event.preventDefault();while(true){}\">"
        "<input id=getter-partial type=checkbox>"
        "<form id=getter-form action=/getter-submitted>"
        "<button id=getter-submit>Getter submit</button></form>"
        "<form id=realm-form><input id=realm-check type=checkbox checked>"
        "<button id=realm-reset type=reset>Reset realm control</button></form>"
        "<div class=space></div><a id=target></a>"
        "<a name=legacy style='display:none'></a>"
        "<div class=space></div>"
        "<div class=space></div><div id=other>Other</div>"
        "<a id=base-jump href='#base-target'>Change base</a>"
        "<a id=base-relative href='next'>Relative after hash</a>"
        "<div id=base-target>Base target</div>"
        "<script>globalThis.hashCount=0;globalThis.popCount=0;"
        "addEventListener('hashchange',()=>{hashCount++;"
        "if(location.hash==='#base-target')"
        "document.getElementById('base').setAttribute('href','/mutated/');});"
        "addEventListener('popstate',()=>popCount++);"
        "const getterInput=document.getElementById('getter-partial');"
        "getterInput.addEventListener('tilefinch-keepalive',()=>{});"
        "__tilefinchTestBrowserPatch(getterInput,'hasAttribute',function(){"
        "document.body.setAttribute("
        "'data-getter-ran','yes');while(true){}});"
        "const getterForm=document.getElementById('getter-form');"
        "getterForm.addEventListener('tilefinch-keepalive',()=>{});"
        "__tilefinchTestBrowserPatch(getterForm,'querySelectorAll',function(){"
        "this.setAttribute('data-check-ran','yes');"
        "throw new Error('hostile control enumeration');});</script>"
        "<main id=native-reader data-tilefinch-reader-root=article>"
        "<a name=tilefinch-extracted-legacy>Legacy anchor</a></main>";
    /* The page makes one input's hasAttribute and one form's
       control enumeration hostile through the test seam
       (__tilefinchTestBrowserPatch): a page's own function on an element
       does not stand in for the member the browser reads. */
    bool fragment_committed = browser_engine_commit_html(
        engine, "https://actions.test/page", fragment_page,
        sizeof(fragment_page) - 1u, true);
    if (!fragment_committed)
        fprintf(stderr, "fragment setup failed: %s\n",
                browser_engine_last_error(engine));
    CHECK(fragment_committed);
    NavigationSession *navigation = browser_engine_navigation(engine);
    PocDocument *document = &navigation->page.document;
    lxb_dom_node_t *jump = actionable_find_id(document, "jump");
    lxb_dom_node_t *named_jump = actionable_find_id(document, "named-jump");
    lxb_dom_node_t *failed_link = actionable_find_id(document, "failed-link");
    lxb_dom_node_t *failed_submit = actionable_find_id(
        document, "failed-submit");
    lxb_dom_node_t *target = actionable_find_id(document, "target");
    lxb_dom_node_t *void_link = actionable_find_id(document, "void");
    lxb_dom_node_t *cancel = actionable_find_id(document, "cancel");
    lxb_dom_node_t *same = actionable_find_id(document, "same");
    lxb_dom_node_t *partial = actionable_find_id(document, "partial");
    lxb_dom_node_t *getter_partial = actionable_find_id(
        document, "getter-partial");
    lxb_dom_node_t *getter_form = actionable_find_id(document, "getter-form");
    lxb_dom_node_t *getter_submit = actionable_find_id(
        document, "getter-submit");
    lxb_dom_node_t *base_jump = actionable_find_id(document, "base-jump");
    lxb_dom_node_t *base_relative = actionable_find_id(
        document, "base-relative");
    lxb_dom_node_t *realm_check = actionable_find_id(document, "realm-check");
    lxb_dom_node_t *realm_reset = actionable_find_id(document, "realm-reset");
    lxb_dom_node_t *reader_root = actionable_find_id(
        document, "native-reader");
    /* This lifecycle fixture predates the extractor tests and constructs its
       tiny presentation root inline. Explicitly retain that exact node as the
       native provenance seam; an unretained authored look-alike is covered by
       the separate Basic/Reader spoof regression. */
    navigation->page.reader_root = reader_root;
    navigation->page.reader_root_kind = READER_PAGE_ARTICLE;
    navigation->page.reader_root_handle =
        script_runtime_node_weak_handle(
            navigation->page.runtime, reader_root);
    const LayoutNodeBox *target_box = layout_box_for_node(
        &navigation->page.layout, target);
    CHECK(jump != NULL && named_jump != NULL && failed_link != NULL
          && failed_submit != NULL && getter_partial != NULL
          && getter_form != NULL && getter_submit != NULL
          && base_jump != NULL && base_relative != NULL && realm_check != NULL
          && realm_reset != NULL
          && reader_root != NULL
          && navigation->page.reader_root_handle != 0
          && target_box != NULL && target_box->height == 0
          && target_box->y > profile.framebuffer_height);
    size_t loads_before = navigation->loads_started;
    uint64_t generation_before = navigation->generation;
    ControllerAction action = {0};
    CHECK(browser_engine_focus_node(engine, jump)
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_CONTROL
          && action.activation_outcome == CONTROLLER_ACTIVATION_DELIVERED
          && navigation->history_count == 2u
          && strcmp(navigation_current(navigation)->url,
                    "https://actions.test/page#target") == 0
          && navigation_current(navigation)->scroll_y > 0
          && navigation->loads_started == loads_before
          && navigation->generation == generation_before
          && !browser_engine_navigation_pending(engine));
    int target_scroll = navigation_current(navigation)->scroll_y;

    /* A link to the fragment the page is already at scrolls to it again,
       with no entry and no request. Without a fragment, the page's own
       address is a reload. */
    CHECK(same != NULL && navigation_set_scroll(navigation, 0)
          && browser_engine_focus_node(engine, same)
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_CONTROL
          && navigation->history_count == 2u
          && navigation->loads_started == loads_before
          && navigation_current(navigation)->scroll_y == target_scroll);
    CHECK(navigation_url_is_same_document(
        navigation, "HTTPS://ACTIONS.TEST:443/a/../page#target"));
    CHECK(!navigation_url_is_same_document(
        navigation, "https://actions.test/page"));

    /* History restoration is immediate and request-free in both the
       cooperative begin API and the synchronous chrome API. */
    bool history_back = browser_engine_begin_navigation_history(
        engine, false, 1024u, 1000);
    CHECK(history_back
          && browser_engine_navigation_status(engine)
                 == BROWSER_NAVIGATION_JOB_SUCCEEDED
          && strcmp(navigation_current(navigation)->url,
                    "https://actions.test/page") == 0
          && navigation_current(navigation)->scroll_y == 0
          && navigation->loads_started == loads_before);
    bool history_forward = browser_engine_history_move(engine, true);
    if (!history_forward
        || strcmp(navigation_current(navigation)->url,
                  "https://actions.test/page#target") != 0
        || navigation_current(navigation)->scroll_y != target_scroll
        || navigation->loads_started != loads_before) {
        fprintf(stderr,
                "same-document forward=%d url=%s scroll=%d/%d loads=%zu/%zu "
                "error=%s\n", history_forward,
                navigation_current(navigation)->url,
                navigation_current(navigation)->scroll_y, target_scroll,
                navigation->loads_started, loads_before,
                browser_engine_last_error(engine));
    }
    CHECK(history_forward
          && strcmp(navigation_current(navigation)->url,
                    "https://actions.test/page#target") == 0
          && navigation_current(navigation)->scroll_y == target_scroll
          && navigation->loads_started == loads_before);

    CHECK(void_link != NULL && browser_engine_focus_node(engine, void_link)
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_CONTROL
          && action.activation_outcome == CONTROLLER_ACTIVATION_DELIVERED
          && actionable_has_attribute(
                 document_body_node(document), "data-void")
          && navigation->history_count == 2u
          && navigation->loads_started == loads_before);
    CHECK(cancel != NULL && browser_engine_focus_node(engine, cancel)
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_NONE
          && action.activation_outcome == CONTROLLER_ACTIVATION_CANCELLED
          && strcmp(navigation_current(navigation)->url,
                    "https://actions.test/page#target") == 0
          && navigation->history_count == 2u
          && navigation->loads_started == loads_before);
    bool events_probed = script_runtime_evaluate_diagnostic(
        navigation->page.runtime,
        "globalThis.pocSummary=hashCount+':'+popCount+':'"
        "+location.hash+':'+history.length",
        "<fragment-events>", &navigation->page.script_result);
    if (!events_probed
        || strcmp(navigation->page.script_result.summary,
                  "3:4:#target:2") != 0) {
        fprintf(stderr, "fragment events probe=%d summary=%s error=%s\n",
                events_probed, navigation->page.script_result.summary,
                navigation->page.script_result.error);
    }
    CHECK(events_probed
          && strcmp(navigation->page.script_result.summary,
                    "3:4:#target:2") == 0);
    /* Extracted trees prefix both id and legacy name targets, never the
       authored fragment exposed in location/history. The hidden raw anchor
       must not win, and committing the named target remains request-free. */
    CHECK(browser_engine_focus_node(engine, named_jump)
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_CONTROL
          && strcmp(navigation_current(navigation)->url,
                    "https://actions.test/page#legacy") == 0
          && navigation_current(navigation)->scroll_y > target_scroll
          && navigation->loads_started == loads_before
          && navigation->generation == generation_before);

    /* Relative action resolution must observe a <base> mutation made by the
       just-dispatched hashchange listener. Run this while the realm is still
       healthy, before the deliberate watchdog failures below. */
    bool base_jump_focused = browser_engine_focus_node(engine, base_jump);
    bool base_jump_activated = base_jump_focused
        && browser_engine_activate(engine, &action);
    bool base_mutated = strcmp(navigation->page.resource_base_url,
                               "https://actions.test/mutated/") == 0;
    bool base_relative_focused = base_jump_activated
        && browser_engine_focus_node(engine, base_relative);
    bool base_relative_activated = base_relative_focused
        && browser_engine_activate(engine, &action);
    if (!base_jump_focused || !base_jump_activated
        || action.type != CONTROLLER_ACTION_NAVIGATE || !base_mutated
        || !base_relative_focused || !base_relative_activated
        || strcmp(action.url, "https://actions.test/mutated/next") != 0) {
        fprintf(stderr,
                "base activation jump-focus=%d jump-activate=%d mutated=%d "
                "relative-focus=%d relative-activate=%d type=%d url=%s "
                "current=%s base=%s outcome=%d error=%s\n",
                base_jump_focused, base_jump_activated, base_mutated,
                base_relative_focused, base_relative_activated,
                (int) action.type, action.url,
                navigation_current(navigation)->url,
                navigation->page.resource_base_url,
                (int) action.activation_outcome,
                navigation->page.script_result.error);
    }
    CHECK(base_jump_focused && base_jump_activated && base_mutated
          && base_relative_focused && base_relative_activated
          && action.type == CONTROLLER_ACTION_NAVIGATE
          && strcmp(action.url,
                    "https://actions.test/mutated/next") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              navigation->page.runtime,
              "globalThis.pocSummary=document.baseURI",
              "<post-hash-base>", &navigation->page.script_result)
          && strcmp(navigation->page.script_result.summary,
                    navigation->page.resource_base_url) == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              navigation->page.runtime,
              "document.getElementById('base').setAttribute('href',"
              "'/before-restore/');globalThis.pocSummary=document.baseURI",
              "<pre-history-base>", &navigation->page.script_result)
          && browser_engine_history_move(engine, false)
          && strcmp(navigation->page.resource_base_url,
                    "https://actions.test/before-restore/") == 0
          && browser_engine_history_move(engine, true)
          && strcmp(navigation->page.resource_base_url,
                    "https://actions.test/mutated/") == 0);

    /* Entering the trusted dispatcher is an authoritative native fact. A
       hostile property getter/control enumeration can run before the JS
       event and handler counters advance; neither path may be mistaken for
       a pre-dispatch refusal and replay its native default. Run these before
       the deliberate watchdog failures below so each hostile boundary is
       independently attributed. */
    /* The press enters the dispatcher four times: Enter's keydown and
       keypress (one entry, controller_dispatch_enter_phase's phase 7), the
       click, the submit, and Enter's keyup. */
    CHECK(browser_engine_focus_node(engine, getter_submit));
    size_t dispatches_before =
        navigation->page.script_result.event_dispatches_entered;
    size_t events_before = navigation->page.script_result.events_dispatched;
    bool check_activated = browser_engine_activate(engine, &action);
    if (!check_activated || action.type != CONTROLLER_ACTION_NONE
        || action.activation_outcome != CONTROLLER_ACTIVATION_RUNTIME_FAILED
        || action.url[0] != '\0'
        || navigation->page.script_result.event_dispatches_entered
               != dispatches_before + 4u
        || !navigation->page.script_result.event_dispatch_entered
        || navigation->page.script_result.events_dispatched <= events_before
        || !actionable_has_attribute(getter_form, "data-check-ran")) {
        fprintf(stderr,
                "control enumeration activation=%d type=%d outcome=%d url=%s "
                "entered=%zu/%zu event-entered=%d events=%zu/%zu ran=%d "
                "error=%s\n",
                check_activated, (int) action.type,
                (int) action.activation_outcome, action.url,
                navigation->page.script_result.event_dispatches_entered,
                dispatches_before,
                navigation->page.script_result.event_dispatch_entered,
                navigation->page.script_result.events_dispatched,
                events_before,
                actionable_has_attribute(getter_form, "data-check-ran"),
                navigation->page.script_result.error);
    }
    CHECK(check_activated
          && action.type == CONTROLLER_ACTION_NONE
          && action.activation_outcome
                 == CONTROLLER_ACTIVATION_RUNTIME_FAILED
          && action.url[0] == '\0'
          && navigation->page.script_result.event_dispatches_entered
                 == dispatches_before + 4u
          && navigation->page.script_result.event_dispatch_entered
          && navigation->page.script_result.events_dispatched > events_before
          && actionable_has_attribute(getter_form, "data-check-ran"));

    CHECK(browser_engine_focus_node(engine, getter_partial));
    dispatches_before =
        navigation->page.script_result.event_dispatches_entered;
    events_before = navigation->page.script_result.events_dispatched;
    bool getter_activated = browser_engine_activate(engine, &action);
    if (!getter_activated || action.type != CONTROLLER_ACTION_NONE
        || action.activation_outcome != CONTROLLER_ACTIVATION_RUNTIME_FAILED
        || navigation->page.script_result.event_dispatches_entered
               != dispatches_before + 1u
        || !navigation->page.script_result.event_dispatch_entered
        || navigation->page.script_result.events_dispatched != events_before
        || !actionable_has_attribute(
               document_body_node(document), "data-getter-ran")
        || document_control_checked(getter_partial)) {
        fprintf(stderr,
                "getter activation activate=%d type=%d outcome=%d "
                "entered=%zu/%zu events=%zu/%zu ran=%d checked=%d error=%s\n",
                getter_activated, (int) action.type,
                (int) action.activation_outcome,
                navigation->page.script_result.event_dispatches_entered,
                dispatches_before,
                navigation->page.script_result.events_dispatched,
                events_before,
                actionable_has_attribute(
                    document_body_node(document), "data-getter-ran"),
                document_control_checked(getter_partial),
                navigation->page.script_result.error);
    }
    CHECK(getter_activated && action.type == CONTROLLER_ACTION_NONE
          && action.activation_outcome
                 == CONTROLLER_ACTIVATION_RUNTIME_FAILED
          && navigation->page.script_result.event_dispatches_entered
                 == dispatches_before + 1u
          && navigation->page.script_result.event_dispatch_entered
          && navigation->page.script_result.events_dispatched == events_before
          && actionable_has_attribute(
                 document_body_node(document), "data-getter-ran")
          && !document_control_checked(getter_partial));

    CHECK(browser_engine_focus_node(engine, failed_link)
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_NONE
          && action.activation_outcome
                 == CONTROLLER_ACTIVATION_RUNTIME_FAILED
          && strcmp(navigation_current(navigation)->url,
                    "https://actions.test/page#base-target") == 0
          && navigation->loads_started == loads_before);
    CHECK(browser_engine_focus_node(engine, failed_submit)
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_NONE
          && action.activation_outcome
                 == CONTROLLER_ACTIVATION_RUNTIME_FAILED
          && action.url[0] == '\0'
          && navigation->loads_started == loads_before);
    /* A failure after click delivery is not permission to replay a native
       default. The bootstrap already toggled this checkbox once; a second
       fallback toggle would silently undo it. */
    bool partial_focused = partial != NULL
        && browser_engine_focus_node(engine, partial);
    bool partial_activated = partial_focused
        && browser_engine_activate(engine, &action);
    if (!partial_activated || action.type != CONTROLLER_ACTION_NONE
        || action.activation_outcome != CONTROLLER_ACTIVATION_RUNTIME_FAILED
        || document_control_checked(partial)) {
        fprintf(stderr,
                "partial activation focus=%d activate=%d type=%d outcome=%d "
                "checked=%d result=%d events=%zu error=%s\n",
                partial_focused, partial_activated, (int) action.type,
                (int) action.activation_outcome,
                document_control_checked(partial),
                navigation->page.script_result.success,
                navigation->page.script_result.events_dispatched,
                navigation->page.script_result.error);
    }
    CHECK(partial_activated
          && action.type == CONTROLLER_ACTION_NONE
          && action.activation_outcome
                 == CONTROLLER_ACTIVATION_RUNTIME_FAILED
          && !document_control_checked(partial));

    /* Native history/bridge publication is authoritative even when the URL
       strings for the advisory JS callback cannot be allocated. The next
       Location property read must lazily reconcile every component rather
       than exposing the old href/hash split. */
    char previous_runtime_url[NAVIGATION_URL_LIMIT];
    CHECK(script_runtime_copy_document_url(
        navigation->page.runtime, previous_runtime_url,
        sizeof(previous_runtime_url)));
    static const char oom_url[] =
        "https://actions.test/reconciled/path?oom=1#current";
    /* Refuse the JS string allocation itself, not a single backing growth
       the engine may legitimately recover by dropping its dead spare. */
    JS_TestRefuseAllocation(1);
    bool callback_committed = script_runtime_commit_same_document(
        navigation->page.runtime, oom_url, previous_runtime_url,
        &navigation->page.script_result);
    bool refusal_delivered = !JS_TestRefusalPending();
    JS_TestRefuseAllocation(0);
    CHECK(refusal_delivered && !callback_committed
          && script_runtime_evaluate_diagnostic(
                 navigation->page.runtime,
                 "globalThis.pocSummary=[location.href,location.protocol,"
                 "location.host,location.pathname,location.search,"
                 "location.hash].join('|')",
                 "<same-document-location-reconcile>",
                 &navigation->page.script_result)
          && strcmp(navigation->page.script_result.summary,
                    "https://actions.test/reconciled/path?oom=1#current|"
                    "https:|actions.test|/reconciled/path|?oom=1|#current")
                 == 0
          && script_runtime_commit_same_document(
                 navigation->page.runtime, previous_runtime_url, oom_url,
                 &navigation->page.script_result));

    /* A parser-circuit teardown can retire the author realm while retaining
       its already-mutated DOM. A later script-free Reset still sees the
       original authored attribute, not the retained live checkedness. */
    CHECK(script_runtime_evaluate_diagnostic(
              navigation->page.runtime,
              "document.getElementById('realm-check').checked=false;"
              "globalThis.pocSummary='realm-mutated'",
              "<checked-default-before-realm-teardown>",
              &navigation->page.script_result)
          && !document_control_checked(realm_check)
          && actionable_has_attribute(realm_check, "checked")
          && browser_engine_set_javascript_enabled(engine, false)
          && navigation->page.runtime == NULL
          && browser_engine_focus_node(engine, realm_reset)
          && browser_engine_activate(engine, &action)
          && action.activation_outcome
                 == CONTROLLER_ACTIVATION_RUNTIME_UNAVAILABLE
          && document_control_checked(realm_check));

    /* With no author realm, the controller supplies the bounded HTML
       defaults itself. These actions remain useful on script-free/fallback
       pages rather than becoming inert controls. */
    static const char controls_page[] =
        "<!doctype html><title>Controls</title><style>"
        "label,input,select,button,summary{display:block;height:24px}</style>"
        "<body><form id=form action=/find>"
        "<input id=check type=checkbox name=check>"
        "<input id=fault-check type=checkbox>"
        "<input id=old-radio type=radio name=pick checked>"
        "<label id=radio-label for=radio>Pick new</label>"
        "<input id=radio type=radio name=pick value=new>"
        "<input id=range type=range min=0 max=4 step=2 value=0>"
        "<input id=range-default type=range>"
        "<select id=select name=choice><option selected value=a>A</option>"
        "<option id=second value=b>B</option></select>"
        "<select id=select-default><option id=default-first>First</option>"
        "<option id=default-second>Second</option></select>"
        "<input id=query name=q value=psp>"
        "<textarea id=notes name=notes>authored</textarea>"
        "<button id=submit>Go</button>"
        "<button id=reset type=reset>Reset</button></form>"
        "<input id=orphan-fault type=checkbox>"
        "<input id=orphan-range type=range value=0 min=0 max=4 step=2>"
        "<details id=details><summary id=summary>More</summary>Text</details>";
    CHECK(browser_engine_commit_html(
        engine, "https://actions.test/controls", controls_page,
        sizeof(controls_page) - 1u, true));
    navigation = browser_engine_navigation(engine);
    document = &navigation->page.document;
    CHECK(navigation->page.runtime == NULL);
    lxb_dom_node_t *check = actionable_find_id(document, "check");
    lxb_dom_node_t *old_radio = actionable_find_id(document, "old-radio");
    lxb_dom_node_t *fault_check = actionable_find_id(document, "fault-check");
    lxb_dom_node_t *orphan_fault = actionable_find_id(
        document, "orphan-fault");
    lxb_dom_node_t *orphan_range = actionable_find_id(
        document, "orphan-range");
    lxb_dom_node_t *radio_label = actionable_find_id(document, "radio-label");
    lxb_dom_node_t *radio = actionable_find_id(document, "radio");
    lxb_dom_node_t *range = actionable_find_id(document, "range");
    lxb_dom_node_t *range_default = actionable_find_id(
        document, "range-default");
    lxb_dom_node_t *select = actionable_find_id(document, "select");
    lxb_dom_node_t *second = actionable_find_id(document, "second");
    lxb_dom_node_t *select_default = actionable_find_id(
        document, "select-default");
    lxb_dom_node_t *default_second = actionable_find_id(
        document, "default-second");
    lxb_dom_node_t *query = actionable_find_id(document, "query");
    lxb_dom_node_t *notes = actionable_find_id(document, "notes");
    lxb_dom_node_t *reset = actionable_find_id(document, "reset");
    lxb_dom_node_t *summary = actionable_find_id(document, "summary");
    lxb_dom_node_t *details = actionable_find_id(document, "details");
    lxb_dom_node_t *submit = actionable_find_id(document, "submit");
    lxb_dom_node_t *form = actionable_find_id(document, "form");
    CHECK(check != NULL && fault_check != NULL && orphan_fault != NULL
          && orphan_range != NULL && old_radio != NULL
          && radio_label != NULL
          && radio != NULL && range != NULL && range_default != NULL
          && select != NULL && second != NULL && select_default != NULL
          && default_second != NULL && reset != NULL && summary != NULL
          && details != NULL && submit != NULL && form != NULL
          && query != NULL && notes != NULL);
    CHECK(browser_engine_focus_node(engine, check)
          && browser_engine_activate(engine, &action)
          && action.activation_outcome
                 == CONTROLLER_ACTIVATION_RUNTIME_UNAVAILABLE
          && document_control_checked(check)
          && !actionable_has_attribute(check, "checked")
          && browser_engine_focus_node(engine, radio_label)
          && browser_engine_activate(engine, &action)
          && document_control_checked(radio)
          && !document_control_checked(old_radio)
          && actionable_has_attribute(old_radio, "checked")
          && !actionable_has_attribute(radio, "checked")
          && browser_engine_focus_node(engine, summary)
          && browser_engine_activate(engine, &action)
          && actionable_has_attribute(details, "open")
          && browser_engine_focus_node(engine, select)
          && browser_engine_activate(engine, &action)
          && actionable_has_attribute(second,
                                      "data-tilefinch-option-selected")
          && browser_engine_focus_node(engine, select_default)
          && browser_engine_activate(engine, &action)
          && actionable_has_attribute(
                 default_second, "data-tilefinch-option-selected")
          && browser_engine_focus_node(engine, range)
          && browser_engine_activate(engine, &action));
    size_t value_length = 0;
    const char *value = document_control_value(range, &value_length);
    CHECK(value != NULL && value_length == 1u && value[0] == '2');
    CHECK(browser_engine_focus_node(engine, range_default)
          && browser_engine_activate(engine, &action));
    value = document_control_value(range_default, &value_length);
    CHECK(value != NULL && value_length == 2u
          && memcmp(value, "51", 2u) == 0);
    /* Native default mutation plus refresh/relayout is transactional under
       bounded page-allocation failures. Prime the retained live state, then
       sweep enough allocation boundaries to exercise both admission and
       relayout rollback without leaving the checkbox half-toggled. */
    CHECK(browser_engine_focus_node(engine, fault_check)
          && browser_engine_activate(engine, &action)
          && browser_engine_activate(engine, &action)
          && !document_control_checked(fault_check));
    CHECK(browser_engine_focus_node(engine, fault_check));
    bool fault_checked_before = document_control_checked(fault_check);
    size_t fault_owned_before = navigation->budget->current;
    size_t fault_states_before = document->control_state_count;
    budget_inject_failure_after(navigation->budget, 1u);
    bool fault_accepted = controller_activate(
        browser_engine_controller(engine), &action);
    budget_clear_failure_injection(navigation->budget);
    CHECK(!fault_accepted
          && document_control_checked(fault_check)
                 == fault_checked_before
          && navigation->budget->current == fault_owned_before
          && document->control_state_count == fault_states_before);
    CHECK(browser_engine_focus_node(engine, orphan_fault));
    fault_owned_before = navigation->budget->current;
    fault_states_before = document->control_state_count;
    budget_inject_failure_after(navigation->budget, 1u);
    CHECK(!browser_engine_activate(engine, &action));
    budget_clear_failure_injection(navigation->budget);
    CHECK(!document_control_checked(orphan_fault)
          && navigation->budget->current == fault_owned_before
          && document->control_state_count == fault_states_before);
    size_t range_owned_before = 0;
    size_t range_states_before = 0;
    CHECK(browser_engine_focus_node(engine, orphan_range));
    range_owned_before = navigation->budget->current;
    range_states_before = document->control_state_count;
    budget_inject_failure_after(navigation->budget, 3u);
    CHECK(!browser_engine_activate(engine, &action));
    budget_clear_failure_injection(navigation->budget);
    value = document_control_value(orphan_range, &value_length);
    CHECK(value == NULL
          && navigation->budget->current == range_owned_before
          && document->control_state_count == range_states_before);
    CHECK(browser_engine_focus_node(engine, range));
    range_owned_before = navigation->budget->current;
    range_states_before = document->control_state_count;
    budget_inject_failure_after(navigation->budget, 1u);
    CHECK(!browser_engine_activate(engine, &action));
    budget_clear_failure_injection(navigation->budget);
    value = document_control_value(range, &value_length);
    CHECK(value != NULL && value_length == 1u && value[0] == '2'
          && navigation->budget->current == range_owned_before
          && document->control_state_count == range_states_before);
    CHECK(browser_engine_focus_node(engine, query));
    size_t edit_owned_before = navigation->budget->current;
    budget_inject_failure_after(navigation->budget, 0u);
    CHECK(!browser_engine_replace_text(
        engine, "not-applied", sizeof("not-applied") - 1u));
    budget_clear_failure_injection(navigation->budget);
    value = document_control_value(query, &value_length);
    CHECK(value == NULL
          && navigation->budget->current == edit_owned_before);
    CHECK(browser_engine_replace_text(
              engine, "edited", sizeof("edited") - 1u)
          && browser_engine_focus_node(engine, notes)
          && browser_engine_replace_text(
              engine, "changed", sizeof("changed") - 1u));
    /* A failed edit after the larger live-value allocation has landed must
       restore both the prior bytes and the exact Budget charge. Keeping the
       larger allocation for the six-byte value would make repeated failed
       edits consume page budget even though no visible edit committed. */
    CHECK(browser_engine_focus_node(engine, query));
    edit_owned_before = navigation->budget->current;
    char oversized_edit[512];
    memset(oversized_edit, 'x', sizeof(oversized_edit));
    budget_inject_failure_after(navigation->budget, 4u);
    CHECK(!browser_engine_replace_text(
        engine, oversized_edit, sizeof(oversized_edit)));
    budget_clear_failure_injection(navigation->budget);
    value = document_control_value(query, &value_length);
    CHECK(value != NULL && value_length == sizeof("edited") - 1u
          && memcmp(value, "edited", value_length) == 0
          && navigation->budget->current == edit_owned_before);
    CHECK(browser_engine_focus_node(engine, reset));
    size_t reset_owned_before = navigation->budget->current;
    size_t reset_states_before = document->control_state_count;
    budget_inject_failure_after(navigation->budget, 5u);
    CHECK(!browser_engine_activate(engine, &action));
    budget_clear_failure_injection(navigation->budget);
    value = document_control_value(query, &value_length);
    CHECK(document_control_checked(check)
          && document_control_checked(radio)
          && !document_control_checked(old_radio)
          && actionable_has_attribute(
                 second, "data-tilefinch-option-selected")
          && value != NULL && value_length == sizeof("edited") - 1u
          && memcmp(value, "edited", value_length) == 0);
    value = document_control_value(notes, &value_length);
    CHECK(value != NULL && value_length == sizeof("changed") - 1u
          && memcmp(value, "changed", value_length) == 0
          && navigation->budget->current == reset_owned_before
          && document->control_state_count == reset_states_before);
    CHECK(browser_engine_activate(engine, &action)
          && !document_control_checked(check)
          && document_control_checked(old_radio)
          && !document_control_checked(radio)
          && !actionable_has_attribute(
                 second, "data-tilefinch-option-selected"));
    value = document_control_value(range, &value_length);
    CHECK(value != NULL && value_length == 1u && value[0] == '0');
    value = document_control_value(query, &value_length);
    CHECK(value != NULL && value_length == sizeof("psp") - 1u
          && memcmp(value, "psp", value_length) == 0);
    value = document_control_value(notes, &value_length);
    CHECK(value != NULL && value_length == sizeof("authored") - 1u
          && memcmp(value, "authored", value_length) == 0);
    size_t script_free_loads = navigation->loads_started;
    bool submit_focused = browser_engine_focus_node(engine, submit);
    bool submit_activated = submit_focused
        && browser_engine_activate(engine, &action);
    if (!submit_activated || action.type != CONTROLLER_ACTION_FORM_SUBMIT
        || strcmp(action.url,
                  "https://actions.test/find?pick=on&choice=a&q=psp&notes=authored")
               != 0) {
        fprintf(stderr,
                "script-free submit focus=%d activate=%d type=%d outcome=%d "
                "method=%s url=%s body=%s\n", submit_focused,
                submit_activated, (int) action.type,
                (int) action.activation_outcome, action.method, action.url,
                action.body);
    }
    CHECK(submit_activated
          && action.type == CONTROLLER_ACTION_FORM_SUBMIT
          && action.activation_outcome
                 == CONTROLLER_ACTIVATION_RUNTIME_UNAVAILABLE
          && strcmp(action.method, "GET") == 0
          && strcmp(action.url,
                    "https://actions.test/find?pick=on&choice=a&q=psp&notes=authored")
                 == 0
          && navigation->loads_started == script_free_loads);
    ControllerAction poisoned_action;
    memset(&poisoned_action, 0xa5, sizeof(poisoned_action));
    CHECK(controller_build_form_action(
              browser_engine_controller(engine), form, submit, false,
              &poisoned_action)
          && poisoned_action.type == CONTROLLER_ACTION_FORM_SUBMIT
          && poisoned_action.activation_outcome
                 == CONTROLLER_ACTIVATION_NOT_DISPATCHED
          && strcmp(poisoned_action.url,
                    "https://actions.test/find?pick=on&choice=a&q=psp&notes=authored")
                 == 0);

    /* Structural refusal is decided before Reset captures any defaults.
       A hostile oversized form therefore cannot fill the 128-state table or
       retain Budget ownership merely by being reset repeatedly. */
    char oversized_form[4096];
    size_t oversized_length = (size_t) snprintf(
        oversized_form, sizeof(oversized_form),
        "<!doctype html><style>button,input{display:block;height:1px}</style>"
        "<form><button id=overflow-reset type=reset>Reset</button>");
    CHECK(oversized_length < sizeof(oversized_form));
    for (size_t at = 0; at < 129u; at++) {
        int added = snprintf(
            oversized_form + oversized_length,
            sizeof(oversized_form) - oversized_length,
            "<input name=x%zu>", at);
        CHECK(added > 0
              && (size_t) added
                     < sizeof(oversized_form) - oversized_length);
        oversized_length += (size_t) added;
    }
    CHECK(oversized_length + sizeof("</form>") <= sizeof(oversized_form));
    memcpy(oversized_form + oversized_length, "</form>", sizeof("</form>"));
    oversized_length += sizeof("</form>") - 1u;
    CHECK(browser_engine_commit_html(
        engine, "https://actions.test/oversized-reset", oversized_form,
        oversized_length, true));
    navigation = browser_engine_navigation(engine);
    document = &navigation->page.document;
    lxb_dom_node_t *overflow_reset = actionable_find_id(
        document, "overflow-reset");
    CHECK(overflow_reset != NULL
          && browser_engine_focus_node(engine, overflow_reset));
    size_t overflow_owned_before = navigation->budget->current;
    size_t overflow_states_before = document->control_state_count;
    CHECK(!browser_engine_activate(engine, &action)
          && navigation->budget->current == overflow_owned_before
          && document->control_state_count == overflow_states_before);

    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

/* The deliberately endless handlers above end at the 200 ms script
   watchdog, which reads the platform monotonic clock. With the real clock a
   host stall of 200 ms during the page's setup script also ended that
   script ("fragment setup failed: InternalError: interrupted"; reproduced
   by stopping the process for 400 ms at a time, 25 of 30 runs). On the
   CPU-paced clock (tilefinch_test_clocks.h) the watchdog counts only this
   process's CPU time: each endless handler still runs for 200 ms of it,
   and a stall no longer counts against the setup script. */
static int test_same_document_and_script_free_defaults(void)
{
    TestCpuPacedClock clock;
    test_cpu_paced_clock_install(&clock);
    int failed = test_same_document_and_script_free_defaults_on_clock();
    tilefinch_platform_set_services(NULL);
    return failed;
}

/* A handler cancels its submit or click and then fails: here a refused
   allocation it catches, then the watchdog. The refusal is a memory
   refusal the realm survives (kept, navigation_assess_script_memory), so
   navigation reports the event delivered; whether a listener cancelled it
   is unknown and must read as cancelled. Before, the cancel bit was the
   previous event's (the button's uncancelled keydown), and the GET form
   went out with its password in the address, the link was followed. */
static int test_failed_dispatch_in_kept_realm_fails_closed_on_clock(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.javascript.runtime_timeout_ms = 200u;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
#define FAILED_CANCEL_HANDLER \
    "event.preventDefault();try{new ArrayBuffer(64<<20)}catch(e){}" \
    "while(true){}"
    static const char page[] =
        "<!doctype html><title>Sign in</title><body>"
        "<form action=/signed-in onsubmit='" FAILED_CANCEL_HANDLER "'>"
        "<input name=user value=someone>"
        "<input type=password name=pass value=hunter2>"
        "<button id=submit>Sign in</button></form>"
        "<a id=link href=/followed onclick='" FAILED_CANCEL_HANDLER "'>"
        "Link</a><script>globalThis.alive=1</script></body>";
#undef FAILED_CANCEL_HANDLER
    CHECK(browser_engine_commit_html(
        engine, "https://cancel.test/page", page, sizeof(page) - 1u, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    PocDocument *document = &navigation->page.document;
    lxb_dom_node_t *submit = actionable_find_id(document, "submit");
    lxb_dom_node_t *link = actionable_find_id(document, "link");
    CHECK(submit != NULL && link != NULL && navigation->page.runtime != NULL);
    size_t loads_before = navigation->loads_started;
    ControllerAction action = {0};
    bool submitted = browser_engine_focus_node(engine, submit)
        && browser_engine_activate(engine, &action);
    if (action.type != CONTROLLER_ACTION_NONE || action.url[0] != '\0'
        || navigation->page.runtime == NULL)
        fprintf(stderr, "failed submit: activated=%d type=%d outcome=%d "
                "url=%s runtime=%p error=%s\n", submitted, (int) action.type,
                (int) action.activation_outcome, action.url,
                (void *) navigation->page.runtime,
                navigation->page.script_result.error);
    /* The realm was kept, so this was the delivered-but-failed path. */
    CHECK(navigation->page.runtime != NULL
          && script_runtime_allocation_refusals(navigation->page.runtime) != 0
          && action.type == CONTROLLER_ACTION_NONE && action.url[0] == '\0'
          && navigation->loads_started == loads_before);
    memset(&action, 0, sizeof(action));
    bool followed = browser_engine_focus_node(engine, link)
        && browser_engine_activate(engine, &action);
    if (action.type != CONTROLLER_ACTION_NONE || action.url[0] != '\0')
        fprintf(stderr, "failed link: activated=%d type=%d outcome=%d "
                "url=%s\n", followed, (int) action.type,
                (int) action.activation_outcome, action.url);
    CHECK(navigation->page.runtime != NULL
          && action.type == CONTROLLER_ACTION_NONE && action.url[0] == '\0'
          && navigation->loads_started == loads_before);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

static int test_failed_dispatch_in_kept_realm_fails_closed(void)
{
    TestCpuPacedClock clock;
    test_cpu_paced_clock_install(&clock);
    int failed = test_failed_dispatch_in_kept_realm_fails_closed_on_clock();
    tilefinch_platform_set_services(NULL);
    return failed;
}

/* Same-document events run synchronously inside the URL/history bridge.  The
   browser must settle their mutation journal before it resolves fragment or
   history geometry; waiting for the next ordinary runtime tick leaves the
   first painted frame and restored focus/scroll bound to stale boxes. */
static int test_same_document_event_mutations_settle_immediately(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);

    static const char page[] =
        "<!doctype html><title>Same-document settlement</title>"
        "<style>body{margin:0}a{display:block;height:24px}"
        "#hash-space,#pop-space{height:0}.tail{height:900px}</style>"
        "<a id=jump href=#target>Jump</a>"
        "<a id=refused-link href=#refused>Refused settlement</a>"
        "<div id=volatile><a href=#old>Borrowed text</a>"
        "<input value=borrowed></div>"
        "<div id=hash-space></div><div id=pop-space></div>"
        "<a id=target>Target</a><a id=refused>Refused target</a>"
        "<div class=tail></div>"
        "<script>"
        "addEventListener('hashchange',()=>{"
        "if(location.hash==='#refused')"
        "document.getElementById('volatile').textContent='replacement';"
        "document.getElementById('hash-space').style.height="
        "location.hash==='#target'?'360px':"
        "location.hash==='#refused'?'480px':'120px';});"
        "addEventListener('popstate',()=>{"
        "document.getElementById('pop-space').style.height="
        "location.hash==='#target'?'180px':'240px';});"
        "</script>";
    CHECK(browser_engine_commit_html(
        engine, "https://settle.test/page", page, sizeof(page) - 1u, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    PocDocument *document = &navigation->page.document;
    lxb_dom_node_t *jump = actionable_find_id(document, "jump");
    lxb_dom_node_t *refused = actionable_find_id(document, "refused-link");
    lxb_dom_node_t *target = actionable_find_id(document, "target");
    lxb_dom_node_t *hash_space = actionable_find_id(document, "hash-space");
    lxb_dom_node_t *pop_space = actionable_find_id(document, "pop-space");
    const LayoutNodeBox *initial_target = layout_box_for_node(
        &navigation->page.layout, target);
    CHECK(jump != NULL && refused != NULL && target != NULL && hash_space != NULL
          && pop_space != NULL && initial_target != NULL);
    int initial_target_y = initial_target->y;
    size_t loads_before = navigation->loads_started;
    uint64_t generation_before = navigation->generation;
    size_t relayouts_before = navigation->incremental_relayouts;
    ControllerAction action = {0};

    CHECK(browser_engine_focus_node(engine, jump)
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_CONTROL
          && strcmp(navigation_current(navigation)->url,
                    "https://settle.test/page#target") == 0);
    const LayoutNodeBox *hash_box = layout_box_for_node(
        &navigation->page.layout, hash_space);
    const LayoutNodeBox *pop_box = layout_box_for_node(
        &navigation->page.layout, pop_space);
    const LayoutNodeBox *target_box = layout_box_for_node(
        &navigation->page.layout, target);
    CHECK(hash_box != NULL && hash_box->height == 360
          && pop_box != NULL && pop_box->height == 180
          && target_box != NULL && target_box->y == initial_target_y + 540
          && navigation_current(navigation)->scroll_y == target_box->y
          && navigation->incremental_relayouts == relayouts_before + 1u
          && navigation->loads_started == loads_before
          && navigation->generation == generation_before);
    int target_scroll = navigation_current(navigation)->scroll_y;

    relayouts_before = navigation->incremental_relayouts;
    CHECK(browser_engine_begin_navigation_history(
              engine, false, 1024u, 1000)
          && browser_engine_navigation_status(engine)
                 == BROWSER_NAVIGATION_JOB_SUCCEEDED
          && strcmp(navigation_current(navigation)->url,
                    "https://settle.test/page") == 0
          && navigation_current(navigation)->scroll_y == 0);
    hash_box = layout_box_for_node(&navigation->page.layout, hash_space);
    pop_box = layout_box_for_node(&navigation->page.layout, pop_space);
    target_box = layout_box_for_node(&navigation->page.layout, target);
    CHECK(hash_box != NULL && hash_box->height == 120
          && pop_box != NULL && pop_box->height == 240
          && target_box != NULL && target_box->y == initial_target_y + 360
          && navigation->incremental_relayouts == relayouts_before + 1u
          && navigation->loads_started == loads_before
          && navigation->generation == generation_before);

    relayouts_before = navigation->incremental_relayouts;
    CHECK(browser_engine_history_move(engine, true)
          && strcmp(navigation_current(navigation)->url,
                    "https://settle.test/page#target") == 0
          && navigation_current(navigation)->scroll_y == target_scroll);
    hash_box = layout_box_for_node(&navigation->page.layout, hash_space);
    pop_box = layout_box_for_node(&navigation->page.layout, pop_space);
    target_box = layout_box_for_node(&navigation->page.layout, target);
    CHECK(hash_box != NULL && hash_box->height == 360
          && pop_box != NULL && pop_box->height == 180
          && target_box != NULL && target_box->y == initial_target_y + 540
          && navigation->incremental_relayouts == relayouts_before + 1u
          && navigation->loads_started == loads_before
          && navigation->generation == generation_before);

    /* Once the callback has destroyed text, link, and control nodes, a real
       replacement refusal must retire the complete page and shell. Keeping
       the incumbent pixels/layout would leave borrowed Lexbor pointers live. */
    size_t history_before_refusal = navigation->history_count;
    size_t relayouts_before_refusal = navigation->incremental_relayouts;
    CHECK(browser_engine_focus_node(engine, refused));
    navigation_test_refuse_next_same_document_relayout();
    CHECK(!browser_engine_activate(engine, &action)
          && strcmp(navigation_current(navigation)->url,
                    "https://settle.test/page#refused") == 0
          && navigation->history_count == history_before_refusal + 1u
          && navigation->incremental_relayouts == relayouts_before_refusal
          && navigation->loads_started == loads_before
          && navigation->generation == generation_before);
    CHECK(!navigation->page.loaded
          && navigation->page.layout.count == 0u
          && browser_engine_render_metrics_view(engine) == NULL
          && strstr(browser_engine_last_error(engine), "settled") != NULL);
    CHECK(!browser_engine_render_frame(engine, 0));
    CHECK(!browser_engine_activate(engine, &action));

    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

static int test_native_defaults_keep_incumbent(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.javascript.enabled = false;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    static const char page[] =
        "<!doctype html><form><details open=custom><summary id=d>Info</summary>Hello</details>"
        "<input type=checkbox id=c><input type=radio name=g id=a checked>"
        "<input type=radio name=g id=b><select id=s><option>first<option>second</select>"
        "<input type=range value=3 id=r><button id=z type=reset>Reset</button></form>";
    CHECK(engine && browser_engine_commit_html(engine, "https://defaults.test/",
                                                page, sizeof(page) - 1, true));
    NavigationSession *nav = browser_engine_navigation(engine);
    BrowserController *controller = browser_engine_controller(engine);
    const char *ids[] = {"d", "c", "b", "s", "r", "z"};
    for (size_t i = 0; i < sizeof(ids) / sizeof(*ids); ++i) {
        lxb_dom_node_t *node = actionable_find_id(&nav->page.document, ids[i]);
        CHECK(node && browser_engine_focus_node(engine, node));
        ControllerAction action;
        const DrawCommand *layout = nav->page.layout.commands;
        size_t runs = nav->performance.fast_relayouts + nav->performance.full_relayouts;
        navigation_test_refuse_next_relayout();
        CHECK(!controller_activate(controller, &action));
        CHECK(nav->page.loaded && nav->page.layout.commands == layout
              && nav->performance.fast_relayouts + nav->performance.full_relayouts == runs
              && controller_focused_node(controller) == node);
        if (i == 0) {
            size_t n = 0;
            const char *v = document_attribute(node->parent, "open", &n);
            CHECK(v && n == 6 && !memcmp(v, "custom", n));
        }
        if (i == 1 || i == 2) CHECK(!document_control_checked(node));
        if (i == 2) CHECK(document_control_checked(actionable_find_id(&nav->page.document, "a")));
        if (i == 3) CHECK(document_selected_option(node) == node->first_child);
        if (i == 5) {
            lxb_dom_node_t *select = actionable_find_id(&nav->page.document, "s");
            CHECK(document_control_checked(actionable_find_id(&nav->page.document, "c"))
                  && document_control_checked(actionable_find_id(&nav->page.document, "b"))
                  && document_selected_option(select) == select->last_child);
        }
        CHECK(browser_engine_render_frame(engine, 0) && controller_activate(controller, &action));
    }
    CHECK(!document_control_checked(actionable_find_id(&nav->page.document, "c")));
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

static int test_contenteditable_relayout_refusal_preserves_shell(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    static const char page[] =
        "<!doctype html><body><div id=edit contenteditable=true>"
        "Borrowed editable text</div><a href=/next>Next</a></body>";
    CHECK(browser_engine_commit_html(
        engine, "https://editable.test/", page, sizeof(page) - 1u, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    lxb_dom_node_t *editable = actionable_find_id(
        &navigation->page.document, "edit");
    CHECK(editable != NULL && browser_engine_focus_node(engine, editable));

    CHECK(browser_engine_render_frame(engine, 0));
    char value[64];
    size_t length = 0;
    const DrawCommand *commands = navigation->page.layout.commands;
    navigation_test_refuse_next_relayout();
    CHECK(!browser_engine_replace_text(engine, "replacement", 11)
          && navigation->page.loaded && navigation->page.layout.commands == commands
          && browser_engine_render_frame(engine, 0)
          && controller_focused_node(browser_engine_controller_view(engine)) == editable
          && browser_engine_text_value(engine, value, sizeof(value), &length)
          && !strcmp(value, "Borrowed editable text"));
    CHECK(browser_engine_replace_text(engine, "replacement", 11)
          && browser_engine_text_value(engine, value, sizeof(value), &length)
          && !strcmp(value, "replacement"));

#ifdef TILEFINCH_HOST_VIEWS
    static const char fields[] =
        "<!doctype html><body><div id=multi contenteditable=true>abc<b>def</b></div>"
        "<input id=plain value=abcdef></body>";
    CHECK(browser_engine_commit_html(engine, "https://editable.test/fields",
                                     fields, sizeof(fields) - 1u, true));
    navigation_retire_current_page_scripts(navigation);
    for (int i = 0; i < 2; i++) {
        editable = actionable_find_id(&navigation->page.document, i ? "plain" : "multi");
        CHECK(editable && browser_engine_focus_node(engine, editable)
              && browser_engine_select_text(engine, 1, 5));
        commands = navigation->page.layout.commands;
        navigation_test_refuse_next_relayout();
        CHECK(!browser_engine_insert_text(engine, "X", 1)
              && navigation->page.layout.commands == commands
              && browser_engine_selected_text(engine, value, sizeof(value))
              && !strcmp(value, "bcde"));
        CHECK(browser_engine_insert_text(engine, "X", 1)
              && browser_engine_text_value(engine, value, sizeof(value), &length)
              && !strcmp(value, "aXf"));
    }
#endif

    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

static int test_author_relayout_refusal_retires_shell(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);

    static const char activation_page[] =
        "<!doctype html><body><div id=volatile>Borrowed activation text</div>"
        "<a id=go href=/next onclick=\"document.getElementById('volatile')"
        ".textContent='replacement'\">Go</a></body>";
    CHECK(browser_engine_commit_html(
        engine, "https://author-refusal.test/", activation_page,
        sizeof(activation_page) - 1u, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    lxb_dom_node_t *go = actionable_find_id(
        &navigation->page.document, "go");
    ControllerAction action = {0};
    CHECK(go != NULL && browser_engine_focus_node(engine, go));
    navigation_test_refuse_next_relayout();
    CHECK(!browser_engine_activate(engine, &action)
          && !navigation->page.loaded
          && navigation->page.layout.count == 0u
          && browser_engine_render_metrics_view(engine) == NULL
          && strstr(browser_engine_last_error(engine), "page update") != NULL
          && !browser_engine_render_frame(engine, 0));

    static const char timer_page[] =
        "<!doctype html><body><div id=volatile>Borrowed timer text</div>"
        "<script>setTimeout(()=>document.getElementById('volatile')"
        ".textContent='replacement',0)</script></body>";
    CHECK(browser_engine_commit_html(
        engine, "https://author-refusal.test/timer", timer_page,
        sizeof(timer_page) - 1u, true));
    navigation = browser_engine_navigation(engine);
    CHECK(navigation->page.script_result.pending_tasks != 0u);
    navigation_test_refuse_next_relayout();
    CHECK(!browser_engine_advance_runtime(engine, 1u, 4u, NULL)
          && !navigation->page.loaded
          && navigation->page.layout.count == 0u
          && browser_engine_render_metrics_view(engine) == NULL
          && strstr(browser_engine_last_error(engine), "page update") != NULL
          && !browser_engine_render_frame(engine, 0));

    static const char external_page[] =
        "<!doctype html><body><script id=external></script>"
        "<p>incumbent</p></body>";
    static const char external_source[] =
        "document.body.innerHTML='<p>replacement</p>'";
    CHECK(browser_engine_commit_html(
        engine, "https://refresh-refusal.test/external", external_page,
        sizeof(external_page) - 1u, true));
    navigation = browser_engine_navigation(engine);
    lxb_dom_node_t *external = actionable_find_id(
        &navigation->page.document, "external");
    CHECK(external != NULL);
    script_runtime_test_refuse_next_document_refresh();
    CHECK(!navigation_evaluate_external_script(
              navigation, external, external_source,
              sizeof(external_source) - 1u,
              "https://refresh-refusal.test/external.js")
          && !navigation->page.loaded
          && navigation->page.document.html == NULL
          && navigation->page.runtime == NULL
          && navigation->page.layout.count == 0u
          && !browser_engine_render_frame(engine, 0));

    static const char sticky_page[] =
        "<!doctype html><body><p>sticky failure</p></body>";
    CHECK(browser_engine_commit_html(
        engine, "https://refresh-refusal.test/sticky", sticky_page,
        sizeof(sticky_page) - 1u, true));
    navigation = browser_engine_navigation(engine);
    script_runtime_test_mark_document_refresh_failed(
        navigation->page.runtime);
    /* Even an otherwise successful idle advance must honor the sticky fatal
       boundary before frame/resource processing can reuse DOM state. */
    CHECK(!browser_engine_advance_runtime(engine, 1u, 4u, NULL)
          && !navigation->page.loaded
          && navigation->page.document.html == NULL
          && navigation->page.runtime == NULL
          && navigation->page.layout.count == 0u);

    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

static int test_history_restores_bounded_form_state(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);

    static const char form_page[] =
        "<!doctype html><body><input id=query value=initial>"
        "<input id=secret type=password value=default></body>";
    static const char second_page[] =
        "<!doctype html><body><p>Second page</p></body>";
    CHECK(browser_engine_commit_html(
        engine, "https://history-form.test/search", form_page,
        sizeof(form_page) - 1u, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    lxb_dom_node_t *query = actionable_find_id(
        &navigation->page.document, "query");
    lxb_dom_node_t *secret = actionable_find_id(
        &navigation->page.document, "secret");
    CHECK(query != NULL && secret != NULL);
    CHECK(document_control_value_set(
              &navigation->page.document, query, "portable", 8u));
    CHECK(document_control_value_set(
              &navigation->page.document, secret, "private", 7u));
    /* Fragment entries retain the same document identity and must continue
       storing/restoring non-sensitive controls. */
    CHECK(navigation_commit_same_document_url(
        navigation, "https://history-form.test/search#filters"));
    CHECK(browser_engine_commit_html(
        engine, "https://history-form.test/results", second_page,
        sizeof(second_page) - 1u, true));
    char replay_directory[128] = {0};
    CHECK(write_history_form_replay(
              replay_directory, form_page, sizeof(form_page) - 1u,
              "https://history-form.test/search")
          && fetch_trace_replay_begin(
                 replay_directory, error, sizeof(error)));
    CHECK(browser_engine_history_move(engine, false));
    fetch_trace_end();
    remove_large_youtube_replay(replay_directory);

    navigation = browser_engine_navigation(engine);
    query = actionable_find_id(&navigation->page.document, "query");
    secret = actionable_find_id(&navigation->page.document, "secret");
    size_t value_length = 0u;
    const char *value = document_control_value(query, &value_length);
    CHECK(value != NULL && value_length == 8u
          && memcmp(value, "portable", 8u) == 0);
    value = document_control_value(secret, &value_length);
    CHECK(value == NULL || value_length != 7u
          || memcmp(value, "private", 7u) != 0);

    /* A history request can redirect to a new document whose form happens to
       use the same bounded ordinal.  The old document's value must not cross
       that validation/use boundary. */
    static const char redirected_page[] =
        "<!doctype html><body><input id=query value=destination></body>";
    CHECK(browser_engine_commit_html(
        engine, "https://history-form.test/results", second_page,
        sizeof(second_page) - 1u, true));
    CHECK(write_history_form_replay(
              replay_directory, redirected_page,
              sizeof(redirected_page) - 1u,
              "https://other-origin.test/landing")
          && fetch_trace_replay_begin(
                 replay_directory, error, sizeof(error)));
    CHECK(browser_engine_history_move(engine, false));
    fetch_trace_end();
    remove_large_youtube_replay(replay_directory);
    navigation = browser_engine_navigation(engine);
    query = actionable_find_id(&navigation->page.document, "query");
    value = document_control_value(query, &value_length);
    size_t authored_length = 0u;
    const char *authored = document_attribute(
        query, "value", &authored_length);
    CHECK(authored != NULL && authored_length == 11u
          && memcmp(authored, "destination", 11u) == 0
          && (value == NULL || value_length != 8u
              || memcmp(value, "portable", 8u) != 0));
    static const char redirected_url[] =
        "https://other-origin.test/landing";
    CHECK(strncmp(navigation->page.document_url, redirected_url,
                  sizeof(redirected_url) - 1u) == 0
          && (navigation->page.document_url[sizeof(redirected_url) - 1u]
                  == '\0'
              || navigation->page.document_url[sizeof(redirected_url) - 1u]
                  == '#'));
    CHECK(navigation_url_is_same_document(
        navigation, "https://other-origin.test/landing#details"));
    CHECK(!navigation_url_is_same_document(
        navigation, "https://history-form.test/search#details"));
    BrowserViewSnapshot redirected_view = {0};
    CHECK(browser_engine_view_snapshot(engine, &redirected_view)
          && strcmp(redirected_view.url,
                    navigation->page.document_url) == 0
          && redirected_view.secure);

    /* Leaving the redirected document must not overwrite the original
       history entry's saved controls, either. */
    NavigationEntry *original_entry =
        &navigation->history[navigation->history_index];
    int original_focus_kind = original_entry->focus_kind;
    size_t original_focus_index = original_entry->focus_index;
    /* An out-of-layout ordinal is a legal stale restoration hint; an input
       on the redirected document must not replace it with its own ordinal. */
    original_entry->focus_index = NAVIGATION_HISTORY_CONTROL_LIMIT;
    CHECK(browser_engine_focus_move(engine, true));
    CHECK(original_entry->focus_kind == original_focus_kind
          && original_entry->focus_index == NAVIGATION_HISTORY_CONTROL_LIMIT);
    original_entry->focus_index = original_focus_index;
    CHECK(document_control_value_set(
        &navigation->page.document, query, "cross-origin", 12u));
    CHECK(browser_engine_commit_html(
        engine, "https://history-form.test/after-redirect", second_page,
        sizeof(second_page) - 1u, true));
    CHECK(write_history_form_replay(
              replay_directory, form_page, sizeof(form_page) - 1u,
              "https://history-form.test/search")
          && fetch_trace_replay_begin(
                 replay_directory, error, sizeof(error)));
    CHECK(browser_engine_history_move(engine, false));
    fetch_trace_end();
    remove_large_youtube_replay(replay_directory);
    navigation = browser_engine_navigation(engine);
    query = actionable_find_id(&navigation->page.document, "query");
    value = document_control_value(query, &value_length);
    CHECK(value != NULL && value_length == 8u
          && memcmp(value, "portable", 8u) == 0);

    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

/* A page with many disclosures (an FAQ, a filter sidebar) must keep the
   form values typed beside them across Back, and every disclosure's
   state, not only the first few. */
static int test_history_disclosures_leave_room_for_form_state(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    static char form_page[2048];
    size_t used = (size_t) snprintf(form_page, sizeof(form_page),
        "<!doctype html><body><input id=query value=initial>");
    for (unsigned i = 0; i < 10u; i++)
        used += (size_t) snprintf(form_page + used, sizeof(form_page) - used,
            "<details id=d%u><summary>Question %u</summary>"
            "<p>Answer %u</p></details>", i, i, i);
    used += (size_t) snprintf(form_page + used, sizeof(form_page) - used,
                              "</body>");
    CHECK(used < sizeof(form_page));
    static const char second_page[] =
        "<!doctype html><body><p>Second page</p></body>";
    CHECK(browser_engine_commit_html(
        engine, "https://history-form.test/search", form_page, used, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    lxb_dom_node_t *query = actionable_find_id(
        &navigation->page.document, "query");
    CHECK(query != NULL && document_control_value_set(
              &navigation->page.document, query, "portable", 8u));
    static const char *const opened[] = {"d3", "d9"};
    for (size_t i = 0; i < 2u; i++) {
        lxb_dom_node_t *details = actionable_find_id(
            &navigation->page.document, opened[i]);
        CHECK(details != NULL && lxb_dom_element_set_attribute(
                  lxb_dom_interface_element(details),
                  (const lxb_char_t *) "open", 4u,
                  (const lxb_char_t *) "", 0u) != NULL);
    }
    CHECK(browser_engine_commit_html(
        engine, "https://history-form.test/results", second_page,
        sizeof(second_page) - 1u, true));
    char replay_directory[128] = {0};
    CHECK(write_history_form_replay(
              replay_directory, form_page, used,
              "https://history-form.test/search")
          && fetch_trace_replay_begin(
                 replay_directory, error, sizeof(error)));
    CHECK(browser_engine_history_move(engine, false));
    fetch_trace_end();
    remove_large_youtube_replay(replay_directory);
    navigation = browser_engine_navigation(engine);
    query = actionable_find_id(&navigation->page.document, "query");
    size_t value_length = 0u;
    const char *value = query == NULL ? NULL
        : document_control_value(query, &value_length);
    CHECK(value != NULL && value_length == 8u
          && memcmp(value, "portable", 8u) == 0);
    for (unsigned i = 0; i < 10u; i++) {
        char id[8];
        snprintf(id, sizeof(id), "d%u", i);
        lxb_dom_node_t *details = actionable_find_id(
            &navigation->page.document, id);
        bool open = details != NULL && lxb_dom_element_has_attribute(
            lxb_dom_interface_element(details), (const lxb_char_t *) "open", 4u);
        CHECK(details != NULL && open == (i == 3u || i == 9u));
    }
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

static int test_post_mutation_document_refresh_refusal_retires_shell(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);

    static const char activation_page[] =
        "<!doctype html><body><div id=volatile><a href=/borrowed>"
        "Borrowed activation text</a><input value=borrowed></div>"
        "<button id=replace onclick=\"document.getElementById('volatile')"
        ".textContent='replacement'\">Replace</button></body>";
    CHECK(browser_engine_commit_html(
        engine, "https://refresh-refusal.test/activation", activation_page,
        sizeof(activation_page) - 1u, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    lxb_dom_node_t *replace = actionable_find_id(
        &navigation->page.document, "replace");
    ControllerAction action = {0};
    CHECK(replace != NULL && browser_engine_focus_node(engine, replace));
    script_runtime_test_refuse_next_document_refresh();
    bool activated = browser_engine_activate(engine, &action);
    CHECK(!activated
          && !navigation->page.loaded
          && navigation->page.layout.count == 0u
          && browser_engine_render_metrics_view(engine) == NULL
          && strstr(navigation->last_error,
                    "refresh mutated DOM") != NULL
          && strcmp(browser_engine_last_error(engine), navigation->last_error) == 0
          && !browser_engine_render_frame(engine, 0)
          && !browser_engine_activate(engine, &action));

    static const char timer_page[] =
        "<!doctype html><body><div id=volatile><a href=/borrowed>"
        "Borrowed timer text</a><input value=borrowed></div>"
        "<script>setTimeout(()=>document.getElementById('volatile')"
        ".innerHTML='<p>replacement</p>',0)</script></body>";
    CHECK(browser_engine_commit_html(
        engine, "https://refresh-refusal.test/timer", timer_page,
        sizeof(timer_page) - 1u, true));
    navigation = browser_engine_navigation(engine);
    CHECK(navigation->page.script_result.pending_tasks != 0u);
    script_runtime_test_refuse_next_document_refresh();
    CHECK(!browser_engine_advance_runtime(engine, 1u, 4u, NULL)
          && !navigation->page.loaded
          && navigation->page.layout.count == 0u
          && browser_engine_render_metrics_view(engine) == NULL
          && !browser_engine_render_frame(engine, 0));

    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

/* The idle turn's order is its scheduling policy (see
   browser_engine_idle_steps): provider work first, memory relief before the
   startup deferral, layout completion before font and image publication,
   one shared relayout application, then the settled-layout continuations.
   Reordering a row is a policy change; this pins it. */
static int test_idle_step_order(void)
{
    static const char *const expected[] = {
        "provider-recovery", "provider-pump", "web-font-memory",
        "startup-deferral", "layout-completion",
        "background-resources", "video-preview", "layout-damage",
        "image-retarget", "autofocus", "tiles", "script-cache"
    };
    size_t count = sizeof(expected) / sizeof(expected[0]);
    for (size_t i = 0; i < count; i++) {
        const char *name = browser_engine_test_idle_step_name(i);
        CHECK(name != NULL && strcmp(name, expected[i]) == 0);
    }
    CHECK(browser_engine_test_idle_step_name(count) == NULL);
    return 0;
}

/* The PSP frontend shows native and generated pages (HOME, collections,
   screenshots, profile and offline pages) for history entries the engine
   cannot load. It used to move the engine's history cursor itself through
   the mutable session, which skipped the idle-work cancel every other cursor
   move performs, so a paint-ahead step for the old page could run against the
   moved cursor before the native page showed. The facade step owns the move,
   the cancel, the rollback and the scroll restore. */
static int test_native_history_step_cancels_idle_work(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.resources.enabled = false;
    config.tile_capacity = 8;
    char html[8192];
    size_t used = (size_t) snprintf(html, sizeof(html),
        "<!doctype html><title>Native step</title><style>"
        "body{margin:4px}p{height:100px}</style><body>");
    for (unsigned i = 0; i < 12; i++) {
        int n = snprintf(html + used, sizeof(html) - used,
            "<p>Paragraph %u keeps the page taller than one screen.</p>", i);
        CHECK(n > 0 && (size_t) n < sizeof(html) - used);
        used += (size_t) n;
    }
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    CHECK(browser_engine_commit_html(
        engine, "https://native-step.test/first", html, used, true));
    CHECK(browser_engine_history_restore_scroll(engine, 40));
    CHECK(browser_engine_commit_html(
        engine, "https://native-step.test/second", html, used, true));
    const NavigationSession *navigation = browser_engine_navigation(engine);
    CHECK(navigation->history_count == 2u && navigation->history_index == 1u
          && navigation->history[0].scroll_y == 40);

    /* Publishing a frame schedules optional paint-ahead for this screen. */
    BrowserEngineMetrics before = {0}, after = {0};
    CHECK(browser_engine_metrics(engine, &before));
    CHECK(browser_engine_render_frame(engine, NULL));
    CHECK(browser_engine_metrics(engine, &after));
    CHECK(after.idle_jobs_scheduled > before.idle_jobs_scheduled);

    /* No entry ahead: refuse without moving or touching idle work. */
    BrowserHistoryEntryText entry;
    int scroll_y = -1;
    CHECK(browser_engine_metrics(engine, &before));
    CHECK(!browser_engine_history_step(engine, true, &entry, &scroll_y));
    CHECK(browser_engine_metrics(engine, &after));
    CHECK(navigation->history_index == 1u
          && after.idle_jobs_cancelled == before.idle_jobs_cancelled);

    /* The step cancels the pending idle job before moving the cursor and
       hands back a copy of the entry it moved to. */
    CHECK(browser_engine_history_step(engine, false, &entry, &scroll_y));
    CHECK(browser_engine_metrics(engine, &after));
    CHECK(after.idle_jobs_cancelled == before.idle_jobs_cancelled + 1u);
    CHECK(navigation->history_index == 0u
          && strcmp(entry.url, "https://native-step.test/first") == 0
          && strcmp(entry.title, navigation->history[0].title == NULL
                                     ? "" : navigation->history[0].title) == 0
          && scroll_y == 40);
    bool visual_changed = false;
    (void) browser_engine_run_idle_work(engine, &visual_changed);
    CHECK(browser_engine_metrics(engine, &before));
    CHECK(before.idle_jobs_completed == after.idle_jobs_completed);

    /* A native page that cannot open puts the cursor back. */
    CHECK(browser_engine_history_step_rollback(engine, false));
    CHECK(navigation->history_index == 1u);

    /* After opening the native page the frontend restores its scroll; the
       text copy is optional. */
    CHECK(browser_engine_history_step(engine, false, NULL, &scroll_y));
    CHECK(browser_engine_history_restore_scroll(engine, scroll_y + 8)
          && navigation->history_index == 0u
          && navigation->history[0].scroll_y == 48);

    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

/* A terminal cooperative Back must release its restore state before a
   later native-history route (such as leaving an offline video) opens. */
static int test_native_history_after_cooperative_completion(unsigned mode)
{
    static const char native[] = "https://tilefinch.local/offline";
    static const char web[] = "https://native-step.test/article";
    static const char latest[] = "https://native-step.test/results";
    static const char fragment[] = "https://native-step.test/article#more";
    static const char html[] = "<!doctype html><title>Reading</title>"
        "<main><p><a id=more href=/next>More reading</a></p></main>";
    BrowserConfig config;
    browser_config_init(&config, NULL);
    config.resources.enabled = false;
    char error[128] = {0}, fixture[128];
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL);
    NavigationSession *nav = browser_engine_navigation(engine);
    CHECK(browser_engine_commit_html(engine, native, html, sizeof(html) - 1u, true)
        && browser_engine_commit_html(engine, web, html, sizeof(html) - 1u, true));
    if (mode == 2u) {
        CHECK(navigation_commit_same_document_url(nav, fragment)
            && browser_engine_begin_navigation_history(engine, false, 65536, 1000)
            && browser_engine_navigation_status(engine) == BROWSER_NAVIGATION_JOB_SUCCEEDED);
    } else {
        CHECK(browser_engine_commit_html(engine, latest, html, sizeof(html) - 1u, true));
        CHECK(write_document_replay(fixture, web, html, sizeof(html) - 1u, 200, "")
            && fetch_trace_replay_begin(fixture, error, sizeof(error))
            && browser_engine_begin_navigation_history(engine, false, 65536, 1000));
        if (mode == 1u) browser_engine_cancel_navigation(engine, "fixture cancelled");
        for (unsigned i = 0; i < 1000u && browser_engine_navigation_pending(engine); ++i)
            (void) browser_engine_pump_navigation(engine, NULL);
        fetch_trace_end();
        remove_large_youtube_replay(fixture);
        CHECK(browser_engine_navigation_status(engine) == (mode == 0u
            ? BROWSER_NAVIGATION_JOB_SUCCEEDED : BROWSER_NAVIGATION_JOB_CANCELLED));
    }
    CHECK(strcmp(nav->page.document_url, mode == 1u ? latest : web) == 0);
    CHECK(browser_engine_last_navigation_return_target(engine) == (mode == 1u
        ? BROWSER_NAVIGATION_RETURN_NONE : BROWSER_NAVIGATION_RETURN_FORWARD));
    BrowserHistoryEntryText entry;
    int scroll = -1;
    CHECK(browser_engine_history_step(engine, false, &entry, &scroll)
        && strcmp(entry.url, mode == 1u ? web : native) == 0);
    navigation_arm_next_commit_local(nav, true);
    CHECK(browser_engine_commit_history_html(engine, entry.url, html, sizeof(html) - 1u)
        && strcmp(nav->page.document_url, mode == 1u ? web : native) == 0
        && navigation_current(nav)->scroll_y == scroll);
    Budget *budget = browser_engine_budget(engine);
    CHECK(browser_engine_shutdown(engine) && budget->current == 0u);
    browser_engine_destroy(engine);
    return 0;
}

/* The PSP frontend reads the page generation, the loaded flag and the
   current history entry through copied facade queries instead of aliasing
   the engine's NavigationSession. They must answer what the session holds,
   copy rather than borrow, and read empty before a session exists. */
static int test_frontend_page_queries_copy_engine_state(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.resources.enabled = false;
    config.tile_capacity = 8;
    char url[NAVIGATION_URL_LIMIT];
    BrowserHistoryEntryText text;
    int scroll_y = -1;
    CHECK(browser_engine_page_generation(NULL) == 0u
          && !browser_engine_page_loaded(NULL));
    memcpy(url, "stale", 6u);
    CHECK(!browser_engine_current_entry(NULL, url, sizeof(url), &scroll_y)
          && url[0] == '\0' && scroll_y == 0);
    CHECK(!browser_engine_current_entry_text(NULL, &text, NULL)
          && text.url[0] == '\0' && text.title[0] == '\0');
    BrowserValidationCounters empty_counters;
    CHECK(!browser_engine_validation_counters(NULL, &empty_counters)
          && empty_counters.generation == 0u && !empty_counters.loaded);

    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    static const char page[] =
        "<!doctype html><title>Query page</title><style>"
        "body{margin:4px}p{height:400px}</style><body><p>a</p><p>b</p>";
    CHECK(browser_engine_commit_html(
        engine, "https://queries.test/first", page, sizeof(page) - 1u,
        true));
    const NavigationSession *navigation = browser_engine_navigation(engine);
    CHECK(browser_engine_page_generation(engine) == navigation->generation
          && browser_engine_page_generation(engine) != 0u
          && browser_engine_page_loaded(engine)
              == navigation->page.loaded);
    CHECK(browser_engine_history_restore_scroll(engine, 24));
    CHECK(browser_engine_current_entry(engine, url, sizeof(url), &scroll_y)
          && strcmp(url, "https://queries.test/first") == 0
          && url != navigation_current(navigation)->url
          && scroll_y == 24);
    CHECK(browser_engine_current_entry(engine, NULL, 0u, &scroll_y)
          && scroll_y == 24);
    CHECK(browser_engine_current_entry_text(engine, &text, &scroll_y)
          && strcmp(text.url, "https://queries.test/first") == 0
          && strcmp(text.title, navigation_current(navigation)->title) == 0
          && scroll_y == 24);
    /* A buffer too small for the URL refuses rather than truncating. */
    char small[8];
    CHECK(!browser_engine_current_entry(
              engine, small, sizeof(small), &scroll_y)
          && small[0] == '\0' && scroll_y == 0);

    uint64_t first_generation = browser_engine_page_generation(engine);
    CHECK(browser_engine_commit_html(
        engine, "https://queries.test/second", page, sizeof(page) - 1u,
        true));
    CHECK(browser_engine_page_generation(engine) != first_generation
          && browser_engine_page_generation(engine)
              == navigation->generation);
    CHECK(browser_engine_current_entry(engine, url, sizeof(url), &scroll_y)
          && strcmp(url, "https://queries.test/second") == 0);

    /* The adjacent entry is peeked without moving the cursor. */
    CHECK(browser_engine_history_peek(engine, false, url, sizeof(url))
          && strcmp(url, "https://queries.test/first") == 0
          && navigation->history_index == 1u);
    CHECK(!browser_engine_history_peek(engine, true, url, sizeof(url))
          && url[0] == '\0');
    CHECK(browser_engine_page_document_url(engine, url, sizeof(url))
          && strcmp(url, navigation->page.document_url) == 0);
    CHECK(browser_engine_last_http_status(engine)
              == navigation->last_http_status
          && browser_engine_page_incremental_relayouts(engine)
              == navigation->incremental_relayouts
          && !browser_engine_page_script_memory_failed(engine));

    BrowserValidationCounters counters;
    CHECK(browser_engine_validation_counters(engine, &counters)
          && counters.generation == navigation->generation
          && counters.loaded == navigation->page.loaded
          && counters.incremental_relayouts
              == navigation->incremental_relayouts
          && counters.full_relayouts == navigation->performance.full_relayouts
          && counters.layout_height == navigation->page.layout.height
          && counters.layout_text_fingerprint
              == navigation->page.layout.text_fingerprint
          && counters.layout_performance.total_us
              == navigation->page.layout.performance.total_us);

    CHECK(browser_engine_shutdown(engine));
    CHECK(browser_engine_page_generation(engine) == 0u
          && !browser_engine_page_loaded(engine)
          && !browser_engine_current_entry(
                 engine, url, sizeof(url), &scroll_y));
    browser_engine_destroy(engine);
    return 0;
}

/* The PSP app and the lab derive script admission limits through one
   helper. The lab used to skip the per-file clamp to the total, so a lab run
   with the app's settings could admit a larger single script than the app. */
static int test_script_limit_derivation(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);

    /* Per-file above the total: clamp to the total. */
    CHECK(browser_config_apply_script_limits(
              &config, SCRIPT_EXECUTION_PROFILE_PSP_REALISTIC, 64u,
              1u * MIB, 2u * MIB)
          && config.javascript.maximum_scripts == 64u
          && config.javascript.maximum_total_bytes == 1u * MIB
          && config.javascript.maximum_file_bytes == 1u * MIB
          && config.javascript.execution_policy
                     .maximum_host_compile_source_bytes == 4u * MIB);
    /* Per-file above the strict compile ceiling: clamp to the ceiling. */
    CHECK(browser_config_apply_script_limits(
              &config, SCRIPT_EXECUTION_PROFILE_PSP_STRICT, 16u,
              1u * MIB, 512u * 1024u)
          && config.javascript.maximum_total_bytes == 1u * MIB
          && config.javascript.maximum_file_bytes == 256u * 1024u);
    /* The lab profile has no compile ceiling but keeps the total clamp. */
    CHECK(browser_config_apply_script_limits(
              &config, SCRIPT_EXECUTION_PROFILE_LAB, 32u,
              8u * MIB, 6u * MIB)
          && config.javascript.execution_policy
                     .maximum_host_compile_source_bytes == 0u
          && config.javascript.maximum_file_bytes == 6u * MIB);
    CHECK(browser_config_apply_script_limits(
              &config, SCRIPT_EXECUTION_PROFILE_LAB, 32u,
              2u * MIB, 6u * MIB)
          && config.javascript.maximum_file_bytes == 2u * MIB);
    /* A profile without a policy fails. */
    CHECK(!browser_config_apply_script_limits(
              &config, (ScriptExecutionProfile) 99, 32u, 1u * MIB,
              512u * 1024u));
    CHECK(!browser_config_apply_script_limits(
              NULL, SCRIPT_EXECUTION_PROFILE_LAB, 32u, 1u * MIB,
              512u * 1024u));
    return 0;
}

/* browser_engine_hold_page_network's ownership: one hold per page domain,
   released explicitly or at shutdown (the retained domain reference). The
   script/fetch behaviour of a hold is covered at the navigation layer
   (tilefinch-dynamic-script-async-tests). */
static int test_page_network_hold_ownership(void)
{
    BrowserConfig config;
    browser_config_init(&config, NULL);
    config.memory_limit = 16u * MIB;
    config.resources.enabled = false;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL && browser_engine_commit_html(
        engine, "https://page-hold.test/", "<p>page</p>", 11u, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    FetchScheduler *view = fetch_scheduler_create_in_domain(
        navigation->page.fetch_domain, 1, 4096);
    CHECK(view != NULL && !fetch_scheduler_held(view)
          && !browser_engine_page_network_held(engine));
    (void) browser_engine_hold_page_network(engine, "video selected");
    CHECK(browser_engine_page_network_held(engine)
          && fetch_scheduler_held(view)
          && fetch_scheduler_enqueue_would_block(view, 1024)
          && browser_engine_hold_page_network(engine, "again") == 0u);
    FetchRequest request = {.method = "GET"};
    CHECK(fetch_scheduler_enqueue(view, "https://page-hold.test/a",
                                  &request, 1024, 1000) == 0
          && strcmp(fetch_scheduler_last_error(view),
                    "page network held") == 0);
    browser_engine_release_page_network(engine);
    CHECK(!browser_engine_page_network_held(engine)
          && !fetch_scheduler_held(view));
    fetch_scheduler_destroy(view);
    (void) browser_engine_hold_page_network(engine, "video selected");
    CHECK(browser_engine_page_network_held(engine)
          && browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

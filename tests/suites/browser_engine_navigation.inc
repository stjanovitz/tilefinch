static int test_committed_document_glyph_script_hints(void)
{
    BrowserConfig config;
    browser_config_init(&config, NULL);
    config.memory_limit = 16u * MIB;
    config.session_cache_limit = 256u * 1024u;
    char error[128] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    static const char html[] =
        "<!doctype html><title>Scripts</title><body>"
        "&#x0416; &#x1ED9; &#x6F22; &#x3042; &#xD55C; &#x0633; &#x05E9; &#x0928;";
    const uint16_t expected = DOCUMENT_GLYPH_SCRIPT_CYRILLIC
        | DOCUMENT_GLYPH_SCRIPT_LATIN_EXTENDED
        | DOCUMENT_GLYPH_SCRIPT_HAN
        | DOCUMENT_GLYPH_SCRIPT_JAPANESE
        | DOCUMENT_GLYPH_SCRIPT_KOREAN
        | DOCUMENT_GLYPH_SCRIPT_ARABIC
        | DOCUMENT_GLYPH_SCRIPT_HEBREW
        | DOCUMENT_GLYPH_SCRIPT_DEVANAGARI;
    CHECK(engine != NULL
          && browser_engine_commit_html(
                 engine, "https://scripts.test/", html,
                 sizeof(html) - 1u, true)
          && browser_engine_glyph_script_mask(engine) == expected);
    browser_engine_destroy(engine);
    return 0;
}

static int test_responsive_navigation_convergence(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.session_cache_limit = 512u * 1024u;
    config.maximum_document_bytes = 1u * MIB;
    config.tile_capacity = 2;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    static const char incumbent[] =
        "<!doctype html><title>Incumbent</title><body>stable";
    CHECK(engine != NULL
          && browser_engine_commit_html(
                 engine, "https://incumbent.test/", incumbent,
                 sizeof(incumbent) - 1, true)
          && fetch_trace_replay_begin(
                 TILEFINCH_TEST_SOURCE_DIR
                     "/tests/fixtures/http-browser-engine-async",
                 error, sizeof(error))
          && browser_engine_begin_navigation_url(
                 engine, "https://async-engine.test/page",
                 64u * 1024u, 1000, true));
    BrowserNavigationJobQuota quota = {
        .load = {
            .fetch = {
                .maximum_body_bytes = 17,
                .maximum_body_callbacks = 1,
                .maximum_time_us = 1000
            },
            .maximum_parser_body_bytes = 17,
            .maximum_parser_time_us = 1000,
            .maximum_finalize_work_units = 8,
            .maximum_finalize_time_us = 1000
        }
    };
    BrowserNavigationJobStatus status =
        BROWSER_NAVIGATION_JOB_PENDING;
    for (size_t pumps = 0;
         pumps < 128 && status == BROWSER_NAVIGATION_JOB_PENDING;
         pumps++) {
        status = browser_engine_pump_navigation(engine, &quota);
    }
    BrowserNavigationJobMetrics metrics = {0};
    (void) browser_engine_navigation_job_metrics(engine, &metrics);
    if (status != BROWSER_NAVIGATION_JOB_SUCCEEDED) {
        fprintf(stderr, "responsive navigation failed: status=%d error=%s "
                "pumps=%zu body=%zu\n", (int) status,
                browser_engine_last_error(engine), metrics.pump_calls,
                metrics.load.body_bytes);
    }
    CHECK(status == BROWSER_NAVIGATION_JOB_SUCCEEDED
          && metrics.pump_calls > 3
          && metrics.load.body_bytes == 210
          && strcmp(
                 browser_engine_navigation(engine)->page.document.title,
                 "Async candidate") == 0
          && browser_engine_render_frame(engine, NULL));
    size_t pixels = 0;
    const uint16_t *frame = browser_engine_framebuffer(engine, &pixels);
    uint64_t responsive_hash = frame_checksum(frame, pixels);
    size_t responsive_nodes =
        browser_engine_navigation(engine)->page.document.node_count;
    size_t responsive_commands =
        browser_engine_navigation(engine)->page.layout.count;
    fetch_trace_end();

    CHECK(fetch_trace_replay_begin(
              TILEFINCH_TEST_SOURCE_DIR
                  "/tests/fixtures/http-browser-engine-async",
              error, sizeof(error))
          && browser_engine_load_url_with_limits(
                 engine, "https://async-engine.test/page",
                 64u * 1024u, 1000, false)
          && browser_engine_render_frame(engine, NULL));
    frame = browser_engine_framebuffer(engine, &pixels);
    CHECK(browser_engine_navigation(engine)->page.document.node_count
              == responsive_nodes
          && browser_engine_navigation(engine)->page.layout.count
              == responsive_commands
          && frame_checksum(frame, pixels) == responsive_hash);
    fetch_trace_end();
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

static int test_animated_canvas_follows_transactional_page_move(void)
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
    config.javascript.heap_limit = 3u * MIB;
    config.javascript.maximum_scripts = 4;
    config.javascript.maximum_total_bytes = 32u * 1024u;
    config.javascript.maximum_file_bytes = 16u * 1024u;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    bool replay = engine != NULL && fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR
            "/tests/fixtures/http-browser-engine-animated-canvas",
        error, sizeof(error));
    bool loaded = replay && browser_engine_load_url_with_limits(
        engine, "https://animated-canvas.test/page",
        64u * 1024u, 1000, true);
    if (engine == NULL || !replay || !loaded) {
        fprintf(stderr,
                "animated canvas setup engine=%d replay=%d loaded=%d "
                "trace-error=\"%s\" engine-error=\"%s\"\n",
                engine != NULL, replay, loaded, error,
                engine == NULL ? "" : browser_engine_last_error(engine));
    }
    CHECK(engine != NULL && replay && loaded);
    fetch_trace_end();

    NavigationSession *navigation = browser_engine_navigation(engine);
    CHECK(navigation != NULL && navigation->page.layout_reuse != NULL
          && layout_reuse_cache_node_retirement(navigation->page.layout_reuse));
    LayoutReuseStats retirement_before = {0}, retirement_after = {0};
    layout_reuse_cache_stats(navigation->page.layout_reuse, &retirement_before);
    CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
        "var retiredHost=document.createElement('div');"
        "retiredHost.innerHTML='<span>temporary</span>';"
        "document.body.appendChild(retiredHost);retiredHost.innerHTML='';",
        "<promoted-retirement>", &navigation->page.script_result));
    layout_reuse_cache_stats(navigation->page.layout_reuse, &retirement_after);
    CHECK(retirement_after.retired_subtrees > retirement_before.retired_subtrees);
    bool visible_changed = false;
    CHECK(navigation != NULL
          && navigation->page.images.count == 0
          && browser_engine_advance_runtime(
                 engine, 16, 4, &visible_changed));
    const ImageResource *image = navigation->page.images.count == 1
        ? &navigation->page.images.items[0] : NULL;
    CHECK(image != NULL && image->node != NULL && image->is_canvas
          && image->pixels != NULL
          && image->width == 4 && image->height == 2
          && visible_changed && browser_engine_shutdown(engine));
    BrowserEngineMetrics metrics = {0};
    CHECK(browser_engine_metrics(engine, &metrics)
          && metrics.budget_current == 0
          && metrics.budget_active_allocations == 0);
    browser_engine_destroy(engine);
    return 0;
}

static int test_embedder_canvas_2d_limits(bool expanded)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    profile.framebuffer_width = profile.navigation_viewport_width = 800;
    profile.framebuffer_height = 480;
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.javascript.heap_limit = 12u * MIB;
    char error[256] = {0};
    CHECK(config.canvas_2d.maximum_width == 480u
          && config.canvas_2d.maximum_height == 272u
          && config.canvas_2d.maximum_surface_bytes == 512u * 1024u
          && config.canvas_2d.maximum_publication_bytes == 1024u * 1024u);
    if (expanded) {
        config.canvas_2d = (Canvas2DLimits) {
            .maximum_width = 800,
            .maximum_height = 480,
            .maximum_surface_bytes = 800u * 480u * 4u,
            .maximum_publication_bytes = 800u * 480u * 4u + 512u * 1024u
        };
        config.canvas_2d.maximum_width = CANVAS_2D_MAX_DIMENSION + 1u;
        CHECK(!browser_config_validate(&config, error, sizeof(error)));
        config.canvas_2d.maximum_width = 800;
        size_t publication_bytes = config.canvas_2d.maximum_publication_bytes;
        config.canvas_2d.maximum_publication_bytes =
            config.canvas_2d.maximum_surface_bytes - 1u;
        CHECK(!browser_config_validate(&config, error, sizeof(error)));
        config.canvas_2d.maximum_publication_bytes = publication_bytes;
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
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    if (engine == NULL) fprintf(stderr, "canvas engine setup: %s\n", error);
    CHECK(engine != NULL);
    static const char html[] =
        "<!doctype html><meta name=viewport content='width=device-width'>"
        "<style>html,body{margin:0}canvas{display:block}</style>"
        "<canvas id=drawing width=800 height=480></canvas>"
        "<script>"
        "const canvas=document.getElementById('drawing'), ctx=canvas.getContext('2d');"
        "ctx.fillStyle='#0000ff';ctx.globalAlpha=0.0625;"
        "for(let i=0;i<40;i++) ctx.fillRect(0,0,800,480);"
        "ctx.globalAlpha=1;ctx.fillRect(0,0,2,2);"
        "ctx.fillStyle='#ff0000'; ctx.fillRect(798,478,2,2);"
        "</script>";
    CHECK(browser_engine_commit_html(engine, "https://canvas.test/", html,
                                     sizeof(html) - 1u, true)
          && browser_engine_render_frame(engine, NULL));
    NavigationSession *navigation = browser_engine_navigation(engine);
    CHECK(navigation != NULL && navigation->page.runtime != NULL
          && navigation->page.images.count == 1u);
    const ImageResource *image = &navigation->page.images.items[0];
    CHECK(image->is_canvas && image->pixels != NULL
          && image->width == (expanded ? 800 : 453)
          && image->height == (expanded ? 480 : 272));
    ScriptResult result = {0};
    /* Long polygons on every profile; inverse-sampled text on expanded
       ones. */
    CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
        "(()=>{const c=document.createElement('canvas');c.width=c.height=80;"
        "const p=c.getContext('2d');p.beginPath();p.moveTo(0,0);"
        "for(let i=0;i<440;i++)p.lineTo(i/10,0);"
        "p.lineTo(44,44);p.lineTo(0,44);p.closePath();p.fill();"
        "const alpha=p.getImageData(20,20,1,1).data[3];"
        "p.beginPath();p.moveTo(0,0);"
        "for(let i=0;i<230;i++)p.lineTo(i/3,0);"
        "p.lineTo(77,77);p.lineTo(0,77);p.closePath();p.fill();"
        "const bottom=p.getImageData(70,70,1,1).data[3];"
        "p.clearRect(0,0,80,80);p.font='bold 48px sans-serif';"
        "p.translate(10,42);p.rotate(Math.PI/4);p.fillText('H',0,0);"
        "const data=p.getImageData(0,0,80,80).data;let holes=0,ink=0;"
        "for(let i=327;i<data.length-328;i+=4){if(data[i]>128)ink++;"
        "if(!data[i]&&data[i-4]>128&&data[i+4]>128&&"
        "data[i-320]>128&&data[i+320]>128)holes++}"
        "pocSummary=[alpha,bottom,ink>100,holes].join(':')})()",
        "<canvas-long-polygon>", &result));
    if (strncmp(result.summary, "255:255:", 8))
        fprintf(stderr, "polygon:bottom:ink:holes %s\n", result.summary);
    CHECK(!strncmp(result.summary, "255:255:", 8)
          && (!expanded || !strcmp(result.summary, "255:255:true:0")));
    if (expanded) {
        CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
            "(()=>{const src=document.createElement('canvas'),dst=document.createElement('canvas');"
            "src.width=src.height=8;dst.width=dst.height=1;"
            "const s=src.getContext('2d'),d=dst.getContext('2d');"
            "s.fillStyle='red';s.fillRect(0,0,2,8);"
            "d.drawImage(src,0,0,1,1);const c=d.getImageData(0,0,1,1).data;"
            "d.clearRect(0,0,1,1);d.imageSmoothingEnabled=false;d.drawImage(src,0,0,1,1);"
            "pocSummary=[c[0],c[3],d.getImageData(0,0,1,1).data[3]].join(':')})()",
            "<canvas-small-icon>", &result));
        CHECK(!strcmp(result.summary, "255:64:0"));
    }
    /* Deep nesting must not disable local save/rotate/restore pairs,
       and unwinding still reaches the original state. */
    CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
        "ctx.save();ctx.translate(7,0);"
        "for(let i=0;i<96;i++)ctx.save();"
        "for(let i=0;i<32;i++){ctx.save();ctx.rotate(.1);ctx.restore()}"
        "const local=ctx.getTransform();"
        "for(let i=0;i<97;i++)ctx.restore();"
        "pocSummary=[local.a,local.b,local.e,ctx.getTransform().e].join(':');",
        "<canvas-save-depth>", &result) && !strcmp(result.summary, "1:0:7:0"));
    CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
        "let pixel;try{"
        "const full=ctx.getImageData(0,0,800,480).data;"
        "pixel=[Array.from(full.slice(-4)).join('/'),full.length].join(':')"
        "}catch(e){pixel=e.name}"
        "pocSummary=[pixel,ctx.getImageData(40,30,1,1).data[3],"
        "typeof __tilefinchCanvasConfiguredLimit].join(':');",
        "<canvas-cap-readback>", &result));
    /* Without dynamically shrinking the batch the full-size translucent
       rectangles either clip or replay already-painted ones, changing alpha. */
    static const char expected[] = "255/0/0/255:1536000:235:undefined";
    if (strcmp(result.summary, expected) != 0)
        fprintf(stderr, "canvas readback: got %s, expected %s\n",
                result.summary, expected);
    CHECK(strcmp(result.summary, expected) == 0);
    if (expanded) {
        size_t count = 0;
        const uint16_t *pixels = browser_engine_framebuffer(engine, &count);
        CHECK(count == 800u * 480u && pixels[0] == 0x001fu
              && pixels[479u * 800u + 799u] == 0xf800u);
        /* A resized publication is transactional even when the bytes fit
           the canvas policy but the page Budget cannot admit a new copy. */
        static const unsigned char smaller[16u * 16u * 4u] = {0};
        Budget *budget = browser_engine_budget(engine);
        const unsigned char *published = image->pixels;
        budget_inject_failure_after(budget, 0);
        ImageCanvasCommitResult resize = images_commit_canvas_surface_bounded(
            &navigation->page.images, budget, image->node,
            smaller, sizeof(smaller), 16, 16, 0, 0, 16, 16, &config.canvas_2d);
        budget_clear_failure_injection(budget);
        CHECK(resize == IMAGE_CANVAS_COMMIT_REFUSED && image->pixels == published
              && image->width == 800 && image->height == 480);
        /* Pixel allocation for a second canvas is possible, yet publication
           fails softly at the configured aggregate, not at the old 1 MiB.
           A live full-sized canvas can still be used as a pixel source. */
        CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
            "const second=document.createElement('canvas');"
            "second.width=800; second.height=480; document.body.appendChild(second);"
            "const other=second.getContext('2d');"
            "other.drawImage(canvas,0,0);"
            "pocSummary=Array.from(other.getImageData(799,479,1,1).data).join('/');",
            "<canvas-publication-limit>", &result)
              && strcmp(result.summary, "255/0/0/255") == 0);
        bool changed = false;
        CHECK(browser_engine_advance_runtime(engine, 16, 4, &changed)
              && navigation->page.images.count == 1u);
        /* A new document gets the same limits, not the old publication
           owner's retained total. */
        CHECK(browser_engine_commit_html(engine, "https://canvas.test/next",
                                         html, sizeof(html) - 1u, true)
              && browser_engine_render_frame(engine, NULL)
              && navigation->page.images.count == 1u
              && navigation->page.images.items[0].width == 800);
    }
    CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
        "const webglCanvas=document.createElement('canvas');"
        "webglCanvas.width=800;webglCanvas.height=480;"
        "document.body.appendChild(webglCanvas);"
        "const gl=webglCanvas.getContext('webgl');"
        "gl.clearColor(0,1,0,1);gl.clear(gl.COLOR_BUFFER_BIT);gl.flush();"
        "pocSummary=[gl.drawingBufferWidth,gl.drawingBufferHeight].join('/');",
        "<unchanged-webgl-cap>", &result)
          && strcmp(result.summary, "453/272") == 0);
    CHECK(navigation->page.images.count == 2u);
    const ImageResource *webgl = &navigation->page.images.items[1];
    CHECK(webgl->is_canvas && webgl->width == 453 && webgl->height == 272
          && webgl->pixels != NULL && webgl->pixels[1] == 255);
    CHECK(browser_engine_shutdown(engine));
    BrowserEngineMetrics metrics = {0};
    CHECK(browser_engine_metrics(engine, &metrics)
          && metrics.budget_current == 0
          && metrics.budget_active_allocations == 0);
    browser_engine_destroy(engine);
    return 0;
}

/* A preview that is rejected (only a rule has arrived) is retried as the
   body grows even without scripts, whose checkpoints used to be the only
   retry; a header-only preview is repainted once real content arrives, and
   the first-present time stays that of the first paint. */
static int test_provisional_preview_retries_and_refreshes(
    bool focus_decoration, bool night)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.session_cache_limit = 256u * 1024u;
    config.maximum_document_bytes = 1u * MIB;
    config.tile_capacity = 4;
    config.resources.enabled = true;
    config.javascript.enabled = false;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    /* Hidden focus decorations retain native identity in text commands.
       Detaching a streaming preview must clear that identity rather than
       treating it as an ImageResource or indexing an empty image table. */
    static const char preview_css[] =
        "h1::after{content:'#';position:absolute;visibility:hidden}";
    if (focus_decoration)
        CHECK(browser_engine_set_user_css(engine, preview_css, sizeof(preview_css)-1));
    /* At night the rule is judged as authored (one row, no contrast) and
       is still rejected: a frame flat before the night transform stays
       declined. */
    if (night) CHECK(browser_engine_set_forced_dark(engine, true));
    ProvisionalPresentProbe present_probe = {0};
    TilefinchPlatformServices present_services = {
        .context = &present_probe,
        .present_rgb565 = capture_provisional_present
    };
    tilefinch_platform_set_services(&present_services);
    NavigationSession *navigation = browser_engine_navigation(engine);
    navigation_set_stream_delivery(navigation, 512, 0, 0, 0, 0, 0);
    BrowserNavigationJobQuota quota = {
        .load = {
            .fetch = {
                .maximum_body_bytes = 512,
                .maximum_body_callbacks = 1,
                .maximum_time_us = 10000
            },
            .maximum_parser_body_bytes = 512,
            .maximum_parser_time_us = 10000,
            .maximum_finalize_work_units = 8,
            .maximum_finalize_time_us = 1000
        }
    };
    CHECK(fetch_trace_replay_begin(
              TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-preview-refresh",
              error, sizeof(error))
          && browser_engine_begin_navigation_url(
                 engine, "https://preview-refresh.test/document",
                 256u * 1024u, 1000, true));
    BrowserNavigationJobMetrics job = {0};
    BrowserNavigationJobStatus status = BROWSER_NAVIGATION_JOB_PENDING;
    uint64_t first_present_at_first_paint = 0;
    size_t paints_before_commit = 0;
    /* The original fixture must still refresh exactly twice. The separate
       user-CSS variant qualifies detached identity ownership, not the same
       preview admission schedule; its sheet is available before parsing. */
    size_t minimum_paints = focus_decoration ? 1u : 2u;
    for (size_t pumps = 0;
         pumps < 1024 && status == BROWSER_NAVIGATION_JOB_PENDING;
         pumps++) {
        (void) browser_engine_navigation_job_metrics(engine, &job);
        if (job.provisional_paints == 1
            && first_present_at_first_paint == 0)
            first_present_at_first_paint = job.provisional_first_present_us;
        paints_before_commit = job.provisional_paints;
        status = browser_engine_pump_navigation(engine, &quota);
    }
    (void) browser_engine_navigation_job_metrics(engine, &job);
    if (status != BROWSER_NAVIGATION_JOB_SUCCEEDED
        || paints_before_commit < minimum_paints || paints_before_commit > 2u
        || navigation->performance.streaming_preview_empty_raster_skips == 0
        || first_present_at_first_paint == 0
        || job.provisional_first_present_us
               != first_present_at_first_paint) {
        fprintf(stderr,
                "preview-refresh status=%d paints=%zu "
                "empty-skips=%zu attempts=%zu first=%llu/%llu "
                "presents=%zu error=\"%s\"\n",
                (int) status, paints_before_commit,
                navigation->performance.streaming_preview_empty_raster_skips,
                navigation->performance.streaming_preview_attempts,
                (unsigned long long) first_present_at_first_paint,
                (unsigned long long) job.provisional_first_present_us,
                present_probe.calls, browser_engine_last_error(engine));
    }
    /* Rule rejected by the raster gate, header painted, then one repaint
       that filled the first screen and so ended refreshes. */
    CHECK(status == BROWSER_NAVIGATION_JOB_SUCCEEDED
          && navigation->performance.streaming_preview_empty_raster_skips
                 >= 1
          && paints_before_commit >= minimum_paints && paints_before_commit <= 2u
          && first_present_at_first_paint != 0
          && job.provisional_first_present_us
                 == first_present_at_first_paint
          && strcmp(navigation->page.document.title,
                    "Preview refresh") == 0);
    fetch_trace_end();
    tilefinch_platform_set_services(NULL);
    CHECK(browser_engine_shutdown(engine));
    BrowserEngineMetrics metrics = {0};
    CHECK(browser_engine_metrics(engine, &metrics)
          && metrics.budget_current == 0
          && metrics.budget_active_allocations == 0);
    browser_engine_destroy(engine);
    return 0;
}

/* A first screen that lays out to nothing visible (one tall fill), then a
   200 KiB inline data block that adds no element: re-laying the same
   prefix out on every parser feed shows the same nothing. On the PSP that
   was hundreds of layouts of a large document (each from the top, plus the
   stylesheet fingerprint) and the navigation watchdog expired. Further
   attempts wait for new rendering elements or a doubled body. */
static int test_provisional_preview_empty_backoff(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.session_cache_limit = 256u * 1024u;
    config.maximum_document_bytes = 1u * MIB;
    config.tile_capacity = 4;
    config.resources.enabled = true;
    config.javascript.enabled = false;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    ProvisionalPresentProbe present_probe = {0};
    TilefinchPlatformServices present_services = {
        .context = &present_probe,
        .present_rgb565 = capture_provisional_present
    };
    tilefinch_platform_set_services(&present_services);
    NavigationSession *navigation = browser_engine_navigation(engine);
    navigation_set_stream_delivery(navigation, 2048, 0, 0, 0, 0, 0);
    BrowserNavigationJobQuota quota = {
        .load = {
            .fetch = {
                .maximum_body_bytes = 2048,
                .maximum_body_callbacks = 1,
                .maximum_time_us = 10000
            },
            .maximum_parser_body_bytes = 2048,
            .maximum_parser_time_us = 10000,
            .maximum_finalize_work_units = 8,
            .maximum_finalize_time_us = 1000
        }
    };
    CHECK(fetch_trace_replay_begin(
              TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-preview-empty-backoff",
              error, sizeof(error))
          && browser_engine_begin_navigation_url(
                 engine, "https://preview-empty-backoff.test/document",
                 512u * 1024u, 1000, true));
    BrowserNavigationJobStatus status = BROWSER_NAVIGATION_JOB_PENDING;
    for (size_t pumps = 0;
         pumps < 4096 && status == BROWSER_NAVIGATION_JOB_PENDING;
         pumps++) {
        status = browser_engine_pump_navigation(engine, &quota);
    }
    size_t attempts = navigation->performance.streaming_preview_attempts;
    size_t empty = navigation->performance.streaming_preview_empty_raster_skips;
    if (status != BROWSER_NAVIGATION_JOB_SUCCEEDED || empty == 0
        || attempts > 8) {
        fprintf(stderr,
                "preview-empty-backoff status=%d attempts=%zu empty=%zu "
                "error=\"%s\"\n", (int) status, attempts, empty,
                browser_engine_last_error(engine));
    }
    /* About one attempt per doubling of the body (8 KiB .. 216 KiB), not
       four per 16 KiB (more than fifty before the backoff). */
    CHECK(status == BROWSER_NAVIGATION_JOB_SUCCEEDED
          && empty >= 1 && attempts <= 8
          && strcmp(navigation->page.document.title,
                    "Empty first screen") == 0
          && navigation->page.layout.count != 0);
    fetch_trace_end();
    tilefinch_platform_set_services(NULL);
    CHECK(browser_engine_shutdown(engine));
    BrowserEngineMetrics metrics = {0};
    CHECK(browser_engine_metrics(engine, &metrics)
          && metrics.budget_current == 0
          && metrics.budget_active_allocations == 0);
    browser_engine_destroy(engine);
    return 0;
}

/* A large script-free page commits with only its top screens laid out
   (no whole-document layout or image walk before commit); page idle work
   then completes the layout, identical to a synchronous build. */
static const DrawCommand *provisional_commit_text(const LayoutDocument *layout,
                                                   const char *text)
{
    size_t length = strlen(text);
    for (size_t i = 0; i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (command->type == DRAW_TEXT && command->text_length == length
            && memcmp(command->text, text, length) == 0) return command;
    }
    return NULL;
}

typedef struct {
    char extension_phase[48];
    char completion_phase[48];
    /* When set, the first checkpoint inside a running completion pages the
       committed page there, as the PSP supervisor does for a page press. */
    BrowserEngine *page_during_completion;
    size_t completion_checkpoints;
    bool paged;
    int paged_to;
    bool servable_announced;
} ProvisionalPhaseRecorder;

/* Remembers which phase each provisional-layout step ran under. */
static bool record_provisional_phase(void *context, const char *phase,
                                     size_t completed_work_units)
{
    ProvisionalPhaseRecorder *recorder = context;
    /* These phases borrow the style/render shell, not an outer layout
       completion checkpoint from which committed-page scrolling is safe. */
    if (phase != NULL && (strncmp(phase, "render-", 7u) == 0
        || strcmp(phase, "style-prepare") == 0)) return true;
    BrowserEngine *engine = recorder->page_during_completion;
    if (engine != NULL
        && browser_engine_layout_completion_running(engine)) {
        recorder->completion_checkpoints++;
        if (!recorder->paged
            && browser_engine_completion_scroll_page(engine, 1)) {
            recorder->paged = true;
            const NavigationEntry *entry =
                navigation_current(browser_engine_navigation(engine));
            recorder->paged_to = entry == NULL ? -1 : entry->scroll_y;
        }
    }
    if (phase != NULL && completed_work_units != 0
        && strcmp(phase, "page-scroll-servable") == 0)
        recorder->servable_announced = true;
    if (phase == NULL || completed_work_units == 0
        || strncmp(phase, "optional-layout", 15) != 0) return true;
    snprintf(recorder->completion_phase,
             sizeof(recorder->completion_phase), "%s", phase);
    return true;
}

/* The frontend half of the bounded focus rule
   (browser_engine_settle_bounded_layout): a focus move the controller
   proves confined to the bounded layout's region is answered from it;
   every other input, and find, completes the layout first, so it answers
   exactly as from the complete layout. */
static bool bounded_focus_engine_focused(BrowserEngine *engine,
                                         const char *id)
{
    NavigationSession *navigation = browser_engine_navigation(engine);
    lxb_dom_node_t *node = test_reader_find_id(
        lxb_dom_interface_node(navigation->page.document.html), id);
    static const lxb_char_t marker[] = "data-tilefinch-focus";
    return node != NULL && lxb_dom_element_has_attribute(
        lxb_dom_interface_element(node), marker, sizeof(marker) - 1u);
}

/* A scroll press that cannot move the page (a page shorter than the
   screen, or one already at its edge) succeeds but reports no change, so the
   frontend owes no frame; a press that moves reports a change and the next
   frame shows it. */
static int test_scroll_noop_reports_unchanged(void)
{
    puts("test: a scroll press at the page's edge owes no frame");
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.tile_capacity = 24;
    config.resources.enabled = false;
    config.javascript.enabled = false;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error,
                                                  sizeof(error));
    static const char short_page[] =
        "<!doctype html><meta name=viewport content='width=device-width'>"
        "<body style='margin:0'><p>Nothing to scroll</p>";
    CHECK(engine != NULL
          && browser_engine_commit_html(engine, "https://noop.test/",
                                        short_page, strlen(short_page), true)
          && browser_engine_render_frame(engine, NULL));
    const NavigationSession *navigation = browser_engine_navigation(engine);
    const TileCache *render = browser_engine_render_metrics_view(engine);
    size_t pixels = 0;
    uint64_t shown = frame_checksum(
        browser_engine_framebuffer(engine, &pixels), pixels);
    size_t frames = render->frames_rendered;
    uint64_t shell = browser_engine_render_shell_serial(engine);
    static const struct { BrowserScrollRequest request; int amount; }
        presses[] = {
            {BROWSER_SCROLL_PAGE, 1}, {BROWSER_SCROLL_PAGE, -1},
            {BROWSER_SCROLL_BY, 40}, {BROWSER_SCROLL_BY, -40},
            {BROWSER_SCROLL_EDGE, 1}, {BROWSER_SCROLL_EDGE, 0}
        };
    for (size_t at = 0; at < sizeof(presses) / sizeof(presses[0]); at++) {
        bool changed = true;
        CHECK(browser_engine_scroll(engine, presses[at].request,
                                    presses[at].amount, &changed)
              && !changed
              && navigation_current(navigation)->scroll_y == 0);
    }
    /* No damage either: nothing rendered, the frame is the one shown. */
    CHECK(render->frames_rendered == frames
          && browser_engine_render_shell_serial(engine) == shell
          && !browser_engine_render_frame_pending(engine)
          && frame_checksum(browser_engine_framebuffer(engine, &pixels),
                            pixels) == shown);
    /* The per-kind calls keep reporting success. */
    CHECK(browser_engine_scroll_page(engine, 1));

    static char long_page[16384];
    size_t used = (size_t) snprintf(long_page, sizeof(long_page),
        "<!doctype html><meta name=viewport content='width=device-width'>"
        "<style>body{margin:0}p{margin:0;height:20px}</style>");
    for (unsigned i = 0; i < 100; i++)
        used += (size_t) snprintf(long_page + used, sizeof(long_page) - used,
                                  "<p>Line %u</p>", i);
    CHECK(used < sizeof(long_page)
          && browser_engine_commit_html(engine, "https://noop.test/long",
                                        long_page, used, true)
          && browser_engine_render_frame(engine, NULL));
    shown = frame_checksum(browser_engine_framebuffer(engine, &pixels),
                           pixels);
    bool changed = false;
    CHECK(browser_engine_scroll(engine, BROWSER_SCROLL_PAGE, 1, &changed)
          && changed && navigation_current(navigation)->scroll_y > 0
          && browser_engine_render_frame(engine, NULL)
          && frame_checksum(browser_engine_framebuffer(engine, &pixels),
                            pixels) != shown);
    CHECK(browser_engine_scroll(engine, BROWSER_SCROLL_EDGE, 1, &changed)
          && changed && browser_engine_render_frame(engine, NULL));
    int bottom = navigation_current(navigation)->scroll_y;
    frames = render->frames_rendered;
    CHECK(browser_engine_scroll(engine, BROWSER_SCROLL_PAGE, 1, &changed)
          && !changed && navigation_current(navigation)->scroll_y == bottom
          && render->frames_rendered == frames
          && !browser_engine_render_frame_pending(engine));
    CHECK(browser_engine_scroll(engine, BROWSER_SCROLL_BY, -20, &changed)
          && changed && navigation_current(navigation)->scroll_y < bottom);
    browser_engine_destroy(engine);
    return 0;
}

/* Scheduling is distinct from preparing tiles. Hiding a page or retiring
   its shell must withdraw the request even before the first raster slice. */
static int test_scheduled_page_paint(void)
{
    BrowserConfig config;
    browser_config_init(&config, NULL);
    config.resources.enabled = false;
    config.javascript.enabled = false;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    static const char page[] = "<body style='background:red'>Page";
    CHECK(engine && browser_engine_schedule_page_paint(engine, true, true)
          == BROWSER_PAINT_UNAVAILABLE);
    CHECK(browser_engine_commit_html(engine, "https://paint.test/", page,
                                     sizeof(page) - 1, true));
    CHECK(browser_engine_schedule_page_paint(engine, true, true) == BROWSER_PAINT_RUNNABLE
          && browser_engine_page_paint_pending(engine)
          && !browser_engine_render_frame_pending(engine));
    CHECK(browser_engine_paint_scheduled_page(engine, 8000, 0, NULL)
          == BROWSER_RENDER_JOB_PENDING && browser_engine_render_frame_pending(engine));
    CHECK(browser_engine_schedule_page_paint(engine, false, false) == BROWSER_PAINT_UNAVAILABLE
          && !browser_engine_page_paint_pending(engine)
          && !browser_engine_render_frame_pending(engine));
    CHECK(browser_engine_schedule_page_paint(engine, true, false) == BROWSER_PAINT_CLEAN);
    TilefinchCancellation cancel;
    tilefinch_cancellation_init(&cancel);
    tilefinch_cancellation_request(&cancel);
    CHECK(browser_engine_schedule_page_paint(engine, true, true) == BROWSER_PAINT_RUNNABLE
          && browser_engine_paint_scheduled_page(engine, 8000, 1, &cancel)
             == BROWSER_RENDER_JOB_CANCELLED && !browser_engine_page_paint_pending(engine));
    CHECK(browser_engine_schedule_page_paint(engine, true, true) == BROWSER_PAINT_RUNNABLE
          && browser_engine_commit_html(engine, "https://paint.test/new", page,
                                        sizeof(page) - 1, true)
          && !browser_engine_page_paint_pending(engine));
    const TileCache *render = browser_engine_render_metrics_view(engine);
    size_t frames = render->frames_rendered;
    CHECK(browser_engine_schedule_page_paint(engine, true, true) == BROWSER_PAINT_RUNNABLE
          && browser_engine_schedule_page_paint(engine, true, true) == BROWSER_PAINT_RUNNABLE);
    for (unsigned n = 0; n < 64 && browser_engine_page_paint_pending(engine); ++n)
        CHECK(browser_engine_paint_scheduled_page(engine, 8000, 2, NULL) >= BROWSER_RENDER_JOB_PENDING);
    CHECK(!browser_engine_page_paint_pending(engine) && render->frames_rendered == frames + 1);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

static int test_bounded_focus_frontend_settles(void)
{
    puts("test: frontend input settles a bounded focus layout unless "
         "the move is proven inside its region");
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.tile_capacity = 4;
    config.resources.enabled = false;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.javascript.heap_limit = test_small_realm_bytes(
        NULL, TEST_SMALL_REALM_MARGIN_BYTES + 64u * 1024u);
    static char page[16384];
    size_t used = (size_t) snprintf(page, sizeof(page),
        "<!doctype html><meta name=viewport content='width=device-width'>"
        "<style>body{margin:0}input{display:block;height:20px;margin:0}"
        ".hint{display:none;height:17px}input:focus+.hint{display:block}"
        "p{margin:0;height:20px}</style>"
        "<input id=a><div class=hint>A</div><input id=b><div class=hint>B"
        "</div><input id=c><div class=hint>C</div>");
    for (unsigned i = 0; i < 150; i++)
        used += (size_t) snprintf(page + used, sizeof(page) - used,
                                  "<p>Paragraph %u</p>", i);
    used += (size_t) snprintf(page + used, sizeof(page) - used,
        "<input id=late><script>var ready=1;</script>");
    CHECK(used < sizeof(page));
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error,
                                                  sizeof(error));
    CHECK(engine != NULL
          && browser_engine_commit_html(engine, "https://bounded.test/",
                                        page, used, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    CHECK(navigation->page.runtime != NULL);
    /* The first move (from no focus) relayouts against a complete layout:
       nothing to settle, and its relayout is bounded. */
    CHECK(browser_engine_focus_move(engine, true)
          && bounded_focus_engine_focused(engine, "a")
          && navigation_bounded_focus_region_end(navigation) != 0);
    /* The next input lies inside the region: answered without settling. */
    size_t settles = navigation->performance.bounded_focus_input_settles;
    CHECK(browser_engine_focus_move(engine, true)
          && bounded_focus_engine_focused(engine, "b")
          && navigation->performance.bounded_focus_input_settles == settles
          && navigation_bounded_focus_region_end(navigation) != 0);
    CHECK(browser_engine_focus_direction(engine, CONTROLLER_FOCUS_DOWN)
          && bounded_focus_engine_focused(engine, "c")
          && navigation->performance.bounded_focus_input_settles == settles
          && navigation_bounded_focus_region_end(navigation) != 0);
    /* The next control lies past the cut: the move completes the layout
       first, then lands where the complete layout puts it. */
    CHECK(browser_engine_focus_move(engine, true)
          && bounded_focus_engine_focused(engine, "late")
          && navigation->performance.bounded_focus_input_settles
                 == settles + 1u);
    /* Scrolling reads the page's extent: settled first. (The move back
       from #late lays out down to where #late was; the next is bounded.) */
    CHECK(browser_engine_focus_node(engine, test_reader_find_id(
              lxb_dom_interface_node(navigation->page.document.html), "a"))
          && browser_engine_focus_node(engine, test_reader_find_id(
              lxb_dom_interface_node(navigation->page.document.html), "b"))
          && navigation_bounded_focus_region_end(navigation) != 0);
    settles = navigation->performance.bounded_focus_input_settles;
    CHECK(browser_engine_scroll_page(engine, 1)
          && navigation->performance.bounded_focus_input_settles
                 == settles + 1u
          && !navigation->page.layout_provisional);
    /* Find matches text past the cut: completed first. */
    CHECK(browser_engine_scroll_to_edge(engine, false)
          && browser_engine_focus_node(engine, test_reader_find_id(
              lxb_dom_interface_node(navigation->page.document.html), "c"))
          && navigation_bounded_focus_region_end(navigation) != 0);
    BrowserFindSnapshot snapshot;
    CHECK(browser_engine_find_begin(engine, "Paragraph 149", &snapshot)
          && snapshot.match_count == 1
          && !navigation->page.layout_provisional);
    browser_engine_find_clear(engine);
    /* Navigating away while a completion is pending drops it. */
    CHECK(browser_engine_scroll_to_edge(engine, false)
          && browser_engine_focus_node(engine, test_reader_find_id(
              lxb_dom_interface_node(navigation->page.document.html), "a"))
          && browser_engine_focus_node(engine, test_reader_find_id(
              lxb_dom_interface_node(navigation->page.document.html), "b"))
          && navigation_bounded_focus_region_end(navigation) != 0);
    static const char next_page[] = "<!doctype html><p>next</p>";
    CHECK(browser_engine_commit_html(engine, "https://bounded.test/next",
                                     next_page, strlen(next_page), true)
          && !navigation->page.layout_provisional
          && navigation_bounded_focus_region_end(navigation) == 0);
    browser_engine_destroy(engine);
    return 0;
}

/* Author mutations pending over a bounded focus layout (a task changed
   the DOM and the relayout of the next runtime turn has not run): the
   completion waits for them, so input that settles publishes them first
   instead of being dropped, find never answers from the bounded layout,
   and idle work does not stop at the waiting completion. */
static bool record_bounded_pending_phase(void *context, const char *phase,
                                         size_t completed_work_units)
{
    unsigned *completion_checkpoints = context;
    if (phase != NULL && completed_work_units != 0
        && strncmp(phase, "optional-layout", 15) == 0)
        (*completion_checkpoints)++;
    return true;
}

static bool bounded_pending_mutation(BrowserEngine *engine,
                                     const char *source)
{
    NavigationSession *navigation = browser_engine_navigation(engine);
    return script_runtime_evaluate_diagnostic(navigation->page.runtime,
               source, "<bounded-pending>",
               &navigation->page.script_result)
        && script_runtime_has_pending_mutations(navigation->page.runtime);
}

static int test_bounded_focus_pending_mutations_settle(void)
{
    puts("test: input over a bounded focus layout with pending author "
         "mutations publishes them and completes, not refused");
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.tile_capacity = 4;
    config.resources.enabled = false;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    /* The realm size is not what this test exercises. This page's
       bootstrap (150 ids) ends within about 10 KiB of 2 MiB, so a few KiB
       of bootstrap growth made the commit fail before any focus work. */
    config.javascript.heap_limit = 3u * MIB;
    static char page[16384];
    size_t used = (size_t) snprintf(page, sizeof(page),
        "<!doctype html><meta name=viewport content='width=device-width'>"
        "<style>body{margin:0}input{display:block;height:20px;margin:0}"
        ".hint{display:none;height:17px}input:focus+.hint{display:block}"
        "p{margin:0;height:20px}</style>"
        "<input id=a><div class=hint>A</div><input id=b><div class=hint>B"
        "</div><input id=c><div class=hint>C</div>");
    for (unsigned i = 0; i < 150; i++)
        used += (size_t) snprintf(page + used, sizeof(page) - used,
                                  "<p id=p%u>Paragraph %u</p>", i, i);
    used += (size_t) snprintf(page + used, sizeof(page) - used,
        "<input id=late><script>var ready=1;</script>");
    CHECK(used < sizeof(page));
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error,
                                                  sizeof(error));
    bool loaded = engine != NULL
        && browser_engine_commit_html(engine, "https://bounded.test/", page, used, true);
    if (!loaded) fprintf(stderr, "bounded pending: initial commit refused (%s)\n",
        engine == NULL ? error : browser_engine_last_error(engine));
    CHECK(loaded);
    NavigationSession *navigation = browser_engine_navigation(engine);
    CHECK(navigation->page.runtime != NULL);

    /* A page-down settles: the pending change is published, the layout
       completed, and the press moves the page. */
    CHECK(browser_engine_focus_move(engine, true)
          && navigation_bounded_focus_region_end(navigation) != 0);
    CHECK(bounded_pending_mutation(engine,
        "document.getElementById('p3').setAttribute('data-x','1')"));
    const NavigationEntry *entry = navigation_current(navigation);
    int scroll_before = entry == NULL ? -1 : entry->scroll_y;
    bool paged = browser_engine_scroll_page(engine, 1);
    entry = navigation_current(navigation);
    if (!paged)
        fprintf(stderr, "bounded pending: page-down refused (%s)\n",
                browser_engine_last_error(engine));
    CHECK(paged && !navigation->page.layout_provisional
          && !script_runtime_has_pending_mutations(navigation->page.runtime)
          && entry != NULL && entry->scroll_y > scroll_before);

    /* Find over a bounded layout whose completion waits: never answered
       from the bounded layout's first screens. */
    CHECK(browser_engine_scroll_to_edge(engine, false)
          && browser_engine_focus_move(engine, true)
          && navigation_bounded_focus_region_end(navigation) != 0);
    CHECK(bounded_pending_mutation(engine,
        "document.getElementById('p4').setAttribute('data-x','1')"));
    BrowserFindSnapshot snapshot;
    CHECK(browser_engine_find_begin(engine, "Paragraph 149", &snapshot));
    if (snapshot.match_count != 1)
        fprintf(stderr, "bounded pending: find saw %zu matches\n",
                (size_t) snapshot.match_count);
    CHECK(snapshot.match_count == 1 && !navigation->page.layout_provisional);
    browser_engine_find_clear(engine);

    /* Idle work: the waiting completion does not stop the turn before the
       later steps (tiles and the rest). */
    CHECK(browser_engine_scroll_to_edge(engine, false)
          && browser_engine_focus_move(engine, true)
          && navigation_bounded_focus_region_end(navigation) != 0);
    CHECK(bounded_pending_mutation(engine,
        "document.getElementById('p5').setAttribute('data-x','1')"));
    unsigned completion_checkpoints = 0;
    TilefinchPlatformServices services = {
        .context = &completion_checkpoints,
        .cooperate = record_bounded_pending_phase };
    tilefinch_platform_set_services(&services);
    bool visual = false;
    (void) browser_engine_run_idle_work(engine, &visual);
    tilefinch_platform_set_services(NULL);
    if (completion_checkpoints != 0)
        fprintf(stderr, "bounded pending: idle stopped at the waiting "
                "completion\n");
    CHECK(completion_checkpoints == 0 && navigation->page.layout_provisional);

    /* A completion the budget refuses: find refuses rather than matching
       only the bounded layout's first screens, and so does a settled
       press, with an error saying why. */
    CHECK(browser_engine_scroll_page(engine, 1)
          && browser_engine_scroll_to_edge(engine, false)
          && browser_engine_focus_node(engine, test_reader_find_id(
              lxb_dom_interface_node(navigation->page.document.html), "a"))
          && browser_engine_focus_node(engine, test_reader_find_id(
              lxb_dom_interface_node(navigation->page.document.html), "b"))
          && navigation_bounded_focus_region_end(navigation) != 0);
    tilefinch_test_faults()->refuse_next_layout_completion = true;
    bool found = browser_engine_find_begin(engine, "Paragraph 149",
                                           &snapshot);
    tilefinch_test_faults()->refuse_next_layout_completion = false;
    if (found)
        fprintf(stderr, "bounded refused: find answered %zu matches\n",
                (size_t) snapshot.match_count);
    CHECK(!found && navigation->page.layout_provisional);
    browser_engine_find_clear(engine);
    tilefinch_test_faults()->refuse_next_layout_completion = true;
    paged = browser_engine_scroll_page(engine, 1);
    tilefinch_test_faults()->refuse_next_layout_completion = false;
    CHECK(!paged && strstr(browser_engine_last_error(engine),
                           "could not be completed") != NULL);
    browser_engine_destroy(engine);
    return 0;
}

static int test_large_static_page_commits_provisionally(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.session_cache_limit = 256u * 1024u;
    config.maximum_document_bytes = 1u * MIB;
    config.tile_capacity = 4;
    config.resources.enabled = true;
    config.javascript.enabled = false;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    NavigationSession *navigation = browser_engine_navigation(engine);
    CHECK(fetch_trace_replay_begin(
              TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-provisional-commit",
              error, sizeof(error))
          && browser_engine_begin_navigation_url(
                 engine, "https://provisional-commit.test/document",
                 256u * 1024u, 1000, true));
    BrowserNavigationJobStatus status = BROWSER_NAVIGATION_JOB_PENDING;
    for (size_t pumps = 0;
         pumps < 4096 && status == BROWSER_NAVIGATION_JOB_PENDING;
         pumps++) {
        status = browser_engine_pump_navigation(engine, NULL);
    }
    CHECK(status == BROWSER_NAVIGATION_JOB_SUCCEEDED
          && navigation->page.document.node_count >= 3000
          && navigation->page.runtime == NULL);
    int limit = navigation->page.layout.content_limit_y;
    CHECK(navigation->page.layout_provisional
          && limit > 0 && navigation->page.layout.height > limit
          && provisional_commit_text(&navigation->page.layout, "para")
          && !provisional_commit_text(&navigation->page.layout, "899")
          && navigation->performance.provisional_relayouts == 1);
    /* A reader at the bottom of the provisional extent waits for the next
       screens: that step runs under its own phase, which a frontend does
       not cancel for further scrolling down. */
    int bottom = navigation->page.layout.height
        - navigation->viewport.css_height;
    CHECK(!navigation_layout_completion_awaited(navigation)
          && navigation_set_scroll(navigation, bottom)
          && navigation_layout_completion_awaited(navigation));
    ProvisionalPhaseRecorder recorder = {0};
    TilefinchPlatformServices recording = {
        .context = &recorder, .cooperate = record_provisional_phase };
    tilefinch_platform_set_services(&recording);
    for (size_t turns = 0;
         turns < 64 && navigation->performance.provisional_extensions == 0;
         turns++) {
        bool visual_changed = false;
        (void) browser_engine_run_idle_work(engine, &visual_changed);
    }
    snprintf(recorder.extension_phase, sizeof(recorder.extension_phase),
             "%s", recorder.completion_phase);
    CHECK(navigation->performance.provisional_extensions == 1
          && navigation->page.layout.content_limit_y > limit
          && strcmp(recorder.extension_phase,
                    "optional-layout-extension-awaited") == 0
          && !navigation_layout_completion_awaited(navigation));
    CHECK(navigation_set_scroll(navigation, 0));
    /* A page press while the rest of the layout is built pages the page
       already shown and does not cancel that work: the completion
       finishes in one attempt and keeps the reader where the press left
       them. */
    recorder.page_during_completion = engine;
    int limit_before_adoption = navigation->page.layout.content_limit_y;
    size_t cancellations = navigation->performance.provisional_cancellations;
    bool any_visual_changed = false;
    for (size_t turns = 0;
         turns < 64 && navigation_layout_completion_pending(navigation);
         turns++) {
        bool visual_changed = false;
        (void) browser_engine_run_idle_work(engine, &visual_changed);
        any_visual_changed |= visual_changed;
    }
    tilefinch_platform_set_services(NULL);
    CHECK(strcmp(recorder.completion_phase,
                 "optional-layout-completion") == 0);
    const NavigationEntry *paged_entry = navigation_current(navigation);
    CHECK(recorder.completion_checkpoints > 0 && recorder.paged
          && recorder.paged_to > 0 && any_visual_changed
          && navigation->performance.provisional_cancellations
                 == cancellations
          && paged_entry != NULL
          && paged_entry->scroll_y == recorder.paged_to);
    CHECK(!browser_engine_completion_scroll_page(engine, 1)
          && !browser_engine_completion_raster_step(engine, true));
    /* Adoption repaints from the old limit down: the page background and
       the boxes spanning the limit grew, but the screens above it (where
       the reader is) keep their tiles. */
    if (!(navigation->relayout_damage_valid
          && navigation->relayout_damage_top >= limit_before_adoption - 64))
        fprintf(stderr, "adoption damage top=%d limit=%d\n",
                navigation->relayout_damage_top, limit_before_adoption);
    CHECK(limit_before_adoption > 0 && navigation->relayout_damage_valid
          && navigation->relayout_damage_top >= limit_before_adoption - 64);
    CHECK(!navigation->page.layout_provisional
          && navigation->page.layout.content_limit_y == 0
          && provisional_commit_text(&navigation->page.layout, "899")
          && navigation->performance.provisional_completions == 1);
    /* A provisional relayout of the completed page (an image batch's
       publication) is built beside it: a press pages the committed page at
       the build's checkpoints, and the rebuilt screens keep that position. */
    CHECK(navigation_set_scroll(navigation, 0));
    ProvisionalPhaseRecorder relayout_recorder = {0};
    relayout_recorder.page_during_completion = engine;
    TilefinchPlatformServices relayout_recording = {
        .context = &relayout_recorder,
        .cooperate = record_provisional_phase };
    uint64_t preview_threshold = navigation->relayout_preview_threshold_us;
    navigation->relayout_preview_threshold_us = 0;
    tilefinch_platform_set_services(&relayout_recording);
    bool relaid_out = navigation_relayout(navigation);
    tilefinch_platform_set_services(NULL);
    navigation->relayout_preview_threshold_us = preview_threshold;
    paged_entry = navigation_current(navigation);
    CHECK(relaid_out && relayout_recorder.servable_announced
          && relayout_recorder.paged && relayout_recorder.paged_to > 0
          && paged_entry != NULL
          && paged_entry->scroll_y == relayout_recorder.paged_to
          && navigation->page.layout_provisional
          && !navigation->committed_layout_servable
          && !browser_engine_completion_scroll_page(engine, 1));
    for (size_t turns = 0;
         turns < 64 && navigation_layout_completion_pending(navigation);
         turns++) {
        bool visual_changed = false;
        (void) browser_engine_run_idle_work(engine, &visual_changed);
    }
    CHECK(!navigation->page.layout_provisional);
    size_t completed_count = navigation->page.layout.count;
    int completed_height = navigation->page.layout.height;
    /* The same page relaid out synchronously. */
    navigation->relayout_preview_threshold_us = UINT64_MAX;
    CHECK(navigation_relayout(navigation)
          && navigation->page.layout.count == completed_count
          && navigation->page.layout.height == completed_height);
    fetch_trace_end();
    CHECK(browser_engine_shutdown(engine));
    BrowserEngineMetrics metrics = {0};
    CHECK(browser_engine_metrics(engine, &metrics)
          && metrics.budget_current == 0
          && metrics.budget_active_allocations == 0);
    browser_engine_destroy(engine);
    return 0;
}

/* A streamed article becomes interactive once its first screens commit.
   Refusing the idle completion must leave those screens and the live form
   intact, not substitute a blank page or the original markup value. */
static int test_article_initial_stream_layout_pressure(void)
{
    static const char url[] = "https://article.test/story";
    static const char head[] =
        "<!doctype html><html><head><meta name=viewport "
        "content='width=device-width'><title>Field notes</title></head>"
        "<body style='margin:0'><h1 style='height:40px;margin:0'>Field notes</h1>"
        "<div style='height:120px'>Welcome</div>"
        "<form method=post action='/notes'>"
        "<input id=q name=note aria-label='Note' "
        "style='display:block;width:200px;height:24px;margin:0'>"
        "<p><button id=send>Send</button></p></form>"
        "<p><a id=next href='/next'>Next chapter</a></p><article>";
    static const char paragraph[] =
        "<p>River observations and a line of field notes.</p>";
    static const char tail[] =
        "<p>End of field notes.</p></article></body></html>";
    enum { PARAGRAPHS = 1600 };
    size_t length = sizeof(head) - 1u + PARAGRAPHS * (sizeof(paragraph) - 1u)
        + sizeof(tail) - 1u;
    char *html = malloc(length + 1u);
    CHECK(html != NULL);
    memcpy(html, head, sizeof(head) - 1u);
    size_t offset = sizeof(head) - 1u;
    for (size_t i = 0; i < PARAGRAPHS; i++) {
        memcpy(html + offset, paragraph, sizeof(paragraph) - 1u);
        offset += sizeof(paragraph) - 1u;
    }
    memcpy(html + offset, tail, sizeof(tail));
    char directory[128], error[256] = {0};
    bool replay_written = write_document_replay(
        directory, url, html, length, 200, "");
    free(html);
    CHECK(replay_written);

    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.maximum_document_bytes = 256u * 1024u;
    config.resources.enabled = true;
    config.javascript.enabled = false;
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    ProvisionalPresentProbe article_present = {0};
    TilefinchPlatformServices article_services = {
        .context = &article_present, .present_rgb565 = capture_provisional_present
    };
    tilefinch_platform_set_services(&article_services);
    NavigationSession *navigation = browser_engine_navigation(engine);
    navigation_set_stream_delivery(navigation, 512, 0, 0, 0, 0, 0);
    BrowserNavigationJobQuota quota = {
        .load = {
            .fetch = { .maximum_body_bytes = 512,
                       .maximum_body_callbacks = 1,
                       .maximum_time_us = 10000 },
            .maximum_parser_body_bytes = 512,
            .maximum_parser_time_us = 10000,
            .maximum_finalize_work_units = 8,
            .maximum_finalize_time_us = 1000
        }
    };
    CHECK(fetch_trace_replay_begin(directory, error, sizeof(error))
          && browser_engine_begin_navigation_url(
                 engine, url, 256u * 1024u, 1000, true));
    BrowserNavigationJobStatus status = BROWSER_NAVIGATION_JOB_PENDING;
    bool focused_early = false;
    ControllerAction action = {0};
    for (size_t pumps = 0;
         pumps < 8192 && status == BROWSER_NAVIGATION_JOB_PENDING; pumps++) {
        status = browser_engine_pump_navigation(engine, &quota);
        BrowserProvisionalViewport viewport = {0};
        BrowserNavigationJobMetrics metrics = {0};
        if (!focused_early && status == BROWSER_NAVIGATION_JOB_PENDING
            && browser_engine_provisional_viewport(engine, &viewport)
            && viewport.complete
            && browser_engine_navigation_job_metrics(engine, &metrics)
            && !metrics.load.response_received
            && metrics.load.body_bytes < length) {
            const PageOutline *preview_outline = browser_engine_page_outline(engine);
            CHECK(preview_outline && preview_outline->partial && preview_outline->count
                  && !strcmp(preview_outline->rows[0].text, "Field notes"));
            CHECK(browser_engine_scroll_provisional_by(engine, 30)
                  && browser_engine_provisional_activate(
                         engine, true, 20, 140, &action)
                         == BROWSER_PREVIEW_ACTIVATION_DEFERRED
                  && action.type == CONTROLLER_ACTION_NONE
                  && !browser_engine_take_deferred_activation(engine)
                  && !browser_engine_insert_text(engine, "early", 5));
            focused_early = true;
        }
    }
    fetch_trace_end();
    remove_large_youtube_replay(directory);
    bool activation = browser_engine_take_deferred_activation(engine);
    BrowserNavigationJobMetrics job = {0};
    (void) browser_engine_navigation_job_metrics(engine, &job);
    if (!focused_early || !activation || !navigation->page.layout_provisional)
        fprintf(stderr, "article preview early=%d activation=%d provisional=%d paints=%zu checks=%zu "
                "attempts=%zu pressure=%zu loaded=%zu/%zu\n",
                focused_early, activation, navigation->page.layout_provisional,
                job.provisional_paints,
                navigation->performance.streaming_preview_checks,
                navigation->performance.streaming_preview_attempts,
                navigation->performance.streaming_preview_pressure_skips,
                job.load.body_bytes, length);
    CHECK(focused_early && status == BROWSER_NAVIGATION_JOB_SUCCEEDED);
    CHECK(!browser_engine_jump_to_heading(engine, 0));
    browser_engine_release_outline(engine);
    lxb_dom_node_t *root =
        lxb_dom_interface_node(navigation->page.document.html);
    lxb_dom_node_t *field = test_reader_find_id(root, "q");
    CHECK(field != NULL
          && navigation->page.layout_provisional
          && activation
          && controller_focused_node(browser_engine_controller(engine)) == field);
    CHECK(navigation_current(navigation)->scroll_y == 30);
    CHECK(browser_engine_insert_text(engine, "river", 5)
          && browser_engine_scroll_by(engine, 90)
          && browser_engine_render_frame(engine, NULL)
          && navigation->page.layout_provisional);
    int scroll = navigation_current(navigation)->scroll_y;
    size_t pixels = 0;
    const uint16_t *frame = browser_engine_framebuffer(engine, &pixels);
    CHECK(scroll > 0 && frame != NULL && pixels > 0);
    uint64_t before = frame_checksum(frame, pixels);
    int limit_y = navigation->page.layout.content_limit_y;

    Budget *budget = navigation->budget;
    size_t original_limit = budget->limit;
    size_t failures_before = budget->failure_count;
    budget->limit = budget->current;
    bool visual_changed = false;
    bool idle_ok = browser_engine_run_idle_work(engine, &visual_changed);
    budget->limit = original_limit;
    CHECK(idle_ok && !visual_changed && budget->failure_count > failures_before
          && navigation->page.layout_completion_failures == 1
          && navigation->page.layout_provisional
          && navigation->page.layout.content_limit_y == limit_y
          && navigation_current(navigation)->scroll_y == scroll
          && strcmp(navigation->page.document_url, url) == 0
          && controller_focused_node(browser_engine_controller(engine)) == field
          && !browser_engine_take_deferred_activation(engine)
          && browser_engine_render_frame(engine, NULL));
    frame = browser_engine_framebuffer(engine, &pixels);
    CHECK(frame != NULL && frame_checksum(frame, pixels) == before);

    char value[32];
    CHECK(browser_engine_text_value(engine, value, sizeof(value), NULL)
          && strcmp(value, "river") == 0
          && browser_engine_insert_text(engine, " bank", 5)
          && browser_engine_text_value(engine, value, sizeof(value), NULL)
          && strcmp(value, "river bank") == 0
          && browser_engine_focus_node(engine, test_reader_find_id(root, "send"))
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_FORM_SUBMIT
          && strcmp(action.method, "POST") == 0
          && strcmp(action.url, "https://article.test/notes") == 0
          && strcmp(controller_action_body(&action), "note=river+bank") == 0
          && browser_engine_focus_node(engine, test_reader_find_id(root, "next"))
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_NAVIGATE
          && strcmp(action.url, "https://article.test/next") == 0);
    static const char next[] = "<!doctype html><title>Next chapter</title>"
                               "<h1>River mouth</h1>";
    CHECK(write_document_replay(directory, action.url, next,
                                sizeof(next) - 1u, 200, "")
          && fetch_trace_replay_begin(directory, error, sizeof(error))
          && browser_engine_execute_action(engine, &action, 4096, 1000));
    fetch_trace_end();
    remove_large_youtube_replay(directory);
    CHECK(strcmp(navigation->page.document.title, "Next chapter") == 0);
    CHECK(browser_engine_shutdown(engine));
    tilefinch_platform_set_services(NULL);
    BrowserEngineMetrics metrics = {0};
    CHECK(browser_engine_metrics(engine, &metrics)
          && metrics.budget_current == 0
          && metrics.budget_active_allocations == 0);
    browser_engine_destroy(engine);
    return 0;
}

typedef struct {
    NavigationSession *navigation;
    size_t original_limit;
    size_t retries;
    size_t retirements;
    bool refuse_retry;
    bool clamped;
    bool retry_clamped;
    bool released;
} ArticleSectionPressure;

static bool article_section_pressure_checkpoint(void *context,
                                               const char *phase,
                                               size_t work)
{
    (void) work;
    ArticleSectionPressure *pressure = context;
    NavigationSession *nav = pressure->navigation;
    if (pressure->clamped
        && ((!pressure->refuse_retry
             && nav->performance.mutation_layout_pressure_retries > pressure->retries)
            || nav->performance.mutation_layout_script_retirements > pressure->retirements)) {
        nav->budget->limit = pressure->original_limit;
        pressure->released = true;
    } else if (pressure->refuse_retry && !pressure->retry_clamped
               && nav->performance.mutation_layout_pressure_retries > pressure->retries
               && strcmp(phase, "layout") == 0) {
        nav->budget->limit = nav->budget->current;
        pressure->retry_clamped = true;
    } else if (!pressure->clamped && strcmp(phase, "layout") == 0) {
        nav->budget->limit = nav->budget->current;
        pressure->clamped = true;
    }
    return true;
}

static bool article_section_delay_replay(const char *directory)
{
    char path[256];
    snprintf(path, sizeof(path), "%s/0000.meta", directory);
    char *meta = read_test_file(path, NULL);
    const char *line = meta == NULL ? NULL : strstr(meta, "async-delay-pumps=0\n");
    FILE *file = line == NULL ? NULL : fopen(path, "wb");
    bool ok = file != NULL
        && fwrite(meta, 1, (size_t) (line - meta), file) == (size_t) (line - meta)
        && fputs("async-delay-pumps=24\n", file) >= 0
        && fputs(line + sizeof("async-delay-pumps=0\n") - 1u, file) >= 0
        && fputs("redirect-origin-tainted=0\n", file) >= 0;
    if (file != NULL && fclose(file) != 0) ok = false;
    free(meta);
    return ok;
}

/* Unlike the inert main-resource preview, this page already owns its form
   when its script requests a later section. The section arrives after the
   reader types; its first replacement layout must fail, and the ordinary
   pressure retry must leave both article and draft usable. */
static int test_article_async_section_layout_pressure(bool refuse_retry)
{
    static const char base[] = "https://article.test/story";
    static const char section_url[] = "https://article.test/section";
    static const char section[] = "Estuary field observations";
    static const char head[] =
        "<!doctype html><meta name=viewport content='width=device-width'>"
        "<title>River journal</title><h1>River journal</h1>"
        "<div id=panel style='height:120px;overflow:auto'>Introduction"
        "<div style='height:400px'>Section index</div></div>"
        "<form method=post action='/notes'>"
        "<input id=q name=note aria-label='Note'><button id=send>Send</button>"
        "</form><p><a id=next href='/next'>Next chapter</a></p><article>";
    static const char row[] = "<p>Existing article paragraph.</p>";
    static const char tail[] = "</article><section id=later></section>";
    enum { ROWS = 220 };
    char html[sizeof(head) + ROWS * (sizeof(row) - 1u) + sizeof(tail)];
    memcpy(html, head, sizeof(head) - 1u);
    size_t end = sizeof(head) - 1u;
    for (size_t i = 0; i < ROWS; i++, end += sizeof(row) - 1u)
        memcpy(html + end, row, sizeof(row) - 1u);
    memcpy(html + end, tail, sizeof(tail));
    char directory[128], error[256] = {0};
    CHECK(write_document_replay(directory, section_url, section,
                                sizeof(section) - 1u, 200, "")
          && article_section_delay_replay(directory)
          && fetch_trace_replay_begin_response_keyed(directory, error,
                                                      sizeof(error)));
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.resources.enabled = true;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.relayout_preview_threshold_us = UINT64_MAX;
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL && browser_engine_commit_html(
              engine, base, html, end + sizeof(tail) - 1u, true));
    NavigationSession *nav = browser_engine_navigation(engine);
    ScriptRuntime *runtime = nav->page.runtime;
    lxb_dom_node_t *root = lxb_dom_interface_node(nav->page.document.html);
    lxb_dom_node_t *field = test_reader_find_id(root, "q");
    CHECK(runtime != NULL && browser_engine_focus_node(engine, field)
          && script_runtime_evaluate_diagnostic(runtime,
                 "globalThis.pocSummary='section-pending';"
                 "fetch('/section').then(r=>r.text()).then(s=>{"
                 "document.getElementById('later').textContent=s;"
                 "globalThis.pocSummary='section-ready'})"
                 ".catch(e=>{globalThis.pocSummary='section-error:'+e})",
                 "<request-article-section>", &nav->page.script_result));
    ScriptRunnableState runnable = {0};
    for (size_t i = 0; i < 8 && runnable.requests_in_flight == 0; i++)
        CHECK(browser_engine_advance_runtime(engine, 16, 8, NULL)
              && script_runtime_runnable_state(runtime, &runnable));
    if (runnable.requests_in_flight != 1u)
        fprintf(stderr, "article request did not wait: pending=%zu ready=%zu %s\n",
                runnable.requests_in_flight, runnable.responses_ready,
                nav->page.script_result.summary);
    CHECK(runnable.requests_in_flight == 1u && runnable.responses_ready == 0u);
    lxb_dom_node_t *panel = test_reader_find_id(root, "panel");
    CHECK(panel && layout_scroll_node(&nav->page.layout, panel, 0, 47));
    CHECK(browser_engine_insert_text(engine, "long", 4)
          && browser_engine_scroll_by(engine, 90)
          && browser_engine_render_frame(engine, NULL)
          && script_runtime_runnable_state(runtime, &runnable)
          && runnable.requests_in_flight == 1u && runnable.responses_ready == 0u);
    int scroll = navigation_current(nav)->scroll_y;
    size_t pixels = 0;
    const uint16_t *frame = browser_engine_framebuffer(engine, &pixels);
    CHECK(scroll > 0 && frame != NULL && pixels > 0);
    uint64_t before = frame_checksum(frame, pixels);

    size_t refusals = nav->budget->failure_count;
    size_t recoveries = nav->performance.mutation_layout_pressure_recoveries;
    ArticleSectionPressure pressure = {
        .navigation = nav, .original_limit = nav->budget->limit,
        .retries = nav->performance.mutation_layout_pressure_retries,
        .retirements = nav->performance.mutation_layout_script_retirements,
        .refuse_retry = refuse_retry
    };
    TilefinchPlatformServices services = {
        .context = &pressure, .cooperate = article_section_pressure_checkpoint
    };
    tilefinch_platform_set_services(&services);
    bool advanced = true;
    for (size_t i = 0; i < 128 && advanced && !pressure.released; i++)
        advanced = browser_engine_advance_runtime(engine, 16, 8, NULL);
    tilefinch_platform_set_services(NULL);
    nav->budget->limit = pressure.original_limit;
    FetchTraceReplayStats replay = {0};
    CHECK(fetch_trace_replay_stats(&replay));
    fetch_trace_end();
    remove_large_youtube_replay(directory);
    if (!advanced || !pressure.released)
        fprintf(stderr, "article section advanced=%d clamped=%d retries=%zu "
                "recoveries=%zu matched=%zu unmatched=%zu error=%s\n",
                advanced, pressure.clamped,
                nav->performance.mutation_layout_pressure_retries - pressure.retries,
                nav->performance.mutation_layout_pressure_recoveries - recoveries,
                replay.matched_request_count, replay.unmatched_request_count,
                browser_engine_last_error(engine));
    CHECK(advanced && pressure.clamped && pressure.released
          && pressure.retry_clamped == refuse_retry
          && nav->budget->failure_count - refusals >= (refuse_retry ? 2u : 1u)
          && nav->performance.mutation_layout_pressure_retries == pressure.retries + 1u
          && nav->performance.mutation_layout_pressure_recoveries
              == recoveries + (refuse_retry ? 0u : 1u)
          && nav->performance.mutation_layout_script_retirements
              == pressure.retirements + (refuse_retry ? 1u : 0u)
          && replay.matched_request_count == 1u && replay.unmatched_request_count == 0u
          && nav->page.loaded && nav->page.runtime == (refuse_retry ? NULL : runtime)
          && provisional_commit_text(&nav->page.layout, "Estuary")
          && layout_box_for_node(&nav->page.layout, panel) != NULL
          && layout_box_for_node(&nav->page.layout, panel)->scroll_y == 47
          && navigation_current(nav)->scroll_y == scroll
          && controller_focused_node(browser_engine_controller(engine)) == field
          && browser_engine_render_frame(engine, NULL));
    frame = browser_engine_framebuffer(engine, &pixels);
    CHECK(frame != NULL && frame_checksum(frame, pixels) == before);

    nav->style_rebuild_required = true;
    size_t full = nav->performance.full_relayouts;
    CHECK(navigation_relayout(nav));
    CHECK(nav->performance.full_relayouts == full + 1u);
    CHECK(layout_box_for_node(&nav->page.layout, panel) != NULL);
    CHECK(layout_box_for_node(&nav->page.layout, panel)->scroll_y == 47);
    CHECK(navigation_current(nav)->scroll_y == scroll);
    CHECK(browser_engine_render_frame(engine, NULL));
    CHECK(controller_focused_node(browser_engine_controller(engine)) == field);

    char value[32];
    ControllerAction action = {0};
    CHECK(browser_engine_text_value(engine, value, sizeof(value), NULL)
          && strcmp(value, "long") == 0
          && browser_engine_insert_text(engine, " river", 6)
          && browser_engine_focus_node(engine, test_reader_find_id(root, "send"))
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_FORM_SUBMIT
          && strcmp(action.method, "POST") == 0
          && strcmp(action.url, "https://article.test/notes") == 0
          && strcmp(controller_action_body(&action), "note=long+river") == 0
          && browser_engine_focus_node(engine, test_reader_find_id(root, "next"))
          && browser_engine_activate(engine, &action)
          && action.type == CONTROLLER_ACTION_NAVIGATE
          && strcmp(action.url, "https://article.test/next") == 0);
    static const char next[] = "<!doctype html><title>Next chapter</title>";
    CHECK(write_document_replay(directory, action.url, next,
                                sizeof(next) - 1u, 200, "")
          && fetch_trace_replay_begin(directory, error, sizeof(error))
          && browser_engine_execute_action(engine, &action, 4096, 1000));
    fetch_trace_end();
    remove_large_youtube_replay(directory);
    CHECK(strcmp(nav->page.document.title, "Next chapter") == 0
          && browser_engine_shutdown(engine));
    BrowserEngineMetrics metrics = {0};
    CHECK(browser_engine_metrics(engine, &metrics)
          && metrics.budget_current == 0 && metrics.budget_active_allocations == 0);
    browser_engine_destroy(engine);
    return 0;
}

static int test_streamed_article_keeps_input_on_layout_pressure(void)
{
    return test_article_initial_stream_layout_pressure()
        || test_article_async_section_layout_pressure(false)
        || test_article_async_section_layout_pressure(true);
}

static size_t preview_checkerboard_pixels(
    const BrowserProvisionalViewport *viewport)
{
    size_t count = 0;
    for (size_t i = 0; i < viewport->pixel_count; i++) {
        if (viewport->pixels[i] == 0xef7du || viewport->pixels[i] == 0xd69au)
            count++;
    }
    return count;
}

/* While a long page streams, the reader scrolls its preview past the laid-
   out content: every press moves at once (checkerboard where tiles or
   content are missing), bounded raster steps fill the screen, the stream
   lays out a deeper preview through the reader, and the commit keeps both
   the position and content laid out through it. */
typedef struct {
    ProvisionalPresentProbe present;
    bool refuse_band, armed;
    /* The clock, held still: previews cost nothing, so none rests (that
       is test_preview_rests_between_extensions). */
    uint64_t now_us;
} ArticleBandProbe;

static uint64_t article_band_clock_us(void *opaque)
{
    return ((ArticleBandProbe *) opaque)->now_us;
}

static bool refuse_article_band(void *opaque, const char *phase, size_t work)
{
    (void) work;
    ArticleBandProbe *probe = opaque;
    if (probe->refuse_band && !probe->armed && strcmp(phase, "navigation-images") == 0) {
        probe->armed = true;
        tilefinch_test_faults()->refuse_next_layout_context = true;
    }
    return true;
}

static int test_preview_scrolls_ahead_during_load(bool refuse_band)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.session_cache_limit = 256u * 1024u;
    config.maximum_document_bytes = 1u * MIB;
    config.tile_capacity = 4;
    config.resources.enabled = true;
    config.javascript.enabled = false;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    ArticleBandProbe probe = {
        .refuse_band = refuse_band,
        .now_us = tilefinch_platform_monotonic_time_us()
    };
    TilefinchPlatformServices present_services = {
        .context = &probe, .cooperate = refuse_article_band,
        .present_rgb565 = capture_provisional_present,
        .monotonic_time_us = article_band_clock_us
    };
    tilefinch_platform_set_services(&present_services);
    NavigationSession *navigation = browser_engine_navigation(engine);
    navigation_set_stream_delivery(navigation, 512, 0, 0, 0, 0, 0);
    BrowserNavigationJobQuota quota = {
        .load = {
            .fetch = {
                .maximum_body_bytes = 512,
                .maximum_body_callbacks = 1,
                .maximum_time_us = 10000
            },
            .maximum_parser_body_bytes = 512,
            .maximum_parser_time_us = 10000,
            .maximum_finalize_work_units = 8,
            .maximum_finalize_time_us = 1000
        }
    };
    CHECK(fetch_trace_replay_begin(
              TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-preview-scroll-ahead",
              error, sizeof(error))
          && browser_engine_begin_navigation_url(
                 engine, "https://preview-scroll-ahead.test/document",
                 256u * 1024u, 1000, true));
    BrowserProvisionalViewport viewport = {0};
    BrowserNavigationJobStatus status = BROWSER_NAVIGATION_JOB_PENDING;
    for (size_t pumps = 0;
         pumps < 4096 && status == BROWSER_NAVIGATION_JOB_PENDING
             && !browser_engine_provisional_viewport(engine, &viewport);
         pumps++) {
        status = browser_engine_pump_navigation(engine, &quota);
    }
    CHECK(status == BROWSER_NAVIGATION_JOB_PENDING && viewport.ready
          && viewport.complete && viewport.scroll_y == 0
          && viewport.content_end_y > 0 && viewport.viewport_height > 0
          && viewport.maximum_scroll_y > viewport.content_end_y
                 - viewport.viewport_height);
    int first_end = viewport.content_end_y;
    /* Page past the laid-out content: each press moves at once, with a
       checkerboard where tiles are not rasterized or content is not laid
       out yet. */
    size_t presses = 0;
    bool saw_placeholder = false;
    while (viewport.scroll_y + viewport.viewport_height <= first_end
           && presses < 16) {
        int before = viewport.scroll_y;
        size_t presents = probe.present.calls;
        CHECK(browser_engine_scroll_provisional_page(engine, 1)
              && browser_engine_provisional_viewport(engine, &viewport)
              && viewport.scroll_y > before
              && probe.present.calls == presents + 1);
        if (!viewport.complete) saw_placeholder = true;
        presses++;
    }
    CHECK(presses > 0 && saw_placeholder
          && navigation->provisional_reader_y == viewport.scroll_y
          && preview_checkerboard_pixels(&viewport) > 0);
    /* Raster steps fill the visible tiles; below the laid-out content the
       checkerboard stays. */
    size_t steps = 0;
    while (browser_engine_provisional_raster_step(engine) && steps < 64)
        steps++;
    CHECK(browser_engine_provisional_viewport(engine, &viewport)
          && viewport.complete
          && preview_checkerboard_pixels(&viewport) > 0);
    /* Parsing continues; the next preview is laid out through the reader
       and fills the rest of the screen. */
    int target = viewport.scroll_y;
    BrowserNavigationJobMetrics job = {0};
    for (size_t pumps = 0;
         pumps < 4096 && status == BROWSER_NAVIGATION_JOB_PENDING
             && browser_engine_provisional_viewport(engine, &viewport)
             && viewport.content_end_y <= first_end;
         pumps++) {
        status = browser_engine_pump_navigation(engine, &quota);
    }
    while (browser_engine_provisional_raster_step(engine)) {}
    CHECK(status == BROWSER_NAVIGATION_JOB_PENDING
          && browser_engine_provisional_viewport(engine, &viewport)
          && viewport.scroll_y == target && viewport.complete
          && viewport.content_end_y > first_end
          && viewport.content_end_y >= target + viewport.viewport_height
          && preview_checkerboard_pixels(&viewport) == 0
          && probe.present.last_checksum
                 == frame_checksum(viewport.pixels, viewport.pixel_count)
          && browser_engine_navigation_job_metrics(engine, &job)
          && job.provisional_paints >= 2
          && job.provisional_reach_px == viewport.content_end_y);
    /* Analog motion follows the stick at once: past the laid-out content
       it shows the checkerboard, and raster steps fill what is laid out. */
    int end = viewport.content_end_y;
    size_t presents = probe.present.calls;
    CHECK(browser_engine_scroll_provisional_by(
              engine, end - viewport.viewport_height / 2 - target)
          && browser_engine_provisional_viewport(engine, &viewport)
          && viewport.scroll_y == end - viewport.viewport_height / 2
          && probe.present.calls == presents + 1
          && preview_checkerboard_pixels(&viewport) > 0);
    while (browser_engine_provisional_raster_step(engine)) {}
    CHECK(browser_engine_provisional_viewport(engine, &viewport)
          && viewport.complete
          && preview_checkerboard_pixels(&viewport) > 0);
    /* Keep paging while the preview grows, then stop at a repeatable
       position with a real band of text ahead (not placeholder extent). */
    const int reading_at = 2100, screens_ahead = 6;
    int live_end = 0;
    for (size_t pumps = 0;
         pumps < 8192 && status == BROWSER_NAVIGATION_JOB_PENDING;
         pumps++) {
        if (browser_engine_provisional_viewport(engine, &viewport)
            && viewport.content_end_y > 0) {
            if (viewport.scroll_y < reading_at)
                (void) browser_engine_scroll_provisional_by(
                    engine, reading_at - viewport.scroll_y);
            live_end = viewport.content_end_y;
        }
        status = browser_engine_pump_navigation(engine, &quota);
    }
    const NavigationEntry *entry = navigation_current(navigation);
    int useful_band = reading_at + screens_ahead * navigation->viewport.css_height;
    CHECK(status == BROWSER_NAVIGATION_JOB_SUCCEEDED && entry != NULL
          && entry->scroll_y == reading_at && probe.armed == refuse_band
          && navigation->page.layout_provisional
          && live_end >= useful_band
          && (refuse_band ? navigation->page.layout.content_limit_y < useful_band
                          : navigation->page.layout.content_limit_y >= useful_band)
          && navigation->page.layout.content_limit_y >= reading_at + navigation->viewport.css_height
          && navigation->provisional_reader_y == 0
          && !browser_engine_provisional_viewport(engine, &viewport));
    if (!refuse_band) {
        /* Five page presses consume real text, without an idle extension.
           The last visible line has the same position after completion. */
        for (int i = 0; i < 5; ++i) {
            int before = entry->scroll_y;
            CHECK(browser_engine_scroll_page(engine, 1) && entry->scroll_y > before
                  && entry->scroll_y + navigation->viewport.css_height
                     <= navigation->page.layout.content_limit_y);
        }
        const DrawCommand *line = NULL;
        for (size_t i = 0; i < navigation->page.layout.count; ++i) {
            const DrawCommand *cmd = &navigation->page.layout.commands[i];
            if (cmd->type == DRAW_TEXT && cmd->text_length && cmd->y >= entry->scroll_y
                && cmd->y < entry->scroll_y + navigation->viewport.css_height
                && cmd->text[0] >= '0' && cmd->text[0] <= '9') line = cmd;
        }
        CHECK(line && line->text_length < 16);
        char number[16] = {0};
        memcpy(number, line->text, line->text_length);
        int x = line->x, y = line->y, scroll = entry->scroll_y;
        /* Ordinary idle growth still doubles. Once deep enough it also
           prepares a bounded reserve. Refusing the next build must not
           withdraw that reserve or lose the reader's position. */
        for (unsigned i = 0; i < 4 && navigation->page.layout_prefetch_start
                 < 8 * navigation->viewport.css_height; ++i) {
            int previous = navigation->page.layout_prefetch_start;
            if (!previous) previous = navigation->page.layout.content_limit_y;
            CHECK(navigation_set_scroll(navigation, previous)
                  && browser_engine_run_idle_work(engine, NULL)
                  && navigation->page.layout.content_limit_y >= 2 * previous);
        }
        int frontier = navigation->page.layout_prefetch_start;
        int band = navigation->page.layout.content_limit_y;
        CHECK(frontier >= 8 * navigation->viewport.css_height
              && band >= frontier + 5 * navigation->viewport.css_height
              && navigation_set_scroll(navigation, frontier + navigation->viewport.css_height)
              && !navigation_layout_completion_awaited(navigation));
        tilefinch_test_faults()->refuse_next_layout_completion = true;
        CHECK(browser_engine_run_idle_work(engine, NULL)
              && navigation->page.layout_completion_retry_us != 0
              && navigation->page.layout_prefetch_start == frontier
              && navigation->page.layout.content_limit_y == band
              && entry->scroll_y == frontier + navigation->viewport.css_height);
        ProvisionalPhaseRecorder during = {.page_during_completion = engine};
        TilefinchPlatformServices paging = {
            .context = &during, .cooperate = record_provisional_phase };
        tilefinch_platform_set_services(&paging);
        /* Simulate expiry of the refused pass's backoff, not a clock wait. */
        navigation->page.layout_completion_retry_us = 0;
        CHECK(browser_engine_run_idle_work(engine, NULL));
        tilefinch_platform_set_services(&present_services);
        CHECK(during.paged && during.paged_to == entry->scroll_y
              && during.paged_to > frontier + navigation->viewport.css_height
              && during.paged_to + navigation->viewport.css_height <= band
              && !navigation->page.layout_prefetch_start);
        CHECK(navigation_set_scroll(navigation, scroll)
              && navigation_complete_layout_sync(navigation) && entry->scroll_y == scroll);
        line = provisional_commit_text(&navigation->page.layout, number);
        CHECK(line && line->x == x && line->y == y);
    }
    fetch_trace_end();
    tilefinch_platform_set_services(NULL);
    CHECK(browser_engine_shutdown(engine));
    BrowserEngineMetrics metrics = {0};
    CHECK(browser_engine_metrics(engine, &metrics)
          && metrics.budget_current == 0
          && metrics.budget_active_allocations == 0);
    browser_engine_destroy(engine);
    return 0;
}

/* A reader parked at the end of the preview, as one holding R is, used to
   get a layout from the top after every couple of parser slices. Each
   extension now rests PREVIEW_POLICY_EXTENSION_REST times its cost first,
   and a pump that brings no bytes ends a rest that ran out meanwhile. The
   clock moves only when the test moves it, and by PREVIEW_REST_COST_US
   when a pump presents a preview: that is each attempt's cost. */
enum { PREVIEW_REST_COST_US = 5000 };

typedef struct {
    ProvisionalPresentProbe present;
    uint64_t now_us;
    uint64_t present_cost_us;
    /* Moves the clock on by this much at every read (0: held still). */
    uint64_t tick_us;
} PreviewRestClock;

static uint64_t preview_rest_clock_us(void *context)
{
    PreviewRestClock *clock = context;
    uint64_t now = clock->now_us;
    clock->now_us += clock->tick_us;
    return now;
}

static bool preview_rest_present(void *context, const uint16_t *pixels,
                                 size_t width, size_t height,
                                 size_t stride_pixels)
{
    PreviewRestClock *clock = context;
    clock->now_us += clock->present_cost_us;
    return capture_provisional_present(&clock->present, pixels, width,
                                       height, stride_pixels);
}

/* Parks the reader at the preview's maximum scroll (free of cost), then
   pumps once. */
static BrowserNavigationJobStatus preview_rest_pump(
    BrowserEngine *engine, const BrowserNavigationJobQuota *quota,
    PreviewRestClock *clock, bool park)
{
    BrowserProvisionalViewport viewport = {0};
    if (park && browser_engine_provisional_viewport(engine, &viewport)
        && viewport.scroll_y < viewport.maximum_scroll_y) {
        (void) browser_engine_scroll_provisional_by(
            engine, viewport.maximum_scroll_y - viewport.scroll_y);
    }
    clock->present_cost_us = PREVIEW_REST_COST_US;
    BrowserNavigationJobStatus status =
        browser_engine_pump_navigation(engine, quota);
    clock->present_cost_us = 0;
    return status;
}

static int preview_rest_end(BrowserEngine *engine)
{
    BrowserProvisionalViewport viewport = {0};
    return browser_engine_provisional_viewport(engine, &viewport)
        ? viewport.content_end_y : 0;
}

static int test_preview_rests_between_extensions(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.session_cache_limit = 256u * 1024u;
    config.maximum_document_bytes = 1u * MIB;
    config.tile_capacity = 4;
    config.resources.enabled = true;
    config.javascript.enabled = false;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    PreviewRestClock clock = {.now_us = UINT64_C(1000000)};
    TilefinchPlatformServices services = {
        .context = &clock, .monotonic_time_us = preview_rest_clock_us,
        .present_rgb565 = preview_rest_present
    };
    tilefinch_platform_set_services(&services);
    NavigationSession *navigation = browser_engine_navigation(engine);
    navigation_set_stream_delivery(navigation, 512, 0, 0, 0, 0, 0);
    BrowserNavigationJobQuota quota = {
        .load = {
            .fetch = {
                .maximum_body_bytes = 512,
                .maximum_body_callbacks = 1,
                .maximum_time_us = 10000
            },
            .maximum_parser_body_bytes = 512,
            .maximum_parser_time_us = 10000,
            .maximum_finalize_work_units = 8,
            .maximum_finalize_time_us = 1000
        }
    };
    CHECK(fetch_trace_replay_begin(
              TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-preview-scroll-ahead",
              error, sizeof(error))
          && browser_engine_begin_navigation_url(
                 engine, "https://preview-scroll-ahead.test/document",
                 256u * 1024u, 1000, true));
    BrowserNavigationJobStatus status = BROWSER_NAVIGATION_JOB_PENDING;
    for (size_t pumps = 0;
         pumps < 4096 && status == BROWSER_NAVIGATION_JOB_PENDING
             && preview_rest_end(engine) == 0;
         pumps++) {
        status = preview_rest_pump(engine, &quota, &clock, false);
    }
    const NavigationPerformance *performance = &navigation->performance;
    size_t first_attempts = performance->streaming_preview_attempts;
    int end = preview_rest_end(engine);
    CHECK(status == BROWSER_NAVIGATION_JOB_PENDING && end > 0
          && first_attempts >= 1);

    /* Parked at the end while ten slices (5 KiB) parse: the first preview's
       rest has not passed on the clock, so nothing is laid out. Before the
       rest, this was an extension every other slice. */
    for (int i = 0; i < 10; i++) {
        CHECK(preview_rest_pump(engine, &quota, &clock, true)
              == BROWSER_NAVIGATION_JOB_PENDING);
    }
    CHECK(navigation->provisional_reader_y > 0
          && performance->streaming_preview_attempts == first_attempts
          && preview_rest_end(engine) == end);
    /* The rest ends exactly REST times the attempt's cost after it. */
    clock.now_us += PREVIEW_POLICY_EXTENSION_REST * PREVIEW_REST_COST_US - 1u;
    CHECK(preview_rest_pump(engine, &quota, &clock, true)
              == BROWSER_NAVIGATION_JOB_PENDING
          && performance->streaming_preview_attempts == first_attempts);
    clock.now_us += 1u;
    CHECK(preview_rest_pump(engine, &quota, &clock, true)
              == BROWSER_NAVIGATION_JOB_PENDING
          && performance->streaming_preview_attempts == first_attempts + 1u
          && preview_rest_end(engine) > end);
    end = preview_rest_end(engine);

    /* Another 5 KiB parses during the next rest; then the server goes
       quiet. With nothing to feed, the pump asks again once the rest has
       passed, and the reader gets the deeper preview without new bytes. */
    for (int i = 0; i < 10; i++) {
        CHECK(preview_rest_pump(engine, &quota, &clock, true)
              == BROWSER_NAVIGATION_JOB_PENDING);
    }
    CHECK(performance->streaming_preview_attempts == first_attempts + 1u
          && preview_rest_end(engine) == end);
    /* Each quiet pump consumes one, delivering nothing. */
    tilefinch_test_faults()->replay_quiet_pumps = 8;
    CHECK(preview_rest_pump(engine, &quota, &clock, true)
              == BROWSER_NAVIGATION_JOB_PENDING
          && tilefinch_test_faults()->replay_quiet_pumps == 7
          && performance->streaming_preview_attempts == first_attempts + 1u);
    clock.now_us += PREVIEW_POLICY_EXTENSION_REST * PREVIEW_REST_COST_US;
    CHECK(preview_rest_pump(engine, &quota, &clock, true)
              == BROWSER_NAVIGATION_JOB_PENDING
          && tilefinch_test_faults()->replay_quiet_pumps == 6
          && performance->streaming_preview_attempts == first_attempts + 2u
          && preview_rest_end(engine) > end);
    tilefinch_test_faults()->replay_quiet_pumps = 0;

    /* The reader stays where they are; the load commits there. */
    int reader = navigation->provisional_reader_y;
    for (size_t pumps = 0;
         pumps < 8192 && status == BROWSER_NAVIGATION_JOB_PENDING;
         pumps++) {
        clock.now_us += 1000u;
        status = preview_rest_pump(engine, &quota, &clock, false);
    }
    const NavigationEntry *entry = navigation_current(navigation);
    CHECK(status == BROWSER_NAVIGATION_JOB_SUCCEEDED && entry != NULL
          && reader > 0 && entry->scroll_y == reader
          && performance->streaming_preview_attempts <= first_attempts + 4u);
    fetch_trace_end();
    tilefinch_platform_set_services(NULL);
    CHECK(browser_engine_shutdown(engine));
    BrowserEngineMetrics metrics = {0};
    CHECK(browser_engine_metrics(engine, &metrics)
          && metrics.budget_current == 0
          && metrics.budget_active_allocations == 0);
    browser_engine_destroy(engine);
    return 0;
}

/* The rest can end while a parser-blocking script's stylesheet is being
   prepared across pumps (style_prepare.inc): every such pump feeds
   nothing, so the pump's wake-up runs then too. The sheet is not current
   until the preparation finishes, and the preview's one style refresh,
   not yet spent, cannot prepare (one is running), so the attempt used to
   rebuild the whole sheet in that pump, cancelling the preparation. The
   wake-up now waits for the preparation; the sheet it prepares is the one
   the script, the next preview and the committed page use. The clock
   ticks a microsecond a read, so a pump's preparation takes few steps. */
static int test_preview_rest_waits_for_style_preparation(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.session_cache_limit = 256u * 1024u;
    config.maximum_document_bytes = 1u * MIB;
    config.tile_capacity = 4;
    config.resources.enabled = true;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.javascript.heap_limit = 3u * MIB;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    PreviewRestClock clock = {.now_us = UINT64_C(1000000)};
    TilefinchPlatformServices services = {
        .context = &clock, .monotonic_time_us = preview_rest_clock_us,
        .present_rgb565 = preview_rest_present
    };
    tilefinch_platform_set_services(&services);
    NavigationSession *navigation = browser_engine_navigation(engine);
    navigation_set_stream_delivery(navigation, 512, 0, 0, 0, 0, 0);
    BrowserNavigationJobQuota quota = {
        .load = {
            .fetch = {
                .maximum_body_bytes = 512,
                .maximum_body_callbacks = 1,
                .maximum_time_us = 10000
            },
            .maximum_parser_body_bytes = 512,
            .maximum_parser_time_us = 1,
            .maximum_finalize_work_units = 8,
            .maximum_finalize_time_us = 1000
        }
    };
    CHECK(fetch_trace_replay_begin(
              TILEFINCH_TEST_SOURCE_DIR
              "/fixtures/http-preview-rest-style-prepare",
              error, sizeof(error))
          && browser_engine_begin_navigation_url(
                 engine, "https://preview-rest-prepare.test/document",
                 256u * 1024u, 1000, true));
    BrowserNavigationJobStatus status = BROWSER_NAVIGATION_JOB_PENDING;
    for (size_t pumps = 0;
         pumps < 4096 && status == BROWSER_NAVIGATION_JOB_PENDING
             && preview_rest_end(engine) == 0;
         pumps++) {
        status = preview_rest_pump(engine, &quota, &clock, false);
    }
    const NavigationPerformance *performance = &navigation->performance;
    size_t first_attempts = performance->streaming_preview_attempts;
    /* The first preview's own sheet was prepared (in one pump: the clock
       was held still). */
    size_t prepare_pumps = performance->blocking_stylesheet_prepare_pumps;
    size_t prepared = performance->blocking_stylesheet_prepared;
    CHECK(status == BROWSER_NAVIGATION_JOB_PENDING
          && preview_rest_end(engine) > 0 && first_attempts >= 1
          && performance->blocking_stylesheet_prepare_abandoned == 0
          && performance->streaming_preview_style_refresh_attempts == 0);

    /* Parked at the end while the parser reaches the script: resting. */
    clock.tick_us = 1;
    for (size_t pumps = 0;
         pumps < 4096 && status == BROWSER_NAVIGATION_JOB_PENDING
             && performance->blocking_stylesheet_prepare_pumps
                    == prepare_pumps;
         pumps++) {
        status = preview_rest_pump(engine, &quota, &clock, true);
    }
    CHECK(status == BROWSER_NAVIGATION_JOB_PENDING
          && navigation->provisional_reader_y > 0
          && performance->blocking_stylesheet_prepare_pumps != prepare_pumps
          && performance->blocking_stylesheet_prepared == prepared
          && performance->streaming_preview_attempts == first_attempts);
    size_t refreshes = performance->streaming_preview_style_refresh_attempts;

    /* The rest ends during the preparation: nothing is attempted until it
       is done. */
    clock.now_us += 64u * PREVIEW_POLICY_EXTENSION_REST * PREVIEW_REST_COST_US;
    bool attempted = false;
    for (size_t pumps = 0;
         pumps < 100000 && status == BROWSER_NAVIGATION_JOB_PENDING
             && performance->blocking_stylesheet_prepared == prepared
             && performance->blocking_stylesheet_prepare_abandoned == 0;
         pumps++) {
        status = preview_rest_pump(engine, &quota, &clock, true);
        if (performance->blocking_stylesheet_prepared == prepared
            && (performance->streaming_preview_attempts != first_attempts
                || performance->streaming_preview_style_refresh_attempts
                       != refreshes))
            attempted = true;
    }
    CHECK(!attempted && status == BROWSER_NAVIGATION_JOB_PENDING
          && performance->blocking_stylesheet_prepared == prepared + 1u
          && performance->blocking_stylesheet_prepare_abandoned == 0
          && performance->blocking_stylesheet_prepare_pumps
                 > prepare_pumps + 100u);

    for (size_t pumps = 0;
         pumps < 100000 && status == BROWSER_NAVIGATION_JOB_PENDING;
         pumps++) {
        status = preview_rest_pump(engine, &quota, &clock, true);
    }
    CHECK(status == BROWSER_NAVIGATION_JOB_SUCCEEDED
          && performance->blocking_stylesheet_prepare_abandoned == 0
          && strcmp(navigation->page.script_result.summary,
                    "tail:rgb(64, 80, 96)") == 0);
    fetch_trace_end();
    tilefinch_platform_set_services(NULL);
    CHECK(browser_engine_shutdown(engine));
    BrowserEngineMetrics metrics = {0};
    CHECK(browser_engine_metrics(engine, &metrics)
          && metrics.budget_current == 0
          && metrics.budget_active_allocations == 0);
    browser_engine_destroy(engine);
    return 0;
}

static bool preview_focus_queue_field(BrowserEngine *engine,
                                      const BrowserNavigationJobQuota *quota,
                                      const char *url)
{
    if (!browser_engine_begin_navigation_url(
            engine, url, 256u * 1024u, 1000, true)) return false;
    BrowserNavigationJobStatus status = BROWSER_NAVIGATION_JOB_PENDING;
    BrowserProvisionalViewport viewport = {0};
    for (size_t pumps = 0;
         pumps < 4096 && status == BROWSER_NAVIGATION_JOB_PENDING
             && !browser_engine_provisional_viewport(engine, &viewport);
         pumps++) {
        status = browser_engine_pump_navigation(engine, quota);
    }
    ControllerAction action = {0};
    return status == BROWSER_NAVIGATION_JOB_PENDING
        && browser_engine_provisional_activate(engine, true, 10, 10, &action)
               == BROWSER_PREVIEW_ACTIVATION_DEFERRED;
}

static bool preview_focus_finish(BrowserEngine *engine,
                                 const BrowserNavigationJobQuota *quota)
{
    BrowserNavigationJobStatus status = BROWSER_NAVIGATION_JOB_PENDING;
    for (size_t pumps = 0;
         pumps < 8192 && status == BROWSER_NAVIGATION_JOB_PENDING; pumps++) {
        status = browser_engine_pump_navigation(engine, quota);
    }
    return status == BROWSER_NAVIGATION_JOB_SUCCEEDED;
}

typedef struct {
    NavigationProgressivePaintCallback paint;
    void *owner;
    const LayoutDocument *live;
} PreviewRefresh;

static bool remember_live_preview(void *opaque, NavigationSession *candidate,
                                  const LayoutDocument *layout)
{
    PreviewRefresh *preview = opaque;
    bool ok = preview->paint(preview->owner, candidate, layout);
    if (ok && layout && candidate->progressive_paint_retains) preview->live = layout;
    return ok;
}

/* The loading page is usable: D-pad focus moves over its visible links
   and controls with a focus ring, X on a web link hands back a navigation
   (the caller cancels this load), and a control waits for the commit,
   which keeps the focus and then asks for the activation. */
static int test_preview_focus_and_activation(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.session_cache_limit = 256u * 1024u;
    config.maximum_document_bytes = 1u * MIB;
    config.tile_capacity = 4;
    config.resources.enabled = true;
    config.javascript.enabled = false;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    ProvisionalPresentProbe present_probe = {0};
    TilefinchPlatformServices present_services = {
        .context = &present_probe,
        .present_rgb565 = capture_provisional_present
    };
    tilefinch_platform_set_services(&present_services);
    NavigationSession *navigation = browser_engine_navigation(engine);
    navigation_set_stream_delivery(navigation, 512, 0, 0, 0, 0, 0);
    BrowserNavigationJobQuota quota = {
        .load = {
            .fetch = {
                .maximum_body_bytes = 512,
                .maximum_body_callbacks = 1,
                .maximum_time_us = 10000
            },
            .maximum_parser_body_bytes = 512,
            .maximum_parser_time_us = 10000,
            .maximum_finalize_work_units = 8,
            .maximum_finalize_time_us = 1000
        }
    };
    CHECK(fetch_trace_replay_begin(
              TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-preview-links",
              error, sizeof(error))
          && browser_engine_begin_navigation_url(
                 engine, "https://preview-links.test/document",
                 256u * 1024u, 1000, true));
    BrowserProvisionalViewport viewport = {0};
    BrowserNavigationJobStatus status = BROWSER_NAVIGATION_JOB_PENDING;
    for (size_t pumps = 0;
         pumps < 4096 && status == BROWSER_NAVIGATION_JOB_PENDING
             && !browser_engine_provisional_viewport(engine, &viewport);
         pumps++) {
        status = browser_engine_pump_navigation(engine, &quota);
    }
    CHECK(status == BROWSER_NAVIGATION_JOB_PENDING && viewport.ready);
    uint64_t unfocused = frame_checksum(viewport.pixels, viewport.pixel_count);
    /* The first press focuses the first visible item: the search field. */
    ControllerAction action;
    CHECK(browser_engine_provisional_activate(engine, false, 0, 0, &action)
              == BROWSER_PREVIEW_ACTIVATION_FOCUSED
          && browser_engine_provisional_viewport(engine, &viewport)
          && frame_checksum(viewport.pixels, viewport.pixel_count)
                 != unfocused);
    /* Down to the same-page link, then a web link. */
    CHECK(browser_engine_provisional_focus_direction(
              engine, CONTROLLER_FOCUS_DOWN)
          && browser_engine_provisional_activate(
                 engine, false, 0, 0, &action)
                 == BROWSER_PREVIEW_ACTIVATION_DEFERRED
          && action.type == CONTROLLER_ACTION_NONE);
    CHECK(browser_engine_provisional_focus_direction(
              engine, CONTROLLER_FOCUS_DOWN)
          && browser_engine_provisional_activate(
                 engine, false, 0, 0, &action)
                 == BROWSER_PREVIEW_ACTIVATION_NAVIGATE
          && action.type == CONTROLLER_ACTION_NAVIGATE
          && strcmp(action.url, "https://preview-links.test/p/0") == 0
          && strcmp(action.method, "GET") == 0);
    /* X under the cursor on the search field: it waits for the page. */
    CHECK(browser_engine_provisional_activate(engine, true, 10, 10, &action)
              == BROWSER_PREVIEW_ACTIVATION_DEFERRED
          && !browser_engine_take_deferred_activation(engine));
    for (size_t pumps = 0;
         pumps < 8192 && status == BROWSER_NAVIGATION_JOB_PENDING;
         pumps++) {
        status = browser_engine_pump_navigation(engine, &quota);
    }
    ControllerTextInputInfo text = {0};
    CHECK(status == BROWSER_NAVIGATION_JOB_SUCCEEDED
          && browser_engine_take_deferred_activation(engine)
          && !browser_engine_take_deferred_activation(engine)
          && browser_engine_text_input_info(engine, &text)
          && text.editable);
    fetch_trace_end();

    /* An activation the frontend never took belongs to its page only: the
       next navigation starts without it. */
    CHECK(fetch_trace_replay_begin(
              TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-preview-links",
              error, sizeof(error))
          && browser_engine_begin_navigation_url(
                 engine, "https://preview-links.test/document",
                 256u * 1024u, 1000, true));
    status = BROWSER_NAVIGATION_JOB_PENDING;
    for (size_t pumps = 0;
         pumps < 4096 && status == BROWSER_NAVIGATION_JOB_PENDING
             && !browser_engine_provisional_viewport(engine, &viewport);
         pumps++) {
        status = browser_engine_pump_navigation(engine, &quota);
    }
    CHECK(browser_engine_provisional_activate(engine, true, 10, 10, &action)
          == BROWSER_PREVIEW_ACTIVATION_DEFERRED);
    for (size_t pumps = 0;
         pumps < 8192 && status == BROWSER_NAVIGATION_JOB_PENDING;
         pumps++) {
        status = browser_engine_pump_navigation(engine, &quota);
    }
    fetch_trace_end();
    CHECK(status == BROWSER_NAVIGATION_JOB_SUCCEEDED
          && fetch_trace_replay_begin(
                 TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-preview-links",
                 error, sizeof(error))
          && browser_engine_begin_navigation_url(
                 engine, "https://preview-links.test/document",
                 256u * 1024u, 1000, true));
    status = BROWSER_NAVIGATION_JOB_PENDING;
    for (size_t pumps = 0;
         pumps < 8192 && status == BROWSER_NAVIGATION_JOB_PENDING;
         pumps++) {
        status = browser_engine_pump_navigation(engine, &quota);
    }
    CHECK(status == BROWSER_NAVIGATION_JOB_SUCCEEDED
          && !browser_engine_take_deferred_activation(engine));
    fetch_trace_end();

    /* A field in the same row but off the left edge isn't an input target
       on the preview. The first Down must visibly focus the jump link. */
    static const char offscreen[] =
        "#q{position:absolute!important;left:-10000px!important;top:0!important}";
    PreviewRefresh refresh = {.paint = navigation->progressive_paint,
                              .owner = navigation->progressive_paint_opaque};
    CHECK(refresh.paint && navigation_set_progressive_paint_hook(navigation,
        remember_live_preview, &refresh));
    CHECK(browser_engine_set_user_css(engine, offscreen, sizeof(offscreen) - 1));
    CHECK(fetch_trace_replay_begin(
              TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-preview-links",
              error, sizeof(error))
          && browser_engine_begin_navigation_url(
                 engine, "https://preview-links.test/document",
                 256u * 1024u, 1000, true));
    for (size_t pumps = 0; pumps < 4096 &&
         !browser_engine_provisional_viewport(engine, &viewport); pumps++)
        CHECK(browser_engine_pump_navigation(engine, &quota)
              == BROWSER_NAVIGATION_JOB_PENDING);
    CHECK(browser_engine_provisional_viewport(engine, &viewport));
    unfocused = frame_checksum(viewport.pixels, viewport.pixel_count);
    CHECK(browser_engine_provisional_focus_direction(engine, CONTROLLER_FOCUS_DOWN)
          && browser_engine_provisional_viewport(engine, &viewport)
          && frame_checksum(viewport.pixels, viewport.pixel_count) != unfocused);
    /* A shorter refresh clamps back to the focused link. The very first
       frame, before another input, must already include its ring. */
    uint64_t focused = frame_checksum(viewport.pixels, viewport.pixel_count);
    CHECK(refresh.live && browser_engine_scroll_provisional_by(engine, 400)
          && browser_engine_provisional_viewport(engine, &viewport)
          && viewport.scroll_y > 48);
    LayoutDocument shorter = *refresh.live;
    shorter.height = viewport.viewport_height;
    navigation->progressive_paint_retains = true;
    CHECK(refresh.paint(refresh.owner, navigation, &shorter)
          && browser_engine_provisional_viewport(engine, &viewport)
          && viewport.scroll_y == 0
          && frame_checksum(viewport.pixels, viewport.pixel_count) == focused);
    /* Navigation owns the original retained layout, not the short copy. */
    CHECK(refresh.paint(refresh.owner, navigation, refresh.live));
    navigation->progressive_paint_retains = false;
    CHECK(navigation_set_progressive_paint_hook(navigation, refresh.paint, refresh.owner));
    CHECK(browser_engine_provisional_focus_direction(engine, CONTROLLER_FOCUS_DOWN)
          && browser_engine_provisional_activate(engine, false, 0, 0, &action)
              == BROWSER_PREVIEW_ACTIVATION_NAVIGATE
          && !strcmp(action.url, "https://preview-links.test/p/0"));
    browser_engine_cancel_navigation(engine, "preview test");
    fetch_trace_end();
    CHECK(browser_engine_set_user_css(engine, "", 0u));

    /* A synchronous local commit can also replace a streamed page. Its
       focused submit button must not inherit the previous field's X. */
    static const char target[] =
        "<!doctype html><form action=/wrong><button id=b>Submit B</button></form>";
    const char *fixture = TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-preview-links";
    const char *url = "https://preview-links.test/document";
    CHECK(fetch_trace_replay_begin(fixture, error, sizeof(error))
          && preview_focus_queue_field(engine, &quota, url)
          && preview_focus_finish(engine, &quota));
    fetch_trace_end();
    CHECK(browser_engine_commit_html(engine, "https://replacement.test/b",
                                    target, sizeof(target) - 1u, true));
    lxb_dom_node_t *root =
        lxb_dom_interface_node(navigation->page.document.html);
    CHECK(browser_engine_focus_node(engine, test_reader_find_id(root, "b"))
          && !browser_engine_take_deferred_activation(engine));

    /* A later input on the same page also supersedes the deferred X. */
    CHECK(fetch_trace_replay_begin(fixture, error, sizeof(error))
          && preview_focus_queue_field(engine, &quota, url)
          && preview_focus_finish(engine, &quota));
    fetch_trace_end();
    CHECK(browser_engine_focus_direction(engine, CONTROLLER_FOCUS_DOWN)
          && !browser_engine_take_deferred_activation(engine));

    /* Cancel before A's commit; a replacement has no deferred press. */
    CHECK(fetch_trace_replay_begin(fixture, error, sizeof(error))
          && preview_focus_queue_field(engine, &quota, url));
    browser_engine_cancel_navigation(engine, "cancelled before field commit");
    CHECK(!browser_engine_take_deferred_activation(engine));
    fetch_trace_end();
    CHECK(browser_engine_commit_html(engine, "https://replacement.test/b",
                                    target, sizeof(target) - 1u, true)
          && !browser_engine_take_deferred_activation(engine));

    tilefinch_platform_set_services(NULL);
    CHECK(browser_engine_shutdown(engine));
    BrowserEngineMetrics metrics = {0};
    CHECK(browser_engine_metrics(engine, &metrics)
          && metrics.budget_current == 0
          && metrics.budget_active_allocations == 0);
    browser_engine_destroy(engine);
    return 0;
}

static bool preview_links_replay_with_insertion(char directory[128],
    const char *url, const char *before, const char *insertion)
{
    char *body = read_test_file(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-preview-links/0000.body", NULL);
    if (body == NULL) return false;
    const char *at = strstr(body, before);
    size_t length = strlen(body) + strlen(insertion);
    char *html = at == NULL ? NULL : malloc(length + 1u);
    bool written = false;
    if (html != NULL) {
        size_t prefix = (size_t) (at - body);
        memcpy(html, body, prefix);
        memcpy(html + prefix, insertion, strlen(insertion));
        strcpy(html + prefix + strlen(insertion), at);
        written = write_document_replay(directory, url, html, length, 200, "");
    }
    free(body);
    free(html);
    return written;
}

static int test_preview_author_replaces_field(void)
{
    static const char url[] = "https://preview-removed.test/document";
    static const char script[] =
        "<script>const a=document.getElementById('q');a.remove();"
        "const b=document.createElement('button');b.id='q';"
        "b.textContent='Made later';document.body.prepend(b)</script>";
    char directory[128], error[256] = {0};
    CHECK(preview_links_replay_with_insertion(directory, url, "</body>", script));
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.resources.enabled = true;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    BrowserNavigationJobQuota quota = {
        .load = {
            .fetch = { .maximum_body_bytes = 64, .maximum_body_callbacks = 1 },
            .maximum_parser_body_bytes = 64,
            .maximum_finalize_work_units = 8
        }
    };
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL);
    NavigationSession *nav = browser_engine_navigation(engine);
    navigation_set_stream_delivery(nav, 64, 0, 0, 0, 0, 0);
    CHECK(fetch_trace_replay_begin(directory, error, sizeof(error))
          && preview_focus_queue_field(engine, &quota, url)
          && preview_focus_finish(engine, &quota));
    fetch_trace_end();
    remove_large_youtube_replay(directory);
    lxb_dom_node_t *field = test_reader_find_id(
        lxb_dom_interface_node(nav->page.document.html), "q");
    size_t name_length = 0;
    const char *name = document_element_name(field, &name_length);
    CHECK(name != NULL && name_length == 6u && memcmp(name, "button", 6u) == 0
          && !browser_engine_take_deferred_activation(engine));
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

static int test_preview_scroll_precedes_autofocus(void)
{
    static const char url[] = "https://preview-scroll.test/document";
    char directory[128], error[256] = {0};
    CHECK(preview_links_replay_with_insertion(directory, url, "<p id=\"p12\">",
        "<input id=author-focus autofocus style='display:block'>"));
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.resources.enabled = true;
    BrowserNavigationJobQuota quota = {
        .load = {
            .fetch = { .maximum_body_bytes = 512, .maximum_body_callbacks = 1 },
            .maximum_parser_body_bytes = 512,
            .maximum_finalize_work_units = 8
        }
    };
    for (unsigned mode = 0; mode < 3; mode++) {
        BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
        CHECK(engine != NULL);
        NavigationSession *navigation = browser_engine_navigation(engine);
        navigation_set_stream_delivery(navigation, 512, 0, 0, 0, 0, 0);
        CHECK(fetch_trace_replay_begin(directory, error, sizeof(error))
              && browser_engine_begin_navigation_url(engine, url,
                                               256u * 1024u, 1000, true));
        BrowserNavigationJobStatus status = BROWSER_NAVIGATION_JOB_PENDING;
        BrowserProvisionalViewport preview = {0};
        for (size_t pumps = 0;
             pumps < 4096 && status == BROWSER_NAVIGATION_JOB_PENDING
                 && !browser_engine_provisional_viewport(engine, &preview); pumps++) {
            status = browser_engine_pump_navigation(engine, &quota);
        }
        CHECK(status == BROWSER_NAVIGATION_JOB_PENDING && preview.ready);
        int expected = 0;
        if (mode != 0) {
            CHECK(browser_engine_scroll_provisional_by(engine, 100)
                  && browser_engine_provisional_viewport(engine, &preview));
            expected = preview.scroll_y;
            CHECK(expected > 0);
            if (mode == 2u) {
                CHECK(browser_engine_scroll_provisional_by(engine, -expected));
                expected = 0;
            }
        }
        CHECK(preview_focus_finish(engine, &quota));
        for (size_t turn = 0; turn < 64; turn++)
            (void) browser_engine_run_idle_work(engine, NULL);
        int actual = navigation_current(navigation)->scroll_y;
        lxb_dom_node_t *focus =
            controller_focused_node(browser_engine_controller(engine));
        if (mode == 0) {
            lxb_dom_node_t *root =
                lxb_dom_interface_node(navigation->page.document.html);
            CHECK(actual > 0 && focus == test_reader_find_id(root, "author-focus"));
        } else {
            CHECK(actual == expected && focus == NULL);
        }
        fetch_trace_end();
        CHECK(browser_engine_shutdown(engine));
        browser_engine_destroy(engine);
    }
    remove_large_youtube_replay(directory);
    return 0;
}

/* Bytes are not content: while the parser is inside a long run of inline
   <style> elements, a reader waiting at the end of the preview gets no new layout (each
   would hold the parser up for nothing); once elements close again, the
   preview follows them. The clock is held still, so no preview rests (that
   is test_preview_rests_between_extensions). */
static int test_preview_waits_out_style_run(void)
{
    enum { STYLE_START = 2221, STYLE_END = 23773 };
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.session_cache_limit = 256u * 1024u;
    config.maximum_document_bytes = 1u * MIB;
    config.tile_capacity = 4;
    config.resources.enabled = true;
    config.javascript.enabled = false;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    PreviewRestClock held = {.now_us = tilefinch_platform_monotonic_time_us()};
    TilefinchPlatformServices held_services = {
        .context = &held, .monotonic_time_us = preview_rest_clock_us
    };
    tilefinch_platform_set_services(&held_services);
    NavigationSession *navigation = browser_engine_navigation(engine);
    navigation_set_stream_delivery(navigation, 512, 0, 0, 0, 0, 0);
    BrowserNavigationJobQuota quota = {
        .load = {
            .fetch = {
                .maximum_body_bytes = 512,
                .maximum_body_callbacks = 1,
                .maximum_time_us = 10000
            },
            .maximum_parser_body_bytes = 512,
            .maximum_parser_time_us = 10000,
            .maximum_finalize_work_units = 8,
            .maximum_finalize_time_us = 1000
        }
    };
    CHECK(fetch_trace_replay_begin(
              TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-preview-style-run",
              error, sizeof(error))
          && browser_engine_begin_navigation_url(
                 engine, "https://preview-style-run.test/document",
                 256u * 1024u, 1000, true));
    BrowserProvisionalViewport viewport = {0};
    BrowserNavigationJobMetrics job = {0};
    BrowserNavigationJobStatus status = BROWSER_NAVIGATION_JOB_PENDING;
    for (size_t pumps = 0;
         pumps < 4096 && status == BROWSER_NAVIGATION_JOB_PENDING
             && !browser_engine_provisional_viewport(engine, &viewport);
         pumps++) {
        status = browser_engine_pump_navigation(engine, &quota);
    }
    CHECK(status == BROWSER_NAVIGATION_JOB_PENDING
          && browser_engine_navigation_job_metrics(engine, &job)
          && job.load.body_bytes < STYLE_START + 1024u);
    /* The reader pages to where the laid-out content ends; the lead
       already parsed is laid out for them, and then the style run starts. */
    while (browser_engine_scroll_provisional_page(engine, 1)) {}
    CHECK(navigation->provisional_reader_y > 0);
    for (size_t pumps = 0;
         pumps < 4096 && status == BROWSER_NAVIGATION_JOB_PENDING
             && job.load.body_bytes < STYLE_START + 1024u;
         pumps++) {
        status = browser_engine_pump_navigation(engine, &quota);
        CHECK(browser_engine_navigation_job_metrics(engine, &job));
        while (browser_engine_scroll_provisional_page(engine, 1)) {}
    }
    size_t paints = job.provisional_paints;
    for (size_t pumps = 0;
         pumps < 4096 && status == BROWSER_NAVIGATION_JOB_PENDING
             && job.load.body_bytes < STYLE_END;
         pumps++) {
        status = browser_engine_pump_navigation(engine, &quota);
        CHECK(browser_engine_navigation_job_metrics(engine, &job));
        if (job.load.body_bytes < STYLE_END)
            CHECK(job.provisional_paints == paints);
    }
    for (size_t pumps = 0;
         pumps < 4096 && status == BROWSER_NAVIGATION_JOB_PENDING
             && job.provisional_paints == paints;
         pumps++) {
        status = browser_engine_pump_navigation(engine, &quota);
        CHECK(browser_engine_navigation_job_metrics(engine, &job));
    }
    CHECK(status == BROWSER_NAVIGATION_JOB_PENDING
          && job.provisional_paints == paints + 1u);
    for (size_t pumps = 0;
         pumps < 8192 && status == BROWSER_NAVIGATION_JOB_PENDING;
         pumps++) {
        status = browser_engine_pump_navigation(engine, &quota);
    }
    CHECK(status == BROWSER_NAVIGATION_JOB_SUCCEEDED);
    fetch_trace_end();
    tilefinch_platform_set_services(NULL);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

/* One load of `url` from `fixture` (response-keyed when `keyed`) through
   a pending navigation job with the load preview, as the PSP app makes it
   (64-byte stream delivery so the preview paints before the end).
   `page_downs` page presses are made on the first complete preview screen;
   hinted_at_first says whether that screen offered the reading hint,
   hint_after_press whether it still did right after the presses, before
   the paged screen is rasterized. */
typedef struct {
    BrowserNavigationJobStatus status;
    BrowserNavigationJobMetrics job;
    bool previewed;
    bool hinted_at_first;
    bool hint_after_press;
    bool hint_after_load;
    unsigned pressed;
    /* The committed page's inline SVG rasters: drawn by its own load, and
       shared from the preview's table. */
    size_t page_svg_rasterized;
    size_t page_svg_preview_shared;
} ReaderScreenRun;

static int run_reader_screen_load(const char *fixture, bool keyed,
                                 const char *url, unsigned page_downs,
                                 bool night, ReaderScreenRun *run)
{
    memset(run, 0, sizeof(*run));
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.session_cache_limit = 256u * 1024u;
    config.maximum_document_bytes = 1u * MIB;
    config.tile_capacity = 4;
    config.resources.enabled = true;
    config.javascript.enabled = false;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    if (night) CHECK(browser_engine_set_forced_dark(engine, true));
    ProvisionalPresentProbe present_probe = {0};
    TilefinchPlatformServices present_services = {
        .context = &present_probe,
        .present_rgb565 = capture_provisional_present
    };
    tilefinch_platform_set_services(&present_services);
    NavigationSession *navigation = browser_engine_navigation(engine);
    navigation_set_stream_delivery(navigation, 64, 0, 0, 0, 0, 0);
    BrowserNavigationJobQuota quota = {
        .load = {
            .fetch = {
                .maximum_body_bytes = 64,
                .maximum_body_callbacks = 1,
                .maximum_time_us = 10000
            },
            .maximum_parser_body_bytes = 64,
            .maximum_parser_time_us = 10000,
            .maximum_finalize_work_units = 8,
            .maximum_finalize_time_us = 1000
        }
    };
    CHECK((keyed
               ? fetch_trace_replay_begin_response_keyed(
                     fixture, error, sizeof(error))
               : fetch_trace_replay_begin(fixture, error, sizeof(error)))
          && browser_engine_begin_navigation_url(
                 engine, url, 256u * 1024u, 1000, true));
    BrowserNavigationJobStatus status = BROWSER_NAVIGATION_JOB_PENDING;
    for (size_t pumps = 0;
         pumps < 4096 && status == BROWSER_NAVIGATION_JOB_PENDING;
         pumps++) {
        status = browser_engine_pump_navigation(engine, &quota);
        BrowserProvisionalViewport preview = {0};
        if (status != BROWSER_NAVIGATION_JOB_PENDING
            || !browser_engine_provisional_viewport(engine, &preview)
            || !preview.complete) continue;
        if (!run->previewed) {
            run->previewed = true;
            run->hinted_at_first = preview.reading_hint;
            while (run->pressed < page_downs
                   && browser_engine_scroll_provisional_page(engine, 1))
                run->pressed++;
            /* Before the paged screen is rasterized: the press itself
               retires the hint. */
            (void) browser_engine_provisional_viewport(engine, &preview);
            run->hint_after_press = preview.reading_hint;
            while (browser_engine_provisional_raster_step(engine)) {}
        }
    }
    BrowserProvisionalViewport after = {0};
    run->hint_after_load = browser_engine_provisional_viewport(engine, &after)
        && after.reading_hint;
    run->status = status;
    run->page_svg_rasterized =
        navigation->page.images.stats.inline_svg_rasterized;
    run->page_svg_preview_shared =
        navigation->page.images.stats.inline_svg_preview_reused;
    (void) browser_engine_navigation_job_metrics(engine, &run->job);
    fetch_trace_end();
    tilefinch_platform_set_services(NULL);
    CHECK(browser_engine_shutdown(engine));
    BrowserEngineMetrics metrics = {0};
    CHECK(browser_engine_metrics(engine, &metrics)
          && metrics.budget_current == 0
          && metrics.budget_active_allocations == 0);
    browser_engine_destroy(engine);
    return 0;
}

static void report_reader_screen_run(const char *label,
                                    const ReaderScreenRun *run)
{
    fprintf(stderr,
            "reader-screen %s status=%d previewed=%d hint=%d/%d/%d "
            "pressed=%u first-present=%llu first-content=%llu "
            "first-text=%llu hint-us=%llu/%llu elapsed=%llu paints=%zu "
            "page-svg=%zu/%zu\n",
            label, (int) run->status, run->previewed, run->hinted_at_first,
            run->hint_after_press, run->hint_after_load, run->pressed,
            (unsigned long long) run->job.provisional_first_present_us,
            (unsigned long long) run->job.first_content_us,
            (unsigned long long) run->job.first_text_us,
            (unsigned long long) run->job.reading_hint_shown_us,
            (unsigned long long) run->job.reading_hint_cleared_us,
            (unsigned long long) run->job.elapsed_us,
            run->job.provisional_paints, run->page_svg_rasterized,
            run->page_svg_preview_shared);
}

/* bbc.com/news's first screen (fixtures/http-preview-slot-screens
   /masthead): an inline-SVG logo in a fixed slot over a grey band, the
   first text at y=309. The first preview frame comes before the logo is
   rasterized and offers the reading hint; the logo needs no network, so
   it is rasterized into the preview on screen, well before the load ends,
   and the screen then holds content (never text). The committed page shares
   that raster rather than drawing the logo again. A page press reaches the
   first headline, still before the load ends. */
static int test_reader_screen_masthead(void)
{
    const char *fixture =
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-preview-slot-screens";
    const char *url = "https://preview-slots.test/masthead";
    ReaderScreenRun idle, paged;
    CHECK(run_reader_screen_load(fixture, true, url, 0, false, &idle) == 0);
    bool idle_ok = idle.status == BROWSER_NAVIGATION_JOB_SUCCEEDED
        && idle.previewed && !idle.hint_after_load
        && idle.job.provisional_paints >= 2
        && idle.job.provisional_first_present_us != 0
        && idle.job.reading_hint_shown_us
               == idle.job.provisional_first_present_us
        /* The logo: content in the preview, before the load's end. */
        && idle.job.first_content_us > idle.job.provisional_first_present_us
        && idle.job.first_content_us < idle.job.elapsed_us
        && idle.job.reading_hint_cleared_us == idle.job.first_content_us
        && idle.job.first_text_us == 0
        && idle.page_svg_preview_shared == 1
        && idle.page_svg_rasterized == 0;
    if (!idle_ok) report_reader_screen_run("idle", &idle);
    CHECK(idle_ok);

    CHECK(run_reader_screen_load(fixture, true, url, 1, false, &paged) == 0);
    bool paged_ok = paged.status == BROWSER_NAVIGATION_JOB_SUCCEEDED
        && paged.previewed && paged.pressed == 1
        && !paged.hint_after_press && !paged.hint_after_load
        && paged.job.first_content_us > paged.job.provisional_first_present_us
        && paged.job.first_content_us < paged.job.elapsed_us
        /* The paged screen holds the first headline, before the load
           ends; first-present stays the first frame's. */
        && paged.job.first_text_us != 0
        && paged.job.first_text_us > paged.job.first_content_us
        && paged.job.first_text_us < paged.job.elapsed_us;
    if (!paged_ok) report_reader_screen_run("paged", &paged);
    CHECK(paged_ok);
    return 0;
}

/* The same masthead at night. The night transform maps its white header
   and light grey band to one dark colour, so the first frame, before the
   logo, is flat; the page as authored has contrast, so it is still
   presented (it used to be declined until the load ended). */
static int test_reader_screen_masthead_night(void)
{
    ReaderScreenRun night;
    CHECK(run_reader_screen_load(
              TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-preview-slot-screens",
              true, "https://preview-slots.test/masthead", 0, true,
              &night) == 0);
    bool ok = night.status == BROWSER_NAVIGATION_JOB_SUCCEEDED
        && night.previewed && !night.hint_after_load
        && night.job.provisional_first_present_us != 0
        && night.job.reading_hint_shown_us
               == night.job.provisional_first_present_us
        && night.job.first_content_us > night.job.provisional_first_present_us
        && night.job.first_content_us < night.job.elapsed_us
        && night.job.first_text_us == 0
        && night.page_svg_preview_shared == 1
        && night.page_svg_rasterized == 0;
    if (!ok) report_reader_screen_run("night", &night);
    CHECK(ok);
    return 0;
}

/* Pumps the engine's pending navigation until it ends, or `pumps`
   times when that is not zero; returns the last status. */
static BrowserNavigationJobStatus masthead_share_pump(
    BrowserEngine *engine, size_t pumps)
{
    BrowserNavigationJobQuota quota = {
        .load = {
            .fetch = {
                .maximum_body_bytes = 64,
                .maximum_body_callbacks = 1,
                .maximum_time_us = 10000
            },
            .maximum_parser_body_bytes = 64,
            .maximum_parser_time_us = 10000,
            .maximum_finalize_work_units = 8,
            .maximum_finalize_time_us = 1000
        }
    };
    BrowserNavigationJobStatus status = BROWSER_NAVIGATION_JOB_PENDING;
    for (size_t pump = 0; status == BROWSER_NAVIGATION_JOB_PENDING
         && pump < (pumps != 0 ? pumps : 4096); pump++)
        status = browser_engine_pump_navigation(engine, &quota);
    return status;
}

/* The committed masthead page holds the logo raster it shares with the
   loading preview: its pixels and its one SVG entry. */
static bool masthead_share_page_logo(const NavigationSession *navigation)
{
    const ImageResources *images = &navigation->page.images;
    for (size_t i = 0; i < images->count; i++) {
        const ImageResource *item = &images->items[i];
        if (document_node_is_tag(item->node, LXB_TAG_SVG))
            return item->pixels != NULL && item->owns_pixels
                && item->shared_svg_raster && item->pixel_body != NULL
                && item->pixel_body->data == item->pixels
                && item->pixel_body->references == 1;
    }
    return false;
}

/* The shared logo raster across the ways a load ends: a load cancelled at
   every step of the way (before the preview drew the logo, after, and
   inside the commit's image load), the committed page then replaced by
   another and restored with Back, all ending with nothing left in the
   budget. */
static int test_reader_screen_masthead_share_lifetimes(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.session_cache_limit = 256u * 1024u;
    config.maximum_document_bytes = 1u * MIB;
    config.tile_capacity = 4;
    config.resources.enabled = true;
    config.javascript.enabled = false;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    CHECK(engine != NULL);
    NavigationSession *navigation = browser_engine_navigation(engine);
    navigation_set_stream_delivery(navigation, 64, 0, 0, 0, 0, 0);
    CHECK(fetch_trace_replay_begin_response_keyed(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-preview-slot-screens",
        error, sizeof(error)));
    const char *masthead = "https://preview-slots.test/masthead";
    /* A load cancelled after each number of pumps, until one finishes
       first; the cancelled loads leave the previous page (none, then the
       committed masthead) as it was. */
    size_t cancelled = 0;
    bool finished = false, committed = false, intact = true;
    for (size_t pumps = 1; pumps < 4096 && !finished; pumps++) {
        CHECK(browser_engine_begin_navigation_url(
            engine, masthead, 256u * 1024u, 1000, true));
        BrowserNavigationJobStatus status =
            masthead_share_pump(engine, pumps);
        if (status == BROWSER_NAVIGATION_JOB_PENDING) {
            browser_engine_cancel_navigation(engine, "test cancel");
            cancelled++;
            intact = intact
                && (!committed || masthead_share_page_logo(navigation));
            continue;
        }
        finished = status == BROWSER_NAVIGATION_JOB_SUCCEEDED;
        committed = finished;
    }
    bool first_shared = finished
        && navigation->page.images.stats.inline_svg_preview_reused == 1
        && navigation->page.images.stats.inline_svg_rasterized == 0
        && masthead_share_page_logo(navigation);
    /* Cancel each step of a second load over the committed page. */
    size_t over_page = 0;
    bool second_finished = false;
    for (size_t pumps = 1; finished && pumps < 4096 && !second_finished;
         pumps++) {
        CHECK(browser_engine_begin_navigation_url(
            engine, masthead, 256u * 1024u, 1000, true));
        if (masthead_share_pump(engine, pumps)
                == BROWSER_NAVIGATION_JOB_PENDING) {
            browser_engine_cancel_navigation(engine, "test cancel");
            over_page++;
            intact = intact && masthead_share_page_logo(navigation);
        } else {
            second_finished = true;
        }
    }
    /* Another page replaces it; Back restores it, sharing again. */
    bool replaced = second_finished
        && browser_engine_begin_navigation_url(
               engine, "https://preview-slots.test/pixel", 256u * 1024u,
               1000, true)
        && masthead_share_pump(engine, 0) == BROWSER_NAVIGATION_JOB_SUCCEEDED;
    bool restored = replaced
        && browser_engine_begin_navigation_history(
               engine, false, 256u * 1024u, 1000)
        && masthead_share_pump(engine, 0) == BROWSER_NAVIGATION_JOB_SUCCEEDED
        && masthead_share_page_logo(navigation);
    bool ok = finished && first_shared && cancelled != 0 && intact
        && second_finished && over_page != 0 && replaced && restored;
    if (!ok)
        fprintf(stderr, "masthead-share finished=%d shared=%d cancelled=%zu "
                "intact=%d second=%d over-page=%zu replaced=%d "
                "restored=%d page-svg=%zu/%zu\n", finished, first_shared,
                cancelled, intact, second_finished, over_page, replaced,
                restored, navigation->page.images.stats.inline_svg_rasterized,
                navigation->page.images.stats.inline_svg_preview_reused);
    fetch_trace_end();
    CHECK(browser_engine_shutdown(engine));
    BrowserEngineMetrics metrics = {0};
    CHECK(browser_engine_metrics(engine, &metrics)
          && metrics.budget_current == 0
          && metrics.budget_active_allocations == 0);
    browser_engine_destroy(engine);
    CHECK(ok);
    return 0;
}

/* A first screen with text (fixtures/http-stream-preview): no hint, and
   the first preview frame is first-present, first-content and first-text
   alike. */
static int test_reader_screen_text_first(void)
{
    ReaderScreenRun run;
    CHECK(run_reader_screen_load(
              TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-stream-preview",
              false, "https://stream-preview.test/document", 0, false,
              &run) == 0);
    bool ok = run.status == BROWSER_NAVIGATION_JOB_SUCCEEDED
        && run.previewed && !run.hinted_at_first && !run.hint_after_load
        && run.job.reading_hint_shown_us == 0
        && run.job.reading_hint_cleared_us == 0
        && run.job.provisional_first_present_us != 0
        && run.job.first_content_us == run.job.provisional_first_present_us
        && run.job.first_text_us == run.job.provisional_first_present_us;
    if (!ok) report_reader_screen_run("text", &run);
    CHECK(ok);
    return 0;
}

static int test_scrollable_provisional_navigation(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 16u * MIB;
    config.session_cache_limit = 256u * 1024u;
    config.maximum_document_bytes = 1u * MIB;
    config.tile_capacity = 4;
    config.resources.enabled = true;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.javascript.heap_limit =
        test_small_realm_bytes(NULL, TEST_SMALL_REALM_MARGIN_BYTES);
    config.javascript.maximum_total_bytes = 64u * 1024u;
    config.javascript.maximum_file_bytes = 32u * 1024u;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, error, sizeof(error));
    static const char incumbent[] =
        "<!doctype html><title>Stable incumbent</title>"
        "<body style='margin:0;background:#fff'>rollback-safe";
    CHECK(engine != NULL
          && browser_engine_commit_html(
                 engine, "https://stable.test/", incumbent,
                 sizeof(incumbent) - 1, true)
          && browser_engine_render_frame(engine, NULL));
    size_t pixels = 0;
    const uint16_t *frame = browser_engine_framebuffer(engine, &pixels);
    uint64_t incumbent_hash = frame_checksum(frame, pixels);
    ProvisionalPresentProbe present_probe = {0};
    TilefinchPlatformServices present_services = {
        .context = &present_probe,
        .present_rgb565 = capture_provisional_present
    };
    tilefinch_platform_set_services(&present_services);
    NavigationSession *navigation = browser_engine_navigation(engine);
    navigation_set_stream_delivery(
        navigation, 64, 0, 0, 0, 0, 0);

    BrowserNavigationJobQuota quota = {
        .load = {
            .fetch = {
                .maximum_body_bytes = 64,
                .maximum_body_callbacks = 1,
                .maximum_time_us = 10000
            },
            .maximum_parser_body_bytes = 64,
            .maximum_parser_time_us = 10000,
            .maximum_finalize_work_units = 8,
            .maximum_finalize_time_us = 1000
        }
    };
    CHECK(fetch_trace_replay_begin(
              TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-stream-preview",
              error, sizeof(error))
          && browser_engine_begin_navigation_url(
                 engine, "https://stream-preview.test/document",
                 4096, 1000, true));
    BrowserProvisionalViewport provisional = {0};
    BrowserNavigationJobMetrics job = {0};
    BrowserNavigationJobStatus status = BROWSER_NAVIGATION_JOB_PENDING;
    for (size_t pumps = 0;
         pumps < 128 && status == BROWSER_NAVIGATION_JOB_PENDING
             && !browser_engine_provisional_viewport(
                    engine, &provisional);
         pumps++) {
        status = browser_engine_pump_navigation(engine, &quota);
    }
    if (status != BROWSER_NAVIGATION_JOB_PENDING
        || !provisional.ready || provisional.maximum_scroll_y <= 0) {
        (void) browser_engine_navigation_job_metrics(engine, &job);
        fprintf(stderr,
                "provisional pending=%d ready=%d end=%d scroll=%d/%d "
                "paints=%zu bytes=%zu stream=%zu/%zu/%zu partial=%zu/%zu "
                "budget=%zu/%zu status=%d error=\"%s\"\n",
                status == BROWSER_NAVIGATION_JOB_PENDING,
                provisional.ready, provisional.content_end_y,
                provisional.scroll_y, provisional.maximum_scroll_y,
                job.provisional_paints, job.provisional_bytes,
                navigation->performance.streaming_preview_checks,
                navigation->performance.streaming_preview_attempts,
                navigation->performance.streaming_preview_paints,
                navigation->performance.partial_layouts,
                navigation->performance.partial_paints,
                browser_engine_budget(engine)->current,
                browser_engine_budget(engine)->limit,
                (int) status, browser_engine_last_error(engine));
    }
    CHECK(status == BROWSER_NAVIGATION_JOB_PENDING
          && provisional.ready
          && provisional.pixels != NULL
          && provisional.pixel_count == 480u * 272u
          && provisional.scroll_y == 0
          && provisional.content_end_y > 0
          && provisional.maximum_scroll_y > 0);
    CHECK(navigation->performance.progressive_preview_y_limit
              == navigation->viewport.css_height
                   + navigation->viewport.css_height / 2);
    uint64_t provisional_top_hash =
        frame_checksum(provisional.pixels, provisional.pixel_count);
    CHECK(present_probe.calls == 1
          && present_probe.last_checksum == provisional_top_hash);
    CHECK(browser_engine_scroll_provisional_page(engine, 1)
          && browser_engine_provisional_viewport(engine, &provisional)
          && provisional.scroll_y > 0
          && provisional.scroll_y <= provisional.maximum_scroll_y
          && frame_checksum(
                 provisional.pixels, provisional.pixel_count)
                 != provisional_top_hash);
    CHECK(present_probe.calls >= 2
          && present_probe.last_checksum
                 == frame_checksum(
                        provisional.pixels, provisional.pixel_count));
    job = (BrowserNavigationJobMetrics) {0};
    CHECK(browser_engine_navigation_job_metrics(engine, &job)
          && job.provisional_paints >= 1
          && job.provisional_scrolls == 1
          && job.provisional_bytes >= 480u * 272u * sizeof(uint16_t));
    browser_engine_cancel_navigation(engine, "provisional rollback test");
    CHECK(browser_engine_navigation_status(engine)
              == BROWSER_NAVIGATION_JOB_CANCELLED
          && !browser_engine_provisional_viewport(engine, &provisional)
          && strcmp(navigation->page.document.title,
                    "Stable incumbent") == 0
          && present_probe.last_checksum == incumbent_hash
          && browser_engine_render_frame(engine, NULL));
    frame = browser_engine_framebuffer(engine, &pixels);
    CHECK(frame_checksum(frame, pixels) == incumbent_hash);
    fetch_trace_end();

    CHECK(fetch_trace_replay_begin(
              TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-stream-preview",
              error, sizeof(error))
          && browser_engine_begin_navigation_url(
                 engine, "https://stream-preview.test/document",
                 4096, 1000, true));
    memset(&provisional, 0, sizeof(provisional));
    status = BROWSER_NAVIGATION_JOB_PENDING;
    bool pressed = false;
    for (size_t pumps = 0;
         pumps < 256 && status == BROWSER_NAVIGATION_JOB_PENDING;
         pumps++) {
        status = browser_engine_pump_navigation(engine, &quota);
        if (!pressed
            && browser_engine_provisional_viewport(engine, &provisional))
            pressed = browser_engine_scroll_provisional_page(engine, 1);
        while (browser_engine_provisional_raster_step(engine)) {}
    }
    const NavigationEntry *entry = navigation_current(navigation);
    CHECK(status == BROWSER_NAVIGATION_JOB_SUCCEEDED
          && entry != NULL
          && entry->scroll_y > 0
          && strcmp(navigation->page.document.title,
                    "Streaming preview") == 0
          && !browser_engine_provisional_viewport(engine, &provisional)
          && browser_engine_render_frame(engine, NULL)
          && browser_engine_navigation_job_metrics(engine, &job)
          && job.provisional_scroll_y == entry->scroll_y);
    int committed_scroll = entry->scroll_y;
    frame = browser_engine_framebuffer(engine, &pixels);
    uint64_t enabled_hash = frame_checksum(frame, pixels);
    fetch_trace_end();
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);

    config.progressive_first_paint = false;
    engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL);
    navigation = browser_engine_navigation(engine);
    navigation_set_stream_delivery(
        navigation, 64, 0, 0, 0, 0, 0);
    CHECK(fetch_trace_replay_begin(
              TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-stream-preview",
              error, sizeof(error))
          && browser_engine_begin_navigation_url(
                 engine, "https://stream-preview.test/document",
                 4096, 1000, true));
    status = BROWSER_NAVIGATION_JOB_PENDING;
    for (size_t pumps = 0;
         pumps < 256 && status == BROWSER_NAVIGATION_JOB_PENDING;
         pumps++) {
        status = browser_engine_pump_navigation(engine, &quota);
    }
    CHECK(status == BROWSER_NAVIGATION_JOB_SUCCEEDED
          && navigation_set_scroll(navigation, committed_scroll)
          && browser_engine_render_frame(engine, NULL));
    frame = browser_engine_framebuffer(engine, &pixels);
    CHECK(frame_checksum(frame, pixels) == enabled_hash);
    fetch_trace_end();
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    tilefinch_platform_set_services(NULL);
    return 0;
}

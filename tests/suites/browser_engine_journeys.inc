/* Uses the public engine receivers and real raster jobs: a focus-node change
   alone is not evidence that the user can see the next result. */
int test_deferred_startup_journey(void)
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
    for (unsigned mutation = 0; mutation < 9; mutation++) {
        BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
        CHECK(engine != NULL && fetch_trace_replay_begin(mutation >= 7
            ? TILEFINCH_TEST_SOURCE_DIR "/tests/fixtures/http-interactive-image-failure"
            : mutation >= 4
            ? TILEFINCH_TEST_SOURCE_DIR "/tests/fixtures/http-interactive-image-order"
            : TILEFINCH_TEST_SOURCE_DIR "/tests/fixtures/http-interactive-images", error, sizeof(error)));
        CHECK(browser_engine_load_url(engine, "https://interactive-images.test/page", true));
        NavigationSession *nav = browser_engine_navigation(engine);
        CHECK(nav->page.loaded && nav->page.image_continuation_pending
            && nav->page.deferred_image_count == (mutation >= 4 && mutation < 7 ? 5u : 3u)
            && nav->page.runtime != NULL);
        lxb_dom_node_t *root = lxb_dom_interface_node(nav->page.document.html);
        lxb_dom_node_t *hero = test_reader_find_id(root, "hero");
        lxb_dom_node_t *tail = test_reader_find_id(root, "tail");
        CHECK(hero != NULL && tail != NULL
            && nav->page.images.stats.loaded == 1 /* inline SVG stays eager */
            && images_find_node(&nav->page.images, hero) == NULL
            && browser_engine_render_frame(engine, NULL)
            && browser_engine_focus_node(engine, test_reader_find_id(root, "next")));
        ControllerAction action = {0};
        CHECK(browser_engine_activate(engine, &action)
            && action.type == CONTROLLER_ACTION_NAVIGATE
            && strstr(action.url, "/next") != NULL);
        int collapsed_height = nav->page.layout.height;
        CHECK(browser_engine_focus_node(engine, test_reader_find_id(root, "toggle"))
            && browser_engine_activate(engine, &action)
            && action.type == CONTROLLER_ACTION_CONTROL
            && nav->page.layout.height > collapsed_height
            && browser_engine_render_frame(engine, NULL)
            && nav->page.image_continuation_pending);
        if (mutation == 0) {
            CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
                "globalThis.imageLoads=0;document.getElementById('hero')"
                ".addEventListener('load',()=>globalThis.imageLoads++);"
                "globalThis.startupTimer=setInterval(()=>{},1)",
                "<startup-idle-priority>", &nav->page.script_result));
            CHECK(browser_engine_advance_runtime(engine, 16, 4, NULL));
            CHECK(script_runtime_has_pending_author_work(nav->page.runtime)
                && !script_runtime_has_pending_startup_scripts(nav->page.runtime)
                && nav->page.script_result.runtime_ticks < 128u);
            CHECK(browser_engine_focus_move(engine, true)
                && browser_engine_render_frame(engine, NULL));
            /* An endless timer must not impose a 128-turn resource delay. */
            bool changed = false;
            CHECK(browser_engine_run_idle_work(engine, &changed)
                && nav->page.deferred_image_job != NULL);
            CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
                "clearInterval(startupTimer)", "<startup-idle-finished>",
                &nav->page.script_result));
        }
        if (mutation >= 7) {
            CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
                mutation == 7
                    ? "globalThis.pocSummary='none';hero.onerror=()=>pocSummary='error'"
                    /* No picture arrives to publish the failure with. */
                    : "globalThis.pocSummary='none';hero.onerror=()=>pocSummary='error';"
                      "tail.remove();last.remove()",
                "<failed-image>", &nav->page.script_result));
            for (unsigned pump = 0; nav->page.image_continuation_pending && pump < 512; pump++) {
                bool changed = false;
                (void) browser_engine_run_deferred_image_work(engine, &changed);
                CHECK(nav->page.loaded && browser_engine_focus_move(engine, true)
                    && browser_engine_render_frame(engine, NULL));
            }
            CHECK(!nav->page.image_continuation_pending
                && !image_resource_available(images_find_node(&nav->page.images, hero))
                && (mutation == 8 || image_resource_available(
                        images_find_node(&nav->page.images, tail)))
                && nav->performance.background_image_failures > 0
                && browser_engine_last_error(engine)[0] == '\0');
            for (unsigned turn = 0; turn < 3; turn++)
                CHECK(browser_engine_advance_runtime(engine, 0, 4, NULL));
            CHECK(strcmp(nav->page.script_result.summary, "error") == 0);
            goto teardown;
        }
        if (mutation >= 5) {
            /* All eager images are outside this viewport. The nearest two
               still share the bounded batch; hidden/lazy targets do not
               become eligible merely to fill it. */
            CHECK(navigation_set_scroll(nav, mutation == 5 ? 500 : 800)
                && navigation_run_deferred_image_work(nav));
            CHECK(nav->page.deferred_image_batch_count == (mutation == 5 ? 2u : 1u)
                && nav->page.deferred_image_targets[0].node == hero
                && nav->page.deferred_image_targets[1].node
                    == test_reader_find_id(root, "last"));
            /* At 800 the hero is visible and the next image is not. Keep
               that first publication independent of its offscreen peer. */
            if (mutation == 6) goto teardown;
            for (unsigned pump = 0; nav->page.image_continuation_pending
                    && pump < 512; pump++) {
                bool changed = false;
                (void) browser_engine_run_deferred_image_work(engine, &changed);
                CHECK(nav->page.loaded && browser_engine_last_error(engine)[0] == '\0');
            }
            CHECK(!nav->page.image_continuation_pending
                && nav->performance.background_images_loaded == 3u
                && nav->performance.background_image_relayouts == 0u
                && images_find_node(&nav->page.images,
                    test_reader_find_id(root, "hidden")) == NULL
                && images_find_node(&nav->page.images,
                    test_reader_find_id(root, "lazy")) == NULL
                && browser_engine_render_frame(engine, NULL));
            goto teardown;
        }
        if (mutation == 4) {
            lxb_dom_node_t *last = test_reader_find_id(root, "last");
            lxb_dom_node_t *lazy = test_reader_find_id(root, "lazy");
            lxb_dom_node_t *hidden = test_reader_find_id(root, "hidden");
            CHECK(navigation_run_deferred_image_work(nav));
            CHECK(nav->page.deferred_image_targets[0].node == tail);
            CHECK(nav->page.deferred_image_targets[1].node == last
                && nav->page.deferred_image_targets[2].node == hero);
            for (unsigned pump = 0; nav->page.image_continuation_pending && pump < 512; pump++) {
                bool changed = false;
                (void) browser_engine_run_deferred_image_work(engine, &changed);
            }
            CHECK(!nav->page.image_continuation_pending
                && image_resource_available(images_find_node(&nav->page.images, tail))
                && nav->performance.background_image_relayouts == 0);
            fprintf(stderr, "image-queue-settle: loaded=%zu relayouts=%zu rank-scans=%zu layout-us=%llu\n",
                nav->performance.background_images_loaded,
                nav->performance.background_image_relayouts,
                nav->performance.background_image_rank_scans,
                (unsigned long long) nav->performance.layout_us);
            {
                CHECK(images_find_node(&nav->page.images, hidden) == NULL
                    && images_find_node(&nav->page.images, lazy) == NULL);
                CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
                    "document.getElementById('hidden-parent').style='display:block'",
                    "<image-queue-reveal>", &nav->page.script_result));
                bool revealed = navigation_relayout(nav);
                CHECK(revealed
                    && images_find_node(&nav->page.images, hidden) == NULL
                    && images_find_node(&nav->page.images, lazy) == NULL
                    && navigation_set_scroll(nav, 1500));
                for (unsigned pump = 0; nav->page.image_continuation_pending && pump < 512; pump++) {
                    bool changed = false;
                    (void) browser_engine_run_deferred_image_work(engine, &changed);
                }
                CHECK(image_resource_available(images_find_node(&nav->page.images, hidden))
                    && image_resource_available(images_find_node(&nav->page.images, lazy)));
            }
            goto teardown;
        }
        CHECK(navigation_prioritize_deferred_image(nav, hero)
            && navigation_run_deferred_image_work(nav)
            && nav->page.deferred_image_job != NULL);
        /* Navigation/teardown must cancel a live batch without publishing
           through its borrowed DOM targets. */
        if (mutation == 3) goto teardown;
        if (mutation != 0) {
            CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
                mutation == 1 ? "document.getElementById('first').textContent=''"
                    : "document.getElementById('hero').setAttribute('src','/changed.svg')",
                "<deferred-image-mutation>", &nav->page.script_result));
            CHECK(navigation_run_deferred_image_work(nav)
                && nav->page.deferred_image_job == NULL);
        }
        for (unsigned pump = 0; nav->page.image_continuation_pending && pump < 512; pump++) {
            bool changed = false;
            (void) browser_engine_run_deferred_image_work(engine, &changed);
            CHECK(nav->page.loaded);
        }
        if (nav->page.image_continuation_pending
            || !image_resource_available(images_find_node(&nav->page.images, tail)))
            fprintf(stderr, "deferred startup mutation=%u pending=%d cursor=%zu/%zu loaded=%zu attempts=%zu failed=%zu background-fail=%zu error=%s\n",
                mutation, nav->page.image_continuation_pending,
                nav->page.deferred_image_cursor, nav->page.deferred_image_count,
                nav->page.images.stats.loaded, nav->page.images.stats.attempted,
                nav->page.images.stats.failed, nav->performance.background_image_failures,
                nav->last_error);
        CHECK(!nav->page.image_continuation_pending
            && image_resource_available(images_find_node(&nav->page.images, tail))
            && browser_engine_render_frame(engine, NULL));
        if (mutation == 0) {
            CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
                "globalThis.pocSummary=String(imageLoads)",
                "<image-publication-not-a-task>", &nav->page.script_result)
                && strcmp(nav->page.script_result.summary, "0") == 0);
            for (unsigned turn = 0; turn < 3; turn++)
                CHECK(browser_engine_advance_runtime(engine, 0, 4, NULL));
            CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
                "globalThis.pocSummary=String(imageLoads)",
                "<image-publication-task>", &nav->page.script_result)
                && strcmp(nav->page.script_result.summary, "1") == 0);
        }
        if (mutation == 1) {
            CHECK(test_reader_find_id(root, "hero") == NULL);
        } else {
            const ImageResource *image = images_find_node(&nav->page.images, hero);
            CHECK(image_resource_available(image) && image->pixels != NULL
                && image->pixels[0] == 255
                && image->pixels[1] == (mutation == 2 ? 255 : 0));
        }
teardown:
        fetch_trace_end();
        CHECK(browser_engine_shutdown(engine));
        BrowserEngineMetrics metrics = {0};
        CHECK(browser_engine_metrics(engine, &metrics)
            && metrics.budget_current == 0 && metrics.budget_active_allocations == 0);
        browser_engine_destroy(engine);
    }
    return 0;
}

/* A page whose scripts stop after it was shown (a realm out of memory, or
   stopped for Basic view) keeps its DOM, and the ordinary <img> elements
   waiting in the post-commit queue still load. The queue held the realm's
   weak node handles; once the realm was gone every target read as removed and
   the queue ended without a single request (bbc.co.uk articles: every photo
   left as alt text). A body put back over the queued nodes is planned too. */
int test_retired_realm_keeps_image_queue(void)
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
    for (unsigned variant = 0; variant < 3; variant++) {
        BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
        CHECK(engine != NULL && fetch_trace_replay_begin(
            TILEFINCH_TEST_SOURCE_DIR "/tests/fixtures/http-interactive-images",
            error, sizeof(error)));
        CHECK(browser_engine_load_url(engine, "https://interactive-images.test/page", true));
        NavigationSession *nav = browser_engine_navigation(engine);
        CHECK(nav->page.loaded && nav->page.image_continuation_pending
            && nav->page.deferred_image_count == 3u
            && nav->page.deferred_image_targets[0].weak_handle != 0
            && nav->page.runtime != NULL);
        lxb_dom_node_t *root = lxb_dom_interface_node(nav->page.document.html);
        if (variant == 1) {
            /* The realm replaces the body before it stops: the queued nodes
               are gone and the images to load are the new body's. */
            CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
                "document.getElementById('first').innerHTML="
                "'<img id=hero src=/hero.svg>'",
                "<retired-realm-rewrite>", &nav->page.script_result));
            CHECK(navigation_relayout(nav));
            root = lxb_dom_interface_node(nav->page.document.html);
        }
        lxb_dom_node_t *hero = test_reader_find_id(root, "hero");
        lxb_dom_node_t *tail = test_reader_find_id(root, "tail");
        if (variant == 2) {
            /* After the page loses script, the next screen should have its
               photo ready but the distant page tail must still wait. */
            CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
                "tail.loading='lazy';last.loading='lazy';"
                "tail.style='position:absolute;top:130vh';"
                "last.style='position:absolute;top:400vh'",
                "<retired-lazy>", &nav->page.script_result));
            CHECK(navigation_relayout(nav));
        }
        /* The relayout after a rewrite may already have found the new hero;
           the untouched tail waits in the queue either way. */
        CHECK(hero != NULL && tail != NULL
            && (variant != 0
                || images_find_node(&nav->page.images, hero) == NULL)
            && images_find_node(&nav->page.images, tail) == NULL);
        size_t attempted = nav->page.images.stats.attempted;
        navigation_record_script_stop(nav, NAVIGATION_SCRIPT_STOP_MEMORY);
        navigation_retire_current_page_scripts(nav);
        CHECK(nav->page.runtime == NULL && nav->page.loaded);
        for (unsigned pump = 0; nav->page.image_continuation_pending && pump < 512; pump++) {
            bool changed = false;
            (void) browser_engine_run_deferred_image_work(engine, &changed);
            CHECK(nav->page.loaded);
        }
        if (variant == 2) CHECK(images_find_node(&nav->page.images,
            test_reader_find_id(root, "last")) == NULL);
        if (!image_resource_available(images_find_node(&nav->page.images, hero))
            || !image_resource_available(images_find_node(&nav->page.images, tail)))
            fprintf(stderr, "retired realm images variant=%u pending=%d "
                "cursor=%zu/%zu attempted=%zu->%zu loaded=%zu\n", variant,
                nav->page.image_continuation_pending,
                nav->page.deferred_image_cursor, nav->page.deferred_image_count,
                attempted, nav->page.images.stats.attempted,
                nav->page.images.stats.loaded);
        CHECK(!nav->page.image_continuation_pending
            && image_resource_available(images_find_node(&nav->page.images, hero))
            && image_resource_available(images_find_node(&nav->page.images, tail))
            && browser_engine_render_frame(engine, NULL)
            && browser_engine_last_error(engine)[0] == '\0');
        fetch_trace_end();
        CHECK(browser_engine_shutdown(engine));
        BrowserEngineMetrics metrics = {0};
        CHECK(browser_engine_metrics(engine, &metrics)
            && metrics.budget_current == 0 && metrics.budget_active_allocations == 0);
        browser_engine_destroy(engine);
    }
    return 0;
}

typedef struct {
    size_t calls;
    size_t metadata_checkpoints;
    bool stop_before_first;
} ImageAdmissionInputProbe;

static bool image_admission_input_probe(void *opaque, const char *phase,
                                        size_t completed)
{
    ImageAdmissionInputProbe *probe = opaque;
    if (phase != NULL && strcmp(phase, "fetch-replay-prepare") == 0) {
        probe->metadata_checkpoints++;
        /* Input polling cannot turn a valid record into corrupt metadata.
           The refusal is acted on at the next admission boundary. */
        return false;
    }
    if (phase == NULL || strcmp(phase, "image-admission-boundary") != 0)
        return true;
    probe->calls++;
    return !probe->stop_before_first && completed == 0;
}

int test_deferred_image_admission_yields_to_input(void)
{
    uint16_t *reference = NULL;
    size_t reference_count = 0;
    for (unsigned lane = 0; lane < 5; lane++) {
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
        BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
        CHECK(engine != NULL && fetch_trace_replay_begin(
            TILEFINCH_TEST_SOURCE_DIR "/tests/fixtures/http-interactive-images",
            error, sizeof(error)));
        CHECK(browser_engine_load_url(engine, "https://interactive-images.test/page", true));
        NavigationSession *nav = browser_engine_navigation(engine);
        size_t attempts = nav->page.images.stats.attempted;
        size_t failures = nav->page.images.stats.failed;
        if (lane != 0) {
            bool partial = lane == 2 || lane == 4;
            ImageAdmissionInputProbe probe = {.stop_before_first = !partial};
            TilefinchPlatformServices services = {
                .context = &probe, .cooperate = image_admission_input_probe
            };
            tilefinch_platform_set_services(&services);
            bool changed = false;
            CHECK(browser_engine_run_deferred_image_work(engine, &changed));
            CHECK(probe.calls == (partial ? 2u : 1u)
                && !changed && nav->page.deferred_image_job != NULL
                && nav->page.images.stats.attempted == attempts + (partial ? 1u : 0u)
                && nav->page.images.stats.failed == failures
                && nav->performance.background_image_failures == 0
                && nav->page.deferred_image_targets[0].retry_count == 0);
            if (partial) {
                CHECK(nav->page.deferred_image_batch_count == 1u
                    && probe.metadata_checkpoints != 0);
            } else {
                CHECK(probe.metadata_checkpoints == 0);
                /* Repeated input deferral neither admits transport nor
                   consumes retry attempts. The same job remains resumable. */
                ImagePriorityLoadJob *job = nav->page.deferred_image_job;
                for (unsigned repeat = 0; repeat < 3; repeat++)
                    CHECK(browser_engine_run_deferred_image_work(engine, &changed)
                        && nav->page.deferred_image_job == job
                        && nav->page.images.stats.attempted == attempts
                        && nav->page.images.stats.failed == failures);
            }
            tilefinch_platform_set_services(NULL);
        }
        if (lane < 3) {
            for (unsigned pump = 0; nav->page.image_continuation_pending && pump < 512; pump++) {
                bool changed = false;
                (void) browser_engine_run_deferred_image_work(engine, &changed);
            }
            CHECK(!nav->page.image_continuation_pending
                && nav->performance.background_images_loaded == 3u
                && nav->performance.background_image_failures == 0
                && nav->page.images.stats.failed == failures
                && browser_engine_render_frame(engine, NULL));
            size_t count = 0;
            const uint16_t *pixels = browser_engine_framebuffer(engine, &count);
            CHECK(pixels != NULL && count != 0);
            if (reference == NULL) {
                reference = malloc(count * sizeof(*reference));
                CHECK(reference != NULL);
                memcpy(reference, pixels, count * sizeof(*reference));
                reference_count = count;
            } else {
                CHECK(count == reference_count
                    && memcmp(reference, pixels, count * sizeof(*reference)) == 0);
            }
        }
        /* Lanes 3/4 retire never/partially admitted jobs instead of resuming. */
        fetch_trace_end();
        CHECK(browser_engine_shutdown(engine));
        BrowserEngineMetrics metrics = {0};
        CHECK(browser_engine_metrics(engine, &metrics)
            && metrics.budget_current == 0 && metrics.budget_active_allocations == 0);
        browser_engine_destroy(engine);
    }
    free(reference);
    return 0;
}

/* A batch whose resources are already committed must survive a publication
   relayout that rebuilds the image table. The rebuild reloads the batch like
   every eager image instead of excluding it; excluding it would present the
   page without the batch, then refetch it (or skip it) from the prefix
   accounting. */
int test_deferred_image_publication_survives_rebuild(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.resources.enabled = true;
    config.resources.maximum_images = 12;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL && fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/tests/fixtures/http-interactive-images",
        error, sizeof(error)));
    CHECK(browser_engine_load_url(engine, "https://interactive-images.test/page", true));
    NavigationSession *nav = browser_engine_navigation(engine);
    CHECK(nav->page.loaded && nav->page.image_continuation_pending
        && nav->page.deferred_image_count == 3u && nav->page.runtime != NULL);
    lxb_dom_node_t *root = lxb_dom_interface_node(nav->page.document.html);
    lxb_dom_node_t *hero = test_reader_find_id(root, "hero");
    lxb_dom_node_t *tail = test_reader_find_id(root, "tail");
    lxb_dom_node_t *last = test_reader_find_id(root, "last");
    CHECK(hero != NULL && tail != NULL && last != NULL
        && browser_engine_render_frame(engine, NULL));
    /* Start the first batch, then queue a stylesheet removal so the
       relayout that publishes it runs as a full resource rebuild. */
    bool changed = false;
    CHECK(browser_engine_run_deferred_image_work(engine, &changed)
        && nav->page.deferred_image_job != NULL
        && nav->page.deferred_image_batch_count == 2u);
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "document.querySelector('style').remove()",
        "<image-publication-rebuild>", &nav->page.script_result));
    size_t rebuilds_before = nav->performance.mutation_resource_rebuilds;
    for (unsigned pump = 0; nav->page.image_continuation_pending && pump < 512; pump++) {
        changed = false;
        (void) browser_engine_run_deferred_image_work(engine, &changed);
        CHECK(nav->page.loaded && browser_engine_last_error(engine)[0] == '\0');
    }
    FetchTraceReplayStats stats = {0};
    CHECK(fetch_trace_replay_stats(&stats));
    fprintf(stderr, "image-publication-rebuild: loaded=%zu relayouts=%zu "
        "failures=%zu rebuilds=%zu served=%zu\n",
        nav->performance.background_images_loaded,
        nav->performance.background_image_relayouts,
        nav->performance.background_image_failures,
        nav->performance.mutation_resource_rebuilds - rebuilds_before,
        stats.served_request_count);
    CHECK(!nav->page.image_continuation_pending
        && nav->performance.mutation_resource_rebuilds == rebuilds_before + 1u
        && nav->performance.background_image_failures == 0
        && nav->performance.background_images_loaded == 3u
        && image_resource_available(images_find_node(&nav->page.images, hero))
        && image_resource_available(images_find_node(&nav->page.images, tail))
        && image_resource_available(images_find_node(&nav->page.images, last))
        && browser_engine_render_frame(engine, NULL));
    fetch_trace_end();
    CHECK(browser_engine_shutdown(engine));
    BrowserEngineMetrics metrics = {0};
    CHECK(browser_engine_metrics(engine, &metrics)
        && metrics.budget_current == 0 && metrics.budget_active_allocations == 0);
    browser_engine_destroy(engine);
    return 0;
}

static BrowserEngine *oversized_image_page(const char *fixture)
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
    config.resources.maximum_publication_work_units = 1u;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    if (engine == NULL || !fetch_trace_replay_begin(fixture, error, sizeof(error))) {
        fprintf(stderr, "oversized image page: %s\n", error);
        browser_engine_destroy(engine);
        return NULL;
    }
    if (!browser_engine_load_url(engine, "https://interactive-images.test/page", true)) {
        fetch_trace_end();
        browser_engine_destroy(engine);
        return NULL;
    }
    return engine;
}

static void oversized_image_page_drain(BrowserEngine *engine)
{
    NavigationSession *nav = browser_engine_navigation(engine);
    for (unsigned pump = 0; nav->page.image_continuation_pending && pump < 1024;
         pump++) {
        bool changed = false;
        (void) browser_engine_run_deferred_image_work(engine, &changed);
    }
}

/* A page whose layout cost more than the publication limit cannot afford a
   flow per pair of images. Images whose boxes do not depend on them are
   still loaded and painted into those boxes, with no flow at all, as on any
   other page. An image that would need a flow waits for the page's next
   one, and the queue ends there; the page stays usable either way. */
int test_deferred_images_paint_on_oversized_pages(void)
{
    BrowserEngine *engine = oversized_image_page(
        TILEFINCH_TEST_SOURCE_DIR "/tests/fixtures/http-interactive-images");
    CHECK(engine != NULL);
    NavigationSession *nav = browser_engine_navigation(engine);
    lxb_dom_node_t *root = lxb_dom_interface_node(nav->page.document.html);
    lxb_dom_node_t *hero = test_reader_find_id(root, "hero");
    lxb_dom_node_t *last = test_reader_find_id(root, "last");
    CHECK(hero != NULL && last != NULL && nav->page.loaded
        && nav->page.image_continuation_pending
        && nav->page.deferred_image_count == 3u
        && nav->page.layout.layout_work_units > 1u
        && browser_engine_render_frame(engine, NULL));
    size_t relayouts = nav->performance.background_image_relayouts;
    size_t publications = nav->incremental_relayouts;
    oversized_image_page_drain(engine);
    CHECK(!nav->page.image_continuation_pending
        && nav->page.deferred_image_job == NULL
        && nav->performance.background_image_relayouts == relayouts
        && nav->incremental_relayouts > publications
        && nav->performance.background_image_failures == 0
        && nav->performance.background_images_loaded == 3u
        && image_resource_available(images_find_node(&nav->page.images, hero))
        && image_resource_available(images_find_node(&nav->page.images, last))
        && browser_engine_last_error(engine)[0] == '\0'
        && browser_engine_render_frame(engine, NULL));
    fetch_trace_end();
    CHECK(browser_engine_shutdown(engine));
    BrowserEngineMetrics metrics = {0};
    CHECK(browser_engine_metrics(engine, &metrics)
        && metrics.budget_current == 0 && metrics.budget_active_allocations == 0);
    browser_engine_destroy(engine);

    engine = oversized_image_page(
        TILEFINCH_TEST_SOURCE_DIR "/tests/fixtures/http-interactive-image-unsized");
    CHECK(engine != NULL);
    nav = browser_engine_navigation(engine);
    root = lxb_dom_interface_node(nav->page.document.html);
    lxb_dom_node_t *far = test_reader_find_id(root, "far");
    CHECK(far != NULL && nav->page.loaded && nav->page.image_continuation_pending
        && browser_engine_render_frame(engine, NULL));
    relayouts = nav->performance.background_image_relayouts;
    oversized_image_page_drain(engine);
    CHECK(!nav->page.image_continuation_pending
        && nav->page.deferred_image_job == NULL
        && nav->page.deferred_image_targets == NULL
        && nav->performance.background_image_relayouts == relayouts
        && images_find_node(&nav->page.images, far) == NULL
        && browser_engine_last_error(engine)[0] == '\0'
        && browser_engine_render_frame(engine, NULL));
    fetch_trace_end();
    CHECK(browser_engine_shutdown(engine));
    CHECK(browser_engine_metrics(engine, &metrics)
        && metrics.budget_current == 0 && metrics.budget_active_allocations == 0);
    browser_engine_destroy(engine);
    return 0;
}

/* Bound pumps, not host wall time: replay delay and owner lifetimes must be
   deterministic on slow CI too. While loading, the incumbent remains usable. */
static int journey_finish_navigation(BrowserEngine *engine)
{
    BrowserNavigationJobStatus status = browser_engine_navigation_status(engine);
    for (unsigned pump = 0; pump < 256 && status == BROWSER_NAVIGATION_JOB_PENDING;
         pump++) {
        status = browser_engine_pump_navigation(engine, NULL);
        NavigationSession *nav = browser_engine_navigation(engine);
        if (nav->page.loaded && status == BROWSER_NAVIGATION_JOB_PENDING)
            CHECK(browser_engine_render_frame(engine, NULL));
    }
    if (status != BROWSER_NAVIGATION_JOB_SUCCEEDED)
        fprintf(stderr, "journey navigation status=%d error=%s\n", (int) status,
            browser_engine_last_error(engine));
    CHECK(status == BROWSER_NAVIGATION_JOB_SUCCEEDED
        && browser_engine_render_frame(engine, NULL));
    return 0;
}

static int script_free_browsing_journey(size_t memory_limit)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = memory_limit;
    config.javascript.enabled = false;
    config.javascript.document_scripts_enabled = false;
    config.resources.web_fonts_enabled = false;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL && fetch_trace_replay_begin_response_keyed(TILEFINCH_TEST_SOURCE_DIR
        "/tests/fixtures/http-pointer-search", error, sizeof(error)));
    CHECK(browser_engine_begin_navigation_url(engine, "https://search-journey.test/",
        65536, 1000, true) && journey_finish_navigation(engine) == 0);
    NavigationSession *nav = browser_engine_navigation(engine);
    lxb_dom_node_t *root = lxb_dom_interface_node(nav->page.document.html);
    lxb_dom_node_t *search = test_reader_find_id(root, "searchInput");
    CHECK(nav->page.runtime == NULL && search != NULL
        && browser_engine_focus_node(engine, search));
    int x, y, width, height;
    CHECK(controller_focused_rect(browser_engine_controller(engine),
        &x, &y, &width, &height));
    x = viewport_css_to_device(&nav->page.layout.viewport, x + width / 2);
    y = viewport_css_to_device(&nav->page.layout.viewport,
        y - navigation_current(nav)->scroll_y + height / 2);
    bool activate = false, changed = false;
    CHECK(browser_engine_pointer_event(engine, CONTROLLER_POINTER_DOWN,
              x, y, &activate, &changed)
        && browser_engine_pointer_event(engine, CONTROLLER_POINTER_UP,
              x, y, &activate, &changed)
        && activate && browser_engine_pointer_commit_click(engine));
    ControllerTextInputInfo input = {0};
    CHECK(browser_engine_text_input_info(engine, &input) && input.editable
        && browser_engine_insert_text(engine, "psp", 3));
    ControllerAction action = {0};
    CHECK(browser_engine_activate(engine, &action)
        && action.type == CONTROLLER_ACTION_FORM_SUBMIT
        && strstr(action.url, "search=psp") != NULL
        && browser_engine_begin_navigation_action(engine, &action, 65536, 1000)
        && journey_finish_navigation(engine) == 0);
    CHECK(nav->page.runtime == NULL && nav->page.layout.link_count >= 2);
    lxb_dom_node_t *article = nav->page.layout.links[0].node;
    CHECK(browser_engine_focus_node(engine, article)
        && browser_engine_focus_direction(engine, CONTROLLER_FOCUS_DOWN)
        && browser_engine_render_frame(engine, NULL)
        && browser_engine_focus_direction(engine, CONTROLLER_FOCUS_UP)
        && browser_engine_render_frame(engine, NULL)
        && browser_engine_activate(engine, &action)
        && strcmp(action.url, "https://search-journey.test/wiki/PlayStation_Portable") == 0
        && browser_engine_begin_navigation_action(engine, &action, 65536, 1000)
        && journey_finish_navigation(engine) == 0);
    root = lxb_dom_interface_node(nav->page.document.html);
    lxb_dom_node_t *toggle = test_reader_find_id(root, "history-toggle");
    int collapsed_height = nav->page.layout.height;
    CHECK(toggle != NULL && browser_engine_focus_node(engine, toggle)
        && browser_engine_activate(engine, &action)
        && action.type == CONTROLLER_ACTION_CONTROL
        && nav->page.layout.height > collapsed_height
        && browser_engine_render_frame(engine, NULL)
        && browser_engine_scroll_by(engine, 240)
        && browser_engine_render_frame(engine, NULL)
        && browser_engine_scroll_by(engine, -240)
        && browser_engine_begin_navigation_history(engine, false, 65536, 1000)
        && journey_finish_navigation(engine) == 0);
    CHECK(strstr(navigation_current(nav)->url, "/find?") != NULL
        && browser_engine_controller(engine)->focus_node != NULL
        && browser_engine_activate(engine, &action)
        && strcmp(action.url, "https://search-journey.test/wiki/PlayStation_Portable") == 0);
    CHECK(browser_engine_begin_navigation_history(engine, false, 65536, 1000)
        && journey_finish_navigation(engine) == 0
        && strcmp(navigation_current(nav)->url, "https://search-journey.test/") == 0
        && nav->page.runtime == NULL);
    /* Repeated restoration, including form values and native disclosures,
       must not depend on a live script realm or one lucky history traversal. */
    for (unsigned repeat = 0; repeat < 3; repeat++) {
        CHECK(browser_engine_begin_navigation_history(engine, true, 65536, 1000)
            && journey_finish_navigation(engine) == 0
            && strstr(navigation_current(nav)->url, "/find?") != NULL
            && browser_engine_begin_navigation_history(engine, true, 65536, 1000)
            && journey_finish_navigation(engine) == 0
            && strstr(navigation_current(nav)->url, "/wiki/") != NULL
            && browser_engine_begin_navigation_history(engine, false, 65536, 1000)
            && journey_finish_navigation(engine) == 0
            && browser_engine_begin_navigation_history(engine, false, 65536, 1000)
            && journey_finish_navigation(engine) == 0);
        root = lxb_dom_interface_node(nav->page.document.html);
        CHECK(browser_engine_focus_node(engine, test_reader_find_id(root, "searchInput"))
            && browser_engine_text_input_info(engine, &input)
            && browser_engine_render_frame(engine, NULL));
    }
    /* Timeout and cancellation keep the incumbent interactive. Pump the
       real asynchronous receiver, changing visible focus while it waits. */
    for (unsigned cancel = 0; cancel < 2; cancel++) {
        CHECK(browser_engine_begin_navigation_url(engine,
            "https://search-journey.test/unavailable", 65536, 1000, true));
        for (unsigned pump = 0; pump < 128 && browser_engine_navigation_pending(engine); pump++) {
            CHECK(browser_engine_focus_move(engine, true)
                && browser_engine_render_frame(engine, NULL));
            if (cancel && pump == 2) browser_engine_cancel_navigation(engine, "journey cancellation");
            else (void) browser_engine_pump_navigation(engine, NULL);
        }
        CHECK(!browser_engine_navigation_pending(engine) && nav->page.loaded
            && strcmp(navigation_current(nav)->url, "https://search-journey.test/") == 0
            && browser_engine_render_frame(engine, NULL));
    }
    /* Supersede a waiting request through the normal receiver. Its later
       timeout must neither replace the new article nor strand its controls. */
    CHECK(browser_engine_begin_navigation_url(engine,
        "https://search-journey.test/unavailable", 65536, 1000, true));
    for (unsigned pump = 0; pump < 2; pump++)
        CHECK(browser_engine_pump_navigation(engine, NULL) == BROWSER_NAVIGATION_JOB_PENDING
            && browser_engine_focus_move(engine, true)
            && browser_engine_render_frame(engine, NULL));
    /* The frontend cancels its existing owner before beginning a replacement;
       the engine intentionally refuses two simultaneous navigation owners. */
    browser_engine_cancel_navigation(engine, "superseded by article selection");
    CHECK(browser_engine_begin_navigation_url(engine,
        "https://search-journey.test/wiki/PlayStation_Portable", 65536, 1000, true)
        && journey_finish_navigation(engine) == 0);
    uint64_t generation = nav->generation;
    for (unsigned pump = 0; pump < 32; pump++) {
        CHECK(browser_engine_pump_navigation(engine, NULL) == BROWSER_NAVIGATION_JOB_SUCCEEDED
            && nav->generation == generation && nav->page.loaded
            && strcmp(navigation_current(nav)->url,
                "https://search-journey.test/wiki/PlayStation_Portable") == 0
            && browser_engine_last_error(engine)[0] == '\0');
    }
    root = lxb_dom_interface_node(nav->page.document.html);
    CHECK(browser_engine_focus_node(engine, test_reader_find_id(root, "history-toggle"))
        && browser_engine_activate(engine, &action)
        && action.type == CONTROLLER_ACTION_CONTROL
        && browser_engine_render_frame(engine, NULL));
    fetch_trace_end();

    /* A long article with inherited focus styling and an expensive ancestor
       selector. Repeated input must reuse existing styles, not rewalk prose. */
    char html[16384];
    size_t used = (size_t) snprintf(html, sizeof(html),
        "<!doctype html><style>body{color:#123456}body:has(.absent){color:red}"
        "a{display:block;height:40px;color:inherit}a:focus{outline:2px solid currentColor}"
        "</style><body><main><section><a id=first href='/one'>First</a>"
        "<a id=second href='/two'>Second</a>");
    for (unsigned i = 0; i < 300; i++) {
        int n = snprintf(html + used, sizeof(html) - used, "<p>Article row %u</p>", i);
        CHECK(n > 0 && (size_t) n < sizeof(html) - used);
        used += (size_t) n;
    }
    CHECK(browser_engine_commit_html(engine, "https://journey.test/article", html, used, true));
    root = lxb_dom_interface_node(nav->page.document.html);
    lxb_dom_node_t *first = test_reader_find_id(root, "first");
    CHECK(nav->page.layout_reuse != NULL && first != NULL
        && browser_engine_focus_node(engine, first));
    LayoutReuseStats before = {0}, after = {0};
    layout_reuse_cache_stats(nav->page.layout_reuse, &before);
    CHECK(browser_engine_focus_direction(engine, CONTROLLER_FOCUS_DOWN));
    layout_reuse_cache_stats(nav->page.layout_reuse, &after);
    CHECK(after.style_hits > before.style_hits);
    BrowserController *controller = browser_engine_controller(engine);
    CHECK(controller->has_authored_focus_outline
        && controller->authored_focus_outline.color == 0x123456
        && controller->authored_focus_outline.width == 2
        && browser_engine_render_frame(engine, NULL));
    size_t count = 0;
    const uint16_t *pixels = browser_engine_framebuffer(engine, &count);
    uint64_t cached = frame_checksum(pixels, count);
    /* Operation without the optional retained cache has the same output. */
    LayoutReuseCache *reuse = nav->page.layout_reuse;
    nav->page.layout_reuse = NULL;
    CHECK(browser_engine_focus_node(engine, controller->focus_node)
        && browser_engine_render_frame(engine, NULL));
    pixels = browser_engine_framebuffer(engine, &count);
    CHECK(frame_checksum(pixels, count) == cached);
    nav->page.layout_reuse = reuse;
    static const char css[] = "body{color:#654321!important}";
    CHECK(browser_engine_apply_user_css(engine, css, sizeof(css) - 1)
        && browser_engine_focus_node(engine, first)
        && controller->has_authored_focus_outline
        && controller->authored_focus_outline.color == 0x654321);
    CHECK(browser_engine_shutdown(engine));
    BrowserEngineMetrics final = {0};
    CHECK(browser_engine_metrics(engine, &final)
        && final.budget_current == 0 && final.budget_active_allocations == 0);
    browser_engine_destroy(engine);
    return 0;
}

int test_script_free_browsing_journey(void)
{
    CHECK(script_free_browsing_journey(16u * MIB) == 0);
    CHECK(script_free_browsing_journey(24u * MIB) == 0);
    return 0;
}

/* chatgpt.com's composer is a <label> whose click handler focuses the
   prompt textarea from script. The focus follows it there, and the frontend
   still learns that it moved, to open its keyboard. */
int test_script_focus_adoption(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.resources.enabled = false;
    static const char page[] =
        "<!doctype html><title>Composer</title>"
        "<button autofocus id=open "
        "onclick=\"document.getElementById('prompt').focus()\">Ask</button>"
        "<textarea id=prompt></textarea>";
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL);
    CHECK(browser_engine_commit_html(engine, "https://composer.test/",
        page, sizeof(page) - 1u, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    lxb_dom_node_t *open = test_reader_find_id(
        lxb_dom_interface_node(navigation->page.document.html), "open");
    CHECK(open != NULL && browser_engine_focus_node(engine, open));
    ControllerAction action = {0};
    CHECK(browser_engine_activate(engine, &action));
    CHECK(browser_engine_adopt_script_focus(engine));
    ControllerTextInputInfo after = {0};
    CHECK(browser_engine_text_input_info(engine, &after)
        && after.editable && after.multiline);
    browser_engine_destroy(engine);
    return 0;
}

/* A transactional navigation keeps the incumbent realm alive until commit.
   chatgpt.com's home realm (~10 MiB) and its conversation page did not fit
   the PSP ceiling together, so the new page's modules were refused and the
   answer never rendered. A large incumbent realm is retired when a
   navigation begins; a small one keeps its rollback. */
int test_large_incumbent_realm_retired_for_navigation(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 32u * MIB;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.javascript.heap_limit = 10u * MIB;
    config.resources.enabled = false;
    static const char large[] =
        "<!doctype html><title>App</title><script>"
        "var keep=[];for(var i=0;i<2400;i++)keep.push(new Array(256).fill(i));"
        "</script>";
    static const char small[] =
        "<!doctype html><title>Doc</title><script>var x=1;</script>";
    for (int round = 0; round < 2; round++) {
        char error[256] = {0};
        BrowserEngine *engine =
            browser_engine_create(&config, error, sizeof(error));
        CHECK(engine != NULL);
        const char *page = round == 0 ? large : small;
        CHECK(browser_engine_commit_html(engine, "https://app.test/",
            page, strlen(page), true));
        NavigationSession *navigation = browser_engine_navigation(engine);
        CHECK(navigation->page.runtime != NULL);
        size_t used = script_runtime_heap_used(navigation->page.runtime);
        CHECK(round == 0 ? used >= 4u * MIB : used < 4u * MIB);
        CHECK(browser_engine_begin_navigation_url(
            engine, "https://next.invalid/", 1u * MIB, 1000, true));
        CHECK(round == 0 ? navigation->page.runtime == NULL
                         : navigation->page.runtime != NULL);
        browser_engine_destroy(engine);
    }
    return 0;
}

/* The boot-window check is a full collection. chatgpt.com's settled heap
   never fits back under the base, and the check repeated every 256
   advances forever: a 1.8 s freeze every few seconds on the PSP. Failed
   checks now back off. */
int test_boot_window_check_backs_off(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.javascript.heap_limit = 4u * MIB;
    config.resources.enabled = false;
    static const char page[] =
        "<!doctype html><title>Heap</title><script>"
        "var keep=[];for(var i=0;i<1200;i++)keep.push(new Array(256).fill(i));"
        "</script>";
    CHECK(setenv("TILEFINCH_JS_BOOT_WINDOW_KB", "2048", 1) == 0);
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL);
    CHECK(browser_engine_commit_html(engine, "https://heap.test/",
        page, sizeof(page) - 1u, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    for (unsigned tick = 0; tick < 2048u; tick++)
        (void) browser_engine_advance_runtime(engine, 16u, 2u, NULL);
    CHECK(unsetenv("TILEFINCH_JS_BOOT_WINDOW_KB") == 0);
    size_t checks =
        script_runtime_boot_window_checks(navigation->page.runtime);
    if (checks == 0 || checks > 4u)
        printf("boot-window checks=%zu runtime=%p summary=%s error=%s\n",
               checks, (void *) navigation->page.runtime,
               navigation->page.script_result.summary,
               navigation->page.script_result.error);
    CHECK(checks != 0 && checks <= 4u);
    browser_engine_destroy(engine);
    return 0;
}

/* ChatGPT's composer focuses its textarea a task after the click, so the
   frontend watches for script focus while the press's user activation is
   live. Only a text field is adopted: script focusing a button later must
   not pull controller focus away from where the user left it. */
int test_late_script_text_focus_adoption(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.resources.enabled = false;
    static const char page[] =
        "<!doctype html><title>Composer</title>"
        "<button id=open onclick=\"setTimeout(function(){"
        "document.getElementById('prompt').focus()},0)\">Ask</button>"
        "<button id=menu onclick=\"setTimeout(function(){"
        "document.getElementById('other').focus()},0)\">Menu</button>"
        "<button id=other>Other</button>"
        "<textarea id=prompt></textarea>";
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL);
    CHECK(browser_engine_commit_html(engine, "https://composer.test/",
        page, sizeof(page) - 1u, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    lxb_dom_node_t *root =
        lxb_dom_interface_node(navigation->page.document.html);
    lxb_dom_node_t *menu = test_reader_find_id(root, "menu");
    CHECK(menu != NULL && browser_engine_focus_node(engine, menu));
    ControllerAction action = {0};
    CHECK(browser_engine_activate(engine, &action));
    for (unsigned tick = 0; tick < 4; tick++)
        (void) browser_engine_advance_runtime(engine, 16u, 4u, NULL);
    CHECK(!browser_engine_adopt_script_text_focus(engine));
    ControllerTextInputInfo info = {0};
    CHECK(!browser_engine_text_input_info(engine, &info));
    lxb_dom_node_t *open = test_reader_find_id(root, "open");
    CHECK(open != NULL && browser_engine_focus_node(engine, open));
    CHECK(browser_engine_activate(engine, &action));
    CHECK(!browser_engine_adopt_script_text_focus(engine));
    for (unsigned tick = 0; tick < 4; tick++)
        (void) browser_engine_advance_runtime(engine, 16u, 4u, NULL);
    CHECK(browser_engine_adopt_script_text_focus(engine));
    CHECK(browser_engine_text_input_info(engine, &info)
        && info.editable && info.multiline);
    browser_engine_destroy(engine);
    return 0;
}

/* scrollIntoView honours a scroll-margin written as CSS math. chatgpt.com
   scrolls each new turn into view with scroll-margin-top:max(0px,calc(...
   env(safe-area-inset-top) ...)) = 26 px; read as 0, the user's bubble
   scrolled under the sticky header's Log in button. */
int test_scroll_into_view_resolves_margin_math(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.resources.enabled = false;
    static const char page[] =
        "<!doctype html><title>Margin</title><style>body{margin:0}"
        "#t{height:40px;scroll-margin-top:max(0px,calc(calc(max(1rem, "
        "env(safe-area-inset-top)) + 3.625rem) + .25rem - 3.25rem))}"
        "#u{height:40px;scroll-margin-top:clamp(2px,1rem,5px)}"
        "#s{height:200px;overflow:auto}</style><div id=s>"
        "<div style='height:600px'></div><div id=t>t</div>"
        "<div id=u>u</div><div style='height:600px'></div></div>"
        "<div id=r style='direction:rtl;scroll-margin:2px 3px 4px 5px;"
        "scroll-padding:6px 7px 8px 9px;scroll-margin-inline-start:9px'></div>"
        "<div id=v style='writing-mode:vertical-rl;"
        "scroll-margin-block-start:19px;scroll-margin:2px 3px 4px 5px'></div>"
        "<div id=w style='writing-mode:vertical-lr;direction:rtl;"
        "scroll-margin:2px 3px 4px 5px'></div>"
        "<div id=f style='font-size:20px;scroll-margin-top:calc(1em + .5px)'></div>";
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL);
    CHECK(browser_engine_commit_html(engine, "https://margin.test/",
        page, sizeof(page) - 1u, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    CHECK(navigation != NULL && navigation->page.runtime != NULL);
    bool margin_ok = script_runtime_evaluate_diagnostic(
        navigation->page.runtime,
        "(()=>{const s=document.getElementById('s'),"
        "rel=e=>Math.round(e.getBoundingClientRect().top"
        "-s.getBoundingClientRect().top);"
        "const t=document.getElementById('t');t.scrollIntoView();"
        "const margin=getComputedStyle(t).scrollMarginTop;"
        "if(margin!=='26px')throw Error('computed margin '+margin);"
        "if(getComputedStyle(t).scrollMarginBlockStart!=='26px')"
        "throw Error('logical scroll margin');"
        "const edges=id=>{const x=getComputedStyle(document.getElementById(id));"
        "return [x.scrollMarginBlockStart,x.scrollMarginBlockEnd,"
        "x.scrollMarginInlineStart,x.scrollMarginInlineEnd].join(',')};"
        "if(edges('r')!=='2px,4px,9px,5px'||"
        "edges('v')!=='3px,5px,2px,4px'||edges('w')!=='5px,3px,4px,2px')"
        "throw Error('logical mapping '+edges('r')+' / '+edges('v')+' / '+edges('w'));"
        "const p=getComputedStyle(document.getElementById('r'));"
        "if([p.scrollPaddingBlockStart,p.scrollPaddingBlockEnd,"
        "p.scrollPaddingInlineStart,p.scrollPaddingInlineEnd].join(',')"
        "!=='6px,8px,7px,9px')throw Error('logical padding');"
        "if(getComputedStyle(document.getElementById('f')).scrollMarginTop"
        "!=='20.5px')throw Error('relative fractional scroll margin');"
        "const a=rel(t);"
        "const u=document.getElementById('u');u.scrollIntoView();"
        "const b=rel(u);"
        "if(a!==26||b!==5)throw Error('tops '+a+','+b)})()",
        "<scroll-margin-math>", &navigation->page.script_result);
    if (!margin_ok)
        printf("scroll-margin %s\n", navigation->page.script_result.error);
    CHECK(margin_ok);
    browser_engine_destroy(engine);
    return 0;
}

/* A textarea with rows= is rows lines tall whatever its appearance, and an
   inline form control answers geometry queries. chatgpt.com's composer
   (rows=1, appearance:none) collapsed to 0 px empty and 64 px once typed
   into, overlapping the disclaimer, and its autosizer read a 0 height. */
static int test_textarea_rows_geometry_on_clock(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.resources.enabled = false;
    static const char page[] =
        "<!doctype html><title>Rows</title><style>body{margin:0}"
        "textarea{line-height:24px;padding:0;border:0;width:100px;margin:0}"
        "textarea,.r{font:16px sans-serif;line-height:24px}"
        ".b{display:block}.n{appearance:none}</style>"
        "<textarea id=block class=b rows=1></textarea>"
        "<textarea id=plain class='b n' rows=1>typed</textarea>"
        "<textarea id=three class=b rows=3></textarea>"
        "<textarea id=native class=b></textarea>"
        "<div><textarea id=inline rows=1></textarea></div>"
        "<div id=ref class=r>typed</div>"
        "<button id=veil style='position:fixed;inset:0;opacity:0;z-index:9;"
        "pointer-events:none'></button>";
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL);
    CHECK(browser_engine_commit_html(engine, "https://rows.test/",
        page, sizeof(page) - 1u, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    CHECK(navigation != NULL && navigation->page.runtime != NULL);
    CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
        "(()=>{const h=id=>document.getElementById(id)"
        ".getBoundingClientRect().height,"
        "got=['block','plain','three','native','inline'].map(h).join();"
        "if(got!=='24,24,72,48,24')throw Error('heights '+got)})()",
        "<textarea-rows>", &navigation->page.script_result));
    /* Control text sits in its line box like ordinary text: 16 px text in
       a 24 px line starts half the leading below the line's top. It was
       drawn at the top, above centre (chatgpt.com's composer text sat
       higher than its send arrow). */
    CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
        "globalThis.pocSummary=['plain','ref'].map(id=>Math.round("
        "document.getElementById(id).getBoundingClientRect().top)).join()",
        "<text-tops>", &navigation->page.script_result));
    int plain_top = 0, ref_top = 0;
    CHECK(sscanf(navigation->page.script_result.summary, "%d,%d",
                 &plain_top, &ref_top) == 2);
    int plain_text_y = INT32_MIN, ref_text_y = INT32_MIN;
    int plain_text_height = 0, ref_text_height = 0;
    const LayoutDocument *layout = &navigation->page.layout;
    for (size_t i = 0; i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (command->type != DRAW_TEXT || command->text_length != 5u
            || memcmp(command->text, "typed", 5u) != 0) continue;
        if (command->y < ref_top) {
            plain_text_y = command->y;
            plain_text_height = command->height;
        } else {
            ref_text_y = command->y;
            ref_text_height = command->height;
        }
    }
    if (plain_text_y - plain_top != ref_text_y - ref_top
        || plain_text_height != ref_text_height)
        printf("textarea text offset=%d/%d div text offset=%d/%d\n",
               plain_text_y - plain_top, plain_text_height,
               ref_text_y - ref_top, ref_text_height);
    CHECK(plain_text_y != INT32_MIN && ref_text_y != INT32_MIN
          && plain_text_y - plain_top == ref_text_y - ref_top
          && plain_text_height == ref_text_height);
    /* A press goes through a layer that takes no pointer events. */
    lxb_dom_node_t *three = test_reader_find_id(
        lxb_dom_interface_node(navigation->page.document.html), "three");
    CHECK(browser_engine_focus_at(engine,
              viewport_css_to_device(&layout->viewport, 20),
              viewport_css_to_device(&layout->viewport, 80))
          && controller_focused_node(browser_engine_controller(engine)) == three);
    /* Typing past the last row keeps the caret's line in view. */
    static const char lines[] = "one\ntwo\nthree\nfour\nfive";
    CHECK(browser_engine_replace_text(engine, lines, sizeof(lines) - 1u));
    CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
        "globalThis.pocSummary=[three.clientHeight,three.scrollHeight,"
        "three.scrollTop,getComputedStyle(three).whiteSpace].join()",
        "<typed-lines>", &navigation->page.script_result));
    CHECK(strcmp(navigation->page.script_result.summary,
                 "72,120,48,pre-wrap") == 0);
    /* So do the scroll containers around a field that holds all its lines. */
    static const char composer[] =
        "<!doctype html><style>body{margin:0;font:16px/20px sans-serif}"
        ".view{height:40px;width:200px;overflow:auto}#field{display:block;"
        "box-sizing:border-box;width:200px;height:100px;border:0;padding:0;"
        "font:inherit}</style>"
        "<div class=view id=outer><textarea id=field></textarea></div>"
        "<div class=view id=rich><div id=edit contenteditable "
        "style='white-space:pre-wrap'></div></div>";
    CHECK(browser_engine_commit_html(engine, "https://composer.test/",
                                     composer, sizeof(composer) - 1u, true));
    navigation = browser_engine_navigation(engine);
    static const char *const fields[] = {"field", "edit"};
    for (size_t i = 0; i < 2; i++) {
        CHECK(browser_engine_focus_node(engine, test_reader_find_id(
                  lxb_dom_interface_node(navigation->page.document.html),
                  fields[i]))
              && browser_engine_replace_text(engine, lines,
                                             sizeof(lines) - 1u));
    }
    CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
        "globalThis.pocSummary=[outer.scrollTop,rich.scrollTop].join()",
        "<composer>", &navigation->page.script_result));
    CHECK(strcmp(navigation->page.script_result.summary, "60,60") == 0);
    browser_engine_destroy(engine);
    return 0;
}

/* This test is about control geometry, not the script watchdog.
   A commit on a JavaScript-enabled engine creates the page realm under
   the 10 s script watchdog, which reads the platform monotonic clock. A
   host stall of 10 s inside the commit (seen at high load; reproduced by
   stopping the process for 11 s) interrupted it, and the commit failed with
   "InternalError: interrupted". On the CPU-paced clock
   (tilefinch_test_clocks.h) the watchdog counts only this process's CPU
   time, as on an unloaded host. */
int test_textarea_rows_geometry(void)
{
    TestCpuPacedClock clock;
    test_cpu_paced_clock_install(&clock);
    int failed = test_textarea_rows_geometry_on_clock();
    tilefinch_platform_set_services(NULL);
    return failed;
}

/* A definite-height grid shares its free space between fr rows only after
   content-sized rows take theirs, and never cuts an fr row below its
   minimum. chatgpt.com's page grid (minmax(4.5rem,1fr) auto 1fr) drew its
   disclaimer over the composer: the auto row's content was not measured
   before the fr shares were fixed, the rows after it did not move when it
   grew, and the fr share overwrote the first row's minimum. */
int test_grid_fr_rows_share_after_content(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.resources.enabled = false;
    static const char page[] =
        "<!doctype html><title>Grid</title><style>body{margin:0}"
        ".g{display:grid;height:272px;"
        "grid-template-rows:minmax(72px,1fr) auto 1fr}"
        ".m{grid-row:2}.d{grid-row:3;align-self:end;height:30px}"
        "</style>"
        "<div class=g id=fixed><div class=m style='height:124px'></div>"
        "<div class=d></div></div>"
        "<div class=g id=content><div class=m><div style='height:152px'>"
        "</div></div><div class=d></div></div>";
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL);
    CHECK(browser_engine_commit_html(engine, "https://grid.test/",
        page, sizeof(page) - 1u, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    CHECK(navigation != NULL && navigation->page.runtime != NULL);
    CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
        "(()=>{const at=id=>{const g=document.getElementById(id),"
        "o=g.getBoundingClientRect().top;return [...g.children].map(c=>"
        "Math.round(c.getBoundingClientRect().top-o)).join('/')},"
        "got=at('fixed')+' '+at('content');"
        "if(got!=='74/242 72/242')throw Error('rows '+got)})()",
        "<grid-fr-share>", &navigation->page.script_result));
    browser_engine_destroy(engine);
    return 0;
}

/* A definite-height grid stretches its auto rows over the free space, so
   an item aligned to the centre is centred (chatgpt.com's menu icon sat at
   the top of its 44 px button). A focus indicator stays inside the boxes
   that clip its control (its composer textarea overflows a clipping form). */
int test_grid_auto_row_stretch_and_focus_clip(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.resources.enabled = false;
    static const char page[] =
        "<!doctype html><title>Icon</title><style>body{margin:0}"
        ".b{display:grid;place-items:center;width:44px;height:44px}"
        ".s{width:24px;height:24px}"
        ".clip{overflow:clip;width:100px;margin-left:20px}"
        "input{width:300px;display:block}</style>"
        "<div class=b id=b><span class=s id=s></span></div>"
        "<div class=clip><input id=field></div>";
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL);
    CHECK(browser_engine_commit_html(engine, "https://icon.test/",
        page, sizeof(page) - 1u, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    CHECK(navigation != NULL && navigation->page.runtime != NULL);
    CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
        "(()=>{const b=document.getElementById('b').getBoundingClientRect(),"
        "s=document.getElementById('s').getBoundingClientRect(),"
        "got=(s.left-b.left)+','+(s.top-b.top);"
        "if(got!=='10,10')throw Error('offset '+got)})()",
        "<grid-auto-stretch>", &navigation->page.script_result));
    lxb_dom_node_t *field = test_reader_find_id(
        lxb_dom_interface_node(navigation->page.document.html), "field");
    CHECK(field != NULL && browser_engine_focus_node(engine, field));
    int x = 0, y = 0, width = 0, height = 0;
    CHECK(browser_engine_focus_indicator_rect(
              engine, &x, &y, &width, &height)
          && x == 20 && width == 100 && height > 0);
    browser_engine_destroy(engine);
    return 0;
}

/* chatgpt.com's send button is a ::before disc sized only by
   `inset: 4px` whose rounding is `border-radius: inherit`. The pseudo
   collapsed to zero height and inherit was ignored, so no button showed. */
int test_inset_pseudo_disc(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.javascript.enabled = false;
    config.resources.enabled = false;
    static const char page[] =
        "<!doctype html><title>Send</title><style>body{margin:0}"
        "b{display:block;position:relative;width:44px;height:44px;"
        "border-radius:999px}"
        "b::before{content:'';position:absolute;inset:4px;"
        "background:#0d0d0d;border-radius:inherit}</style><b></b>";
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL);
    CHECK(browser_engine_commit_html(engine, "https://send.test/",
        page, sizeof(page) - 1u, true));
    const LayoutDocument *layout =
        &browser_engine_navigation(engine)->page.layout;
    bool disc = false;
    for (size_t i = 0; i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (command->type == DRAW_FILL_RECT && command->color == 0x0d0d0d
            && command->x == 4 && command->y == 4
            && command->width == 36 && command->height == 36
            && command->radius != 0) disc = true;
    }
    CHECK(disc);
    browser_engine_destroy(engine);
    return 0;
}

int test_scroll_after_document_growth(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.resources.enabled = false;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL);
    static const char page[] =
        "<!doctype html><meta name=viewport content='width=device-width'>"
        "<style>body{margin:0} .tall{height:1500px}</style>"
        "<button id=grow>Grow</button><div id=space></div><script>"
        "const space=document.getElementById('space');"
        "const setPosition=()=>{window.scrollTo({top:800,behavior:'instant'});"
        "globalThis.observedScroll=scrollY};"
        "document.getElementById('grow').addEventListener('click',()=>{"
        "space.className=space.className?'':'tall';setPosition()});"
        "</script>";
    CHECK(browser_engine_commit_html(engine, "https://grow-scroll.test/",
                                    page, sizeof(page) - 1u, true));
    NavigationSession *nav = browser_engine_navigation(engine);
    CHECK(nav->page.runtime != NULL && navigation_current(nav)->scroll_y == 0);
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "setTimeout(()=>{space.className='tall';setPosition()},1)",
        "<schedule-grow-and-scroll>", &nav->page.script_result));
    CHECK(browser_engine_advance_runtime(engine, 16, 4, NULL));
    CHECK(navigation_current(nav)->scroll_y == 800);
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "if(observedScroll!==800||scrollY!==800)throw Error('grow scroll')",
        "<check-grow-and-scroll>", &nav->page.script_result));
    CHECK(navigation_dispatch_event(nav, "#grow", "click")
          && navigation_current(nav)->scroll_y == 0);
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "if(observedScroll!==0||scrollY!==0)throw Error('shrink scroll')",
        "<check-shrink-and-scroll>", &nav->page.script_result));
    CHECK(navigation_dispatch_event(nav, "#grow", "click")
          && navigation_current(nav)->scroll_y == 800);
    browser_engine_destroy(engine);
    return 0;
}

/* Night mode is the reader's colour-scheme preference: a site's own
   prefers-color-scheme:dark theme applies (chatgpt.com's white wordmark and
   menu icon stayed black under the forced-dark pixel transform), both in
   CSS and in matchMedia. */
int test_night_mode_prefers_dark(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.resources.enabled = false;
    static const char page[] =
        "<!doctype html><title>Scheme</title>"
        "<meta name=color-scheme content='light dark'><style>"
        "body{background:#fff}"
        "@media (prefers-color-scheme:dark){body{background:#000}}"
        "</style><p>x</p>";
    static const char probe[] =
        "(()=>{const got=getComputedStyle(document.body).backgroundColor+"
        "'|'+matchMedia('(prefers-color-scheme: dark)').matches+"
        "'|'+matchMedia('(prefers-color-scheme: light)').matches;"
        "if(got!==globalThis.expected)throw Error('scheme '+got)})()";
    char error[256] = {0};
    for (int dark = 0; dark < 2; dark++) {
        BrowserEngine *engine = browser_engine_create(
            &config, error, sizeof(error));
        CHECK(engine != NULL);
        CHECK(browser_engine_set_forced_dark(engine, dark != 0));
        CHECK(browser_engine_commit_html(engine, "https://scheme.test/",
            page, sizeof(page) - 1u, true));
        NavigationSession *navigation = browser_engine_navigation(engine);
        CHECK(navigation != NULL && navigation->page.runtime != NULL);
        CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
            dark ? "globalThis.expected='rgb(0, 0, 0)|true|false'"
                 : "globalThis.expected='rgb(255, 255, 255)|false|true'",
            "<scheme-expected>", &navigation->page.script_result));
        CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
            probe, "<scheme>", &navigation->page.script_result));
        browser_engine_destroy(engine);
    }
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL && browser_engine_set_forced_dark(engine, true));
    static const char late_scheme[] = "<!doctype html><p>Content</p><script>"
        "setTimeout(()=>{let m=document.createElement('meta');"
        "m.name='color-scheme';m.content='light dark';"
        "document.head.appendChild(m);globalThis.pocSummary='declared';"
        "setTimeout(()=>{m.content='light';globalThis.pocSummary='withdrawn'},120)"
        "},80)</script>";
    CHECK(browser_engine_commit_html(engine, "https://scheme.test/",
        late_scheme, sizeof(late_scheme) - 1u, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    CHECK(browser_engine_render_frame(engine, NULL)
          && browser_engine_render_metrics_view(engine)->forced_dark);
    for (unsigned step = 0; step < 6u; step++)
        CHECK(browser_engine_advance_runtime(engine, 16u, 16u, NULL));
    CHECK(strcmp(navigation->page.script_result.summary, "declared") == 0);
    CHECK(browser_engine_render_frame(engine, NULL)
          && !browser_engine_render_metrics_view(engine)->forced_dark);
    for (unsigned step = 0; step < 8u; step++)
        CHECK(browser_engine_advance_runtime(engine, 16u, 16u, NULL));
    CHECK(strcmp(navigation->page.script_result.summary, "withdrawn") == 0);
    CHECK(browser_engine_render_frame(engine, NULL)
          && browser_engine_render_metrics_view(engine)->forced_dark);
    browser_engine_destroy(engine);
    stylesheet_set_prefers_dark_color_scheme(false);
    return 0;
}

/* A custom property's var() references resolve where it is declared:
   chatgpt.com's :root colours were rebuilt under every element that
   re-declared a lightningcss light/dark toggle. And with deferral on, a
   form that script submits after async work (chatgpt.com posts the prompt
   once verification finishes) is handed to the frontend as an action. */
int test_declared_var_and_script_form_submission(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.resources.enabled = false;
    static const char page[] =
        "<!doctype html><title>Form</title><style>"
        ":root{--m:blue;--a:var(--m)}.c{--m:red;color:var(--a)}</style>"
        "<p class=c id=c>x</p>"
        "<form id=f method=post action='/conversation'>"
        "<input name=prompt value=hi>"
        "<input type=hidden name=token value=''></form><script>"
        "setTimeout(function(){var f=document.getElementById('f');"
        "f.querySelector('[name=token]').remove();"
        "var t=document.createElement('input');t.type='hidden';"
        "t.name='token';t.value='tok123';f.append(t);"
        "var l=document.createElement('input');l.type='hidden';"
        "l.name='long';l.value='L'.repeat(6000)+'end';f.append(l);"
        "f.addEventListener('formdata',function(e){"
        "if(f.method.toLowerCase()!=='post'||"
        "f.enctype!=='application/x-www-form-urlencoded')return;"
        "e.formData.set('observer','obs456')},{once:true});"
        "f.requestSubmit()},0)"
        "</script>";
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL);
    browser_engine_set_defer_script_navigation(engine, true);
    CHECK(browser_engine_commit_html(engine, "https://form.test/",
        page, sizeof(page) - 1u, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
        "(()=>{const c=getComputedStyle(document.getElementById('c')).color;"
        "if(c!=='rgb(0, 0, 255)')throw Error('var '+c)})()",
        "<declared-var>", &navigation->page.script_result));
    for (unsigned tick = 0; tick < 4; tick++)
        (void) browser_engine_advance_runtime(engine, 16u, 4u, NULL);
    ControllerAction action = {0};
    CHECK(browser_engine_take_script_form_submission(engine, &action)
        && action.type == CONTROLLER_ACTION_FORM_SUBMIT
        && strcasecmp(action.method, "POST") == 0
        && strcmp(action.url, "https://form.test/conversation") == 0
        && action.body_length != 0);
    /* ChatGPT's sentinel tokens are several KiB each: the body page script
       built must be sent whole, not re-serialized into the inline buffer. */
    const char *body = controller_action_body(&action);
    size_t body_length = controller_action_body_length(&action);
    if (strstr(body, "token=tok123") == NULL
        || strstr(body, "observer=obs456") == NULL
        || strstr(body, "LLLLend") == NULL)
        printf("form body length=%zu %.*s\n", body_length, 200, body);
    CHECK(strstr(body, "token=tok123") != NULL
        && strstr(body, "observer=obs456") != NULL
        && strstr(body, "LLLLend") != NULL && body_length > 6000u
        && strlen(body) == body_length);
    CHECK(!browser_engine_take_script_form_submission(engine, &action));
    browser_engine_destroy(engine);
    return 0;
}

static BrowserEngine *form_test_engine(bool javascript, const char *page,
                                        size_t page_length)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.javascript.enabled = javascript;
    config.javascript.document_scripts_enabled = javascript;
    config.resources.enabled = false;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    if (engine != NULL && !browser_engine_commit_html(
            engine, "https://form.test/", page, page_length, true)) {
        browser_engine_destroy(engine);
        return NULL;
    }
    return engine;
}

static lxb_dom_node_t *form_test_node(BrowserEngine *engine, const char *id)
{
    NavigationSession *navigation = browser_engine_navigation(engine);
    return test_reader_find_id(
        lxb_dom_interface_node(navigation->page.document.html), id);
}

/* A press on Next sends what the page's scripts put in the form: hidden
   tokens set in a submit listener run to KiB and native control state stops at
   DOCUMENT_CONTROL_VALUE_LIMIT, so the DOM serializer would post the stale
   markup value (a sign-in form's "no script ran" default). */
int test_native_form_submission_sends_script_entries(void)
{
    static const char page[] =
        "<!doctype html><title>Sign in</title>"
        "<form id=f method=post action='/step' novalidate>"
        "<input id=who name=identifier>"
        "<input type=hidden id=t name=token value=noscript>"
        "<button id=next name=action value=1>Next</button>"
        "<input type=hidden name=tail value=z></form>"
        "<script>"
        "document.addEventListener('submit',function(e){"
        "document.getElementById('t').value='T'.repeat(5000)+'end'});"
        "document.getElementById('f').addEventListener('formdata',function(e){"
        "e.formData.append('observer','obs')});"
        "</script>";
    BrowserEngine *engine = form_test_engine(true, page, sizeof(page) - 1u);
    CHECK(engine != NULL);
    NavigationSession *navigation = browser_engine_navigation(engine);
    CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
        "document.getElementById('who').value='a b'",
        "<type>", &navigation->page.script_result));
    ControllerAction action = {0};
    CHECK(browser_engine_focus_node(engine, form_test_node(engine, "next"))
        && browser_engine_activate(engine, &action));
    const char *body = controller_action_body(&action);
    if (action.type != CONTROLLER_ACTION_FORM_SUBMIT
        || strstr(body, "TTTend") == NULL)
        fprintf(stderr, "native entries type=%d length=%zu body=%.120s\n",
                (int) action.type, action.body_length, body);
    CHECK(action.type == CONTROLLER_ACTION_FORM_SUBMIT
        && strcmp(action.url, "https://form.test/step") == 0
        && strcmp(action.method, "POST") == 0
        && action.body_length > 5000u && strlen(body) == action.body_length
        && strncmp(body, "identifier=a+b&token=TTT", 24) == 0
        /* Tree order, with the button in its place, then formdata. */
        && strstr(body, "end&action=1&tail=z&observer=obs") != NULL);

    /* Enter in the field submits through the default button the same way. */
    memset(&action, 0, sizeof(action));
    CHECK(browser_engine_focus_node(engine, form_test_node(engine, "who"))
        && browser_engine_activate(engine, &action)
        && action.type == CONTROLLER_ACTION_FORM_SUBMIT
        && strstr(controller_action_body(&action),
                  "TTTend&action=1&tail=z&observer=obs") != NULL);
    browser_engine_destroy(engine);

    /* A cancelled submit takes no entry list and sends nothing. */
    static const char cancelled[] =
        "<!doctype html><form id=f method=post action='/step'>"
        "<input name=a value=b><button id=next>Next</button></form>"
        "<form id=other method=post action='/other'><input name=x value=stale></form>"
        "<script>document.addEventListener('submit',function(e){"
        "document.getElementById('other').submit();e.preventDefault()});"
        "document.getElementById('other').addEventListener('formdata',e=>"
        "e.formData.set('x','cancel edit'));</script>";
    engine = form_test_engine(true, cancelled, sizeof(cancelled) - 1u);
    CHECK(engine != NULL);
    browser_engine_set_defer_script_navigation(engine, true);
    memset(&action, 0, sizeof(action));
    CHECK(browser_engine_focus_node(engine, form_test_node(engine, "next"))
        && browser_engine_activate(engine, &action)
        && action.type != CONTROLLER_ACTION_FORM_SUBMIT
        && action.activation_outcome == CONTROLLER_ACTIVATION_CANCELLED
        && action.body_length == 0);
    CHECK(browser_engine_take_script_form_submission(engine, &action)
        && strcmp(action.url, "https://form.test/other") == 0
        && strcmp(controller_action_body(&action), "x=cancel+edit") == 0);
    browser_engine_destroy(engine);

    /* The navigation handoff, not just Fetch, must preserve file bytes and
       the entry list after formdata handlers have run. */
    static const char multipart[] =
        "<form id=f method=post action='/upload' enctype='multipart/form-data'>"
        "<input name=obsolete value=field><button id=next>Upload</button></form>"
        "<form id=other method=post action='/other'><input name=x value=stale></form>"
        "<script>document.getElementById('f').addEventListener('formdata',e=>{"
        "e.formData.delete('obsolete');"
        "e.formData.append('meta\\rfirst\\nnext\\r\\nlast','value\\nnext\\rlast');"
        "e.formData.append('sample',new File([new Uint8Array([65,0,255,66])],"
        "'a\\rb\\nc\".bin'));document.getElementById('other').submit()});"
        "document.getElementById('other').addEventListener('formdata',e=>"
        "e.formData.set('x','queued edit'));</script>";
    engine = form_test_engine(true, multipart, sizeof(multipart) - 1u);
    CHECK(engine != NULL);
    browser_engine_set_defer_script_navigation(engine, true);
    memset(&action, 0, sizeof(action));
    CHECK(browser_engine_focus_node(engine, form_test_node(engine, "next"))
        && browser_engine_activate(engine, &action)
        && action.type == CONTROLLER_ACTION_FORM_SUBMIT
        && strcmp(action.url, "https://form.test/upload") == 0);
    static const char type[] = "multipart/form-data; boundary=";
    CHECK(strncmp(action.content_type, type, sizeof(type) - 1u) == 0);
    const char *boundary = action.content_type + sizeof(type) - 1u;
    CHECK(strlen(boundary) == 32u);
    char expected[384];
    int prefix = snprintf(expected, sizeof(expected),
        "--%s\r\nContent-Disposition: form-data; "
        "name=\"meta%%0D%%0Afirst%%0D%%0Anext%%0D%%0Alast\"\r\n\r\nvalue\r\nnext\r\nlast\r\n"
        "--%s\r\nContent-Disposition: form-data; name=\"sample\"; filename=\"a%%0Db%%0Ac%%22.bin\""
        "\r\nContent-Type: application/octet-stream\r\n\r\n", boundary, boundary);
    CHECK(prefix > 0 && (size_t)prefix + 40u < sizeof(expected));
    static const unsigned char raw[] = {'A', 0, 255, 'B'};
    memcpy(expected + prefix, raw, sizeof(raw));
    size_t pos = (size_t)prefix + sizeof(raw);
    int suffix = snprintf(expected + pos, sizeof(expected) - pos, "\r\n--%s--\r\n", boundary);
    CHECK(suffix > 0 && action.body_length == pos + (size_t)suffix
        && memcmp(controller_action_body(&action), expected, action.body_length) == 0);
    CHECK(browser_engine_take_script_form_submission(engine, &action)
        && strcmp(action.url, "https://form.test/other") == 0
        && strcmp(controller_action_body(&action), "x=queued+edit") == 0);
    CHECK(!browser_engine_take_script_form_submission(engine, &action));
    browser_engine_destroy(engine);
    return 0;
}

/* The inline buffer is storage, not a limit on what a form may send: a
   script-free form carrying a long value posts it whole, and only a body past
   the shared limit fails. */
int test_native_form_submission_large_bodies(void)
{
    enum { SMALL = 6000, HUGE = 70000 };
    static const char head[] =
        "<!doctype html><title>Large</title><form method=post action='/step'>"
        "<input type=hidden name=v value='";
    static const char tail[] =
        "'><input id=go type=submit name=go value=Go></form>";
    size_t capacity = sizeof(head) + sizeof(tail) + HUGE;
    char *page = malloc(capacity);
    CHECK(page != NULL);
    for (unsigned round = 0; round < 2; round++) {
        size_t fill = round == 0 ? SMALL : HUGE;
        size_t length = (size_t) snprintf(page, capacity, "%s", head);
        memset(page + length, 'V', fill);
        length += fill;
        length += (size_t) snprintf(page + length, capacity - length, "%s", tail);
        BrowserEngine *engine = form_test_engine(false, page, length);
        CHECK(engine != NULL);
        ControllerAction action = {0};
        CHECK(browser_engine_focus_node(engine, form_test_node(engine, "go")));
        bool activated = browser_engine_activate(engine, &action);
        if (round == 0) {
            const char *body = controller_action_body(&action);
            if (!activated || strlen(body) != action.body_length)
                fprintf(stderr, "large form activated=%d length=%zu\n",
                        activated, action.body_length);
            CHECK(activated && action.type == CONTROLLER_ACTION_FORM_SUBMIT
                && action.body_length == 2u + SMALL + sizeof("&go=Go") - 1u
                && strncmp(body, "v=VVV", 5) == 0
                && strcmp(body + action.body_length - 6u, "&go=Go") == 0);
            /* Both ways of running the action put those bytes on the wire:
               the fixture matches only the exact body's hash. */
            char error[256] = {0};
            NavigationSession *navigation = browser_engine_navigation(engine);
            ControllerAction refused = {0};
            lxb_dom_node_t *submitter = form_test_node(engine, "go");
            budget_inject_failure_after(navigation->budget, 0u);
            bool built = controller_build_form_action(
                browser_engine_controller(engine), submitter->parent,
                submitter, true, &refused);
            budget_clear_failure_injection(navigation->budget);
            CHECK(!built && refused.type == CONTROLLER_ACTION_NONE
                && refused.form_not_sent && refused.body_length == 0);
            CHECK(fetch_trace_replay_begin_response_keyed(
                TILEFINCH_TEST_SOURCE_DIR "/tests/fixtures/http-form-large",
                error, sizeof(error)));
            bool executed = browser_engine_execute_action(
                engine, &action, 65536, 1000);
            if (!executed)
                fprintf(stderr, "large form execute: %s\n",
                        browser_engine_last_error(engine));
            fetch_trace_end();
            CHECK(executed && form_test_node(engine, "done") != NULL);
            browser_engine_destroy(engine);
            engine = form_test_engine(false, page, length);
            CHECK(engine != NULL);
            navigation = browser_engine_navigation(engine);
            memset(&action, 0, sizeof(action));
            CHECK(browser_engine_focus_node(engine, form_test_node(engine, "go"))
                && browser_engine_activate(engine, &action));
            CHECK(fetch_trace_replay_begin_response_keyed(
                TILEFINCH_TEST_SOURCE_DIR "/tests/fixtures/http-form-large",
                error, sizeof(error)));
            CHECK(browser_engine_begin_navigation_action(
                      engine, &action, 65536, 1000)
                && journey_finish_navigation(engine) == 0
                && navigation->page.loaded
                && form_test_node(engine, "done") != NULL);
            fetch_trace_end();
        } else {
            CHECK(!activated && action.form_not_sent);
        }
        browser_engine_destroy(engine);
    }
    free(page);

    /* Without an authored value, option text uses the DOM text arena.
       Substitute a populated small arena during serialization so the
       temporary copy reliably needs a new Budget allocation, even if the
       real arena happens to have space or a suitable cached block. */
    static const char option_page[] =
        "<!doctype html><form method=post action='/step'>"
        "<select name=pick><option selected>"
        "abcdefghijklmnopqrstuvwxabcdefghijklmnopqrstuvwxyz"
        "abcdefghijklmnopqrstuvwxyz</select>"
        "<button id=go name=go value=Go>Go</button></form>";
    BrowserEngine *engine = form_test_engine(
        false, option_page, sizeof(option_page) - 1u);
    CHECK(engine != NULL);
    NavigationSession *navigation = browser_engine_navigation(engine);
    lxb_dom_node_t *submitter = form_test_node(engine, "go");
    CHECK(submitter != NULL);
    lexbor_mraw_t scratch = {0};
    CHECK(lexbor_mraw_init(&scratch, 32u) == LXB_STATUS_OK
        && lexbor_mraw_alloc(&scratch, 16u) != NULL);
    lxb_dom_document_t *dom = submitter->owner_document;
    lexbor_mraw_t *text_arena = dom->text;
    dom->text = &scratch;
    size_t injected_before = navigation->budget->injected_failure_count;
    budget_inject_failure_after(navigation->budget, 0u);
    ControllerAction action = {0};
    bool built = controller_build_form_action(browser_engine_controller(engine),
        submitter->parent, submitter, true, &action);
    budget_clear_failure_injection(navigation->budget);
    dom->text = text_arena;
    lexbor_mraw_destroy(&scratch, false);
    CHECK(navigation->budget->injected_failure_count == injected_before + 1u);
    CHECK(!built && action.type == CONTROLLER_ACTION_NONE
        && action.form_not_sent && action.body_length == 0);
    CHECK(controller_build_form_action(browser_engine_controller(engine),
        submitter->parent, submitter, true, &action)
        && strcmp(controller_action_body(&action),
            "pick=abcdefghijklmnopqrstuvwxabcdefghijklmnopqrstuvwxyz"
            "abcdefghijklmnopqrstuvwxyz&go=Go") == 0);
    browser_engine_destroy(engine);
    return 0;
}

/* A submit button's own attributes decide where and how the form goes. */
int test_form_submitter_overrides(void)
{
    static const char validation[] =
        "<!doctype html><input required form=f name=q>"
        "<form id=f action='/send'><button id=submit>Send</button>"
        "<button id=skip formnovalidate>Skip</button></form>"
        "<form id=n novalidate><input required><button id=go>Go</button></form>";
    for (unsigned script = 0; script < 2; script++) {
        BrowserEngine *e = form_test_engine(script != 0, validation, sizeof(validation) - 1);
        CHECK(e != NULL);
        BrowserController *c = browser_engine_controller(e);
        ControllerAction result = {0};
        lxb_dom_node_t *f = form_test_node(e, "f");
        CHECK(controller_build_form_action(c, f, form_test_node(e, "submit"), true, &result)
              && result.type == CONTROLLER_ACTION_NONE && !result.body_length);
        CHECK(controller_build_form_action(c, f, form_test_node(e, "skip"), true, &result)
              && result.type == CONTROLLER_ACTION_FORM_SUBMIT);
        CHECK(controller_build_form_action(c, form_test_node(e, "n"),
              form_test_node(e, "go"), true, &result) && result.type == CONTROLLER_ACTION_FORM_SUBMIT);
        CHECK(controller_build_form_action(c, f, NULL, false, &result)
              && result.type == CONTROLLER_ACTION_FORM_SUBMIT);
        browser_engine_destroy(e);
    }
    static const char page[] =
        "<!doctype html><form id=f method=post action='/form'>"
        "<input name=a value=1>"
        "<button id=other formaction='/other'>O</button>"
        "<button id=get formaction='/got?stale=1#done' formmethod=get "
        "formenctype='multipart/form-data'>G</button></form>"
        "<form method=get action='/q'><input name=a value=1>"
        "<button id=post formmethod=post>P</button></form>";
    for (unsigned script = 0; script < 2; script++) {
        BrowserEngine *engine = form_test_engine(
            script != 0, page, sizeof(page) - 1u);
        CHECK(engine != NULL);
        ControllerAction action = {0};
        CHECK(browser_engine_focus_node(engine, form_test_node(engine, "other"))
            && browser_engine_activate(engine, &action)
            && strcmp(action.url, "https://form.test/other") == 0
            && strcmp(action.method, "POST") == 0);
        CHECK(browser_engine_focus_node(engine, form_test_node(engine, "get"))
            && browser_engine_activate(engine, &action)
            && strcmp(action.url, "https://form.test/got?a=1#done") == 0
            && strcmp(action.method, "GET") == 0);
        CHECK(browser_engine_focus_node(engine, form_test_node(engine, "post"))
            && browser_engine_activate(engine, &action)
            && strcmp(action.url, "https://form.test/q") == 0
            && strcmp(action.method, "POST") == 0
            && strcmp(controller_action_body(&action), "a=1") == 0);
        browser_engine_destroy(engine);
    }
    static const char ownership[] =
        "<!doctype html><input form=f name=before value=outside>"
        "<form id=f method=post action='/send'>"
        "<input id=inside name=inside value='a*b~'>"
        "<input form=other name=skip value=wrong>"
        "<select multiple name=pick><option selected value=one>One"
        "<optgroup disabled><option selected value=bad>Bad</optgroup>"
        "<option selected>two</select>"
        "<select multiple name=empty><option>unselected</select></form>"
        "<form id=other></form>"
        "<button id=external form=f name=submit value=external>Go</button>";
    BrowserEngine *engine = form_test_engine(false, ownership,
                                               sizeof(ownership) - 1u);
    CHECK(engine != NULL);
    ControllerAction action = {0};
    CHECK(browser_engine_focus_node(engine, form_test_node(engine, "inside"))
        && browser_engine_activate(engine, &action)
        && strcmp(controller_action_body(&action),
                  "before=outside&inside=a*b%7E&pick=one&pick=two"
                  "&submit=external") == 0);
    browser_engine_destroy(engine);

    static const char encodings[] =
        "<!doctype html><form id=f method=post action='/send'>"
        "<textarea name=a>x\ny</textarea>"
        "<button id=plain formenctype='text/plain'>Plain</button>"
        "<button id=multipart formenctype='multipart/form-data'>Multi</button>"
        "</form><script>document.getElementById('f').addEventListener("
        "'formdata',e=>e.formData.set('a','changed\\nline'))</script>";
    for (unsigned script = 0; script < 2; script++) {
        engine = form_test_engine(script != 0, encodings, sizeof(encodings) - 1u);
        CHECK(engine != NULL);
        CHECK(browser_engine_focus_node(engine, form_test_node(engine, "plain"))
            && browser_engine_activate(engine, &action)
            && strcmp(action.content_type, "text/plain") == 0
            && strcmp(controller_action_body(&action),
                      script ? "a=changed\r\nline\r\n" : "a=x\r\ny\r\n") == 0);
        CHECK(browser_engine_focus_node(engine, form_test_node(engine, "multipart"))
            && browser_engine_activate(engine, &action));
        static const char mime[] = "multipart/form-data; boundary=";
        CHECK(strncmp(action.content_type, mime, sizeof(mime) - 1u) == 0);
        char expected[192];
        const char *boundary = action.content_type + sizeof(mime) - 1u;
        int expected_length = snprintf(expected, sizeof(expected),
            "--%s\r\nContent-Disposition: form-data; name=\"a\"\r\n\r\n"
            "%s\r\n--%s--\r\n", boundary,
            script ? "changed\r\nline" : "x\r\ny", boundary);
        CHECK(expected_length > 0
            && (size_t) expected_length == action.body_length
            && memcmp(controller_action_body(&action), expected, action.body_length) == 0);
        browser_engine_destroy(engine);
    }
    return 0;
}

/* Finishing the native keyboard commits the field: input, then one bubbling
   change. Finishing it again with the text unchanged reports nothing, as
   nothing was typed. */
int test_keyboard_commit_fires_change(void)
{
    static const char page[] =
        "<!doctype html><title>T</title><form><input id=who name=n value=a>"
        "</form><script>globalThis.seen=[];for(const type of ['input','change'])"
        "document.addEventListener(type,function(e){"
        "seen.push(e.type+':'+e.target.value)});</script>";
    BrowserEngine *engine = form_test_engine(true, page, sizeof(page) - 1u);
    CHECK(engine != NULL);
    NavigationSession *navigation = browser_engine_navigation(engine);
    CHECK(browser_engine_focus_node(engine, form_test_node(engine, "who"))
        && browser_engine_replace_text(engine, "abc", 3u)
        && browser_engine_replace_text(engine, "abc", 3u));
    CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
        "globalThis.pocSummary=seen.join(',')",
        "<seen>", &navigation->page.script_result));
    if (strcmp(navigation->page.script_result.summary,
               "input:abc,change:abc") != 0)
        fprintf(stderr, "keyboard commit events: %s\n",
                navigation->page.script_result.summary);
    CHECK(strcmp(navigation->page.script_result.summary,
                 "input:abc,change:abc") == 0);
    browser_engine_destroy(engine);
    return 0;
}

/* HTTP 204 keeps the current document: the user stays on the page rather than
   on a blank one, with history as it was. */
int test_no_content_navigation_stays(void)
{
    static const char page[] =
        "<!doctype html><title>Stays</title><p id=p>Still here</p>";
    BrowserEngine *engine = form_test_engine(false, page, sizeof(page) - 1u);
    CHECK(engine != NULL);
    char error[256] = {0};
    NavigationSession *navigation = browser_engine_navigation(engine);
    size_t history = navigation->history_count;
    CHECK(fetch_trace_replay_begin_response_keyed(
        TILEFINCH_TEST_SOURCE_DIR "/tests/fixtures/http-no-content",
        error, sizeof(error)));
    CHECK(browser_engine_begin_navigation_url(
        engine, "http://127.0.0.1:8781/no-content", 65536, 1000, true));
    BrowserNavigationJobStatus status = browser_engine_navigation_status(engine);
    for (unsigned pump = 0; pump < 256
         && status == BROWSER_NAVIGATION_JOB_PENDING; pump++)
        status = browser_engine_pump_navigation(engine, NULL);
    if (status != BROWSER_NAVIGATION_JOB_CANCELLED)
        fprintf(stderr, "no content status=%d error=%s\n", (int) status,
                browser_engine_last_error(engine));
    CHECK(status == BROWSER_NAVIGATION_JOB_CANCELLED);
    const NavigationEntry *current = navigation_current(navigation);
    CHECK(navigation->page.loaded && navigation->history_count == history
        && current != NULL && strcmp(current->url, "https://form.test/") == 0
        && form_test_node(engine, "p") != NULL
        && browser_engine_render_frame(engine, NULL));
    fetch_trace_end();
    browser_engine_destroy(engine);
    return 0;
}

/* A module's static dependencies are requested in parallel once it
   arrives, and the synchronous graph load consumes those requests instead of
   issuing its own one at a time (chatgpt.com's serialized imports froze the
   PSP for 35-53 s). The fixture's dynamic import of late.js pulls a.js and
   b.js; both must come from prefetches. */
int test_module_dependency_prefetch(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.resources.enabled = false;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL && fetch_trace_replay_begin_response_keyed(
        TILEFINCH_TEST_SOURCE_DIR "/tests/fixtures/http-module-prefetch",
        error, sizeof(error)));
    size_t started_before = 0, consumed_before = 0;
    script_loader_module_prefetch_totals(&started_before, &consumed_before);
    CHECK(browser_engine_begin_navigation_url(
              engine, "http://127.0.0.1:8781/index.html", 65536, 1000, true)
          && journey_finish_navigation(engine) == 0);
    NavigationSession *navigation = browser_engine_navigation(engine);
    for (unsigned tick = 0; tick < 64
         && strcmp(navigation->page.script_result.summary, "late=3") != 0;
         tick++)
        (void) browser_engine_advance_runtime(engine, 16u, 4u, NULL);
    size_t started = 0, consumed = 0;
    script_loader_module_prefetch_totals(&started, &consumed);
    if (strcmp(navigation->page.script_result.summary, "late=3") != 0
        || started - started_before != 2u
        || consumed - consumed_before != 2u)
        fprintf(stderr, "module prefetch summary=%s started=%zu "
                "consumed=%zu\n", navigation->page.script_result.summary,
                started - started_before, consumed - consumed_before);
    CHECK(strcmp(navigation->page.script_result.summary, "late=3") == 0
          && started - started_before == 2u
          && consumed - consumed_before == 2u);
    fetch_trace_end();
    browser_engine_destroy(engine);
    return 0;
}

/* The PSP defers page-script navigations so they run as cooperative jobs.
   With deferral on, advancing the runtime must leave the page in place and
   hand the request to the frontend instead of loading it synchronously. */
static int test_deferred_script_navigation_on_clock(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.resources.enabled = false;
    static const char page[] =
        "<!doctype html><title>Recovering</title><p>startup</p><script>"
        "setTimeout(function(){location.replace('/again')},0)</script>";
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL);
    browser_engine_set_defer_script_navigation(engine, true);
    CHECK(browser_engine_commit_html(engine, "https://recover.test/start",
        page, sizeof(page) - 1u, true));
    char url[NAVIGATION_URL_LIMIT] = {0};
    bool record_history = true;
    CHECK(!browser_engine_take_script_navigation(
        engine, url, sizeof(url), &record_history));
    for (unsigned tick = 0; tick < 4; tick++)
        (void) browser_engine_advance_runtime(engine, 16u, 4u, NULL);
    NavigationSession *navigation = browser_engine_navigation(engine);
    const NavigationEntry *entry = navigation_current(navigation);
    CHECK(entry != NULL
        && strcmp(entry->url, "https://recover.test/start") == 0
        && navigation->page.loaded);
    BrowserDeferredNavigation next;
    navigation->page.refresh.offer_notice = true;
    CHECK(browser_engine_take_deferred_navigation(engine, &next) == BROWSER_DEFERRED_URL
        && strcmp(next.destination.url, "https://recover.test/again") == 0
        && !next.destination.record_history
        && strcmp(navigation->intent.initiator_url,
                  "https://recover.test/start") == 0);
    CHECK(browser_engine_take_deferred_navigation(engine, &next) == BROWSER_DEFERRED_REFRESH_OFFERED);
    CHECK(browser_engine_take_deferred_navigation(engine, &next) == BROWSER_DEFERRED_NONE);

    static const char form[] =
        "<form id=f method=post action='/send'><input name=q value=one></form>"
        "<script>setTimeout(function(){document.getElementById('f').submit();"
        "location.href='/after'},0)</script>";
    CHECK(browser_engine_commit_html(engine, "https://recover.test/start",
        form, sizeof(form) - 1u, true));
    for (unsigned tick = 0; tick < 4; tick++)
        (void) browser_engine_advance_runtime(engine, 16u, 4u, NULL);
    CHECK(browser_engine_take_deferred_navigation(engine, &next) == BROWSER_DEFERRED_FORM
        && next.form.type == CONTROLLER_ACTION_FORM_SUBMIT
        && strcmp(next.form.url, "https://recover.test/send") == 0
        && strcmp(controller_action_body(&next.form), "q=one") == 0);
    CHECK(browser_engine_take_deferred_navigation(engine, &next) == BROWSER_DEFERRED_URL
        && next.destination.record_history
        && strcmp(next.destination.url, "https://recover.test/after") == 0);
    navigation->page.refresh.stop_notice = true;
    CHECK(browser_engine_take_deferred_navigation(engine, &next) == BROWSER_DEFERRED_REFRESH_STOPPED);
    CHECK(browser_engine_take_deferred_navigation(engine, &next) == BROWSER_DEFERRED_NONE);
    browser_engine_destroy(engine);
    return 0;
}

/* history.go() into another document: the frontend gets the entry's address
   and the load that follows moves the cursor. The page sees that the entry
   exists, never where it leads. */
static int test_deferred_script_traversal(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.resources.enabled = false;
    static const char first[] =
        "<!doctype html><title>First</title><p>one</p><script>"
        "history.replaceState({a:[1]},'');history.pushState('two','','?2')"
        "</script>";
    static const char second[] =
        "<!doctype html><title>Second</title><p>two</p><script>"
        "document.title=history.length+':'+history.state;"
        "setTimeout(function(){history.go(9);history.back()},0)</script>";
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL);
    browser_engine_set_defer_script_navigation(engine, true);
    CHECK(browser_engine_commit_html(engine, "https://one.test/a", first,
                                     sizeof(first) - 1u, true));
    CHECK(browser_engine_commit_html(engine, "https://two.test/b", second,
                                     sizeof(second) - 1u, true));
    NavigationSession *nav = browser_engine_navigation(engine);
    CHECK(nav->history_count == 3 && nav->history_index == 2
        && strcmp(nav->page.document.title, "3:null") == 0);
    CHECK(nav->history[0].script_state != NULL
        && nav->history[1].script_state != NULL
        && strstr(nav->history[1].script_state, "two") != NULL
        && nav->history[2].script_state == NULL);
    for (unsigned tick = 0; tick < 4; tick++)
        (void) browser_engine_advance_runtime(engine, 16u, 4u, NULL);
    BrowserDeferredNavigation next;
    CHECK(browser_engine_take_deferred_navigation(engine, &next)
              == BROWSER_DEFERRED_URL
        && !next.destination.record_history
        && strcmp(next.destination.url, "https://one.test/a?2") == 0);
    CHECK(browser_engine_begin_navigation_url(
        engine, next.destination.url, 524288, 5000,
        next.destination.record_history));
    CHECK(nav->history_index == 1 && nav->history_count == 3
        && nav->visit == SCRIPT_VISIT_TRAVERSE);
    browser_engine_cancel_navigation(engine, "traversal cancelled");
    CHECK(nav->history_index == 2);

    /* Recreate the realm, first at the original address, then at a
       different effective address as for a redirect. */
    static const char restored[] =
        "<!doctype html><title>Restored</title><p>restored</p><script>"
        "globalThis.initial=history.state;"
        "globalThis.initialBack=navigation.canGoBack</script>";
    const NavigationEntry *entry;
    CHECK(navigation_back(nav, &entry));
    nav->next_visit = SCRIPT_VISIT_TRAVERSE;
    CHECK(navigation_commit_html(nav, navigation_begin(nav), "https://one.test/a?2",
        restored, sizeof(restored) - 1u, 480, NULL, NULL, false));
    navigation_bind_history_document(nav);
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "if(initial!=='two')throw Error('missing state');"
        "document.title=[initialBack,navigation.canGoBack,navigation.entries().length,"
        "navigation.currentEntry.index].join(':');"
        "navigation.back().finished.then(()=>{document.title+=':'+history.state.a[0]"
        "+':'+navigation.canGoForward})",
        "<restored-navigation>", &nav->page.script_result));
    for (unsigned tick = 0; tick < 4; tick++)
        (void) browser_engine_advance_runtime(engine, 16u, 4u, NULL);
    CHECK(strcmp(nav->page.document.title, "true:true:2:1:1:true") == 0);
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "navigation.forward().finished.then(()=>{document.title=history.state})",
        "<restored-forward>", &nav->page.script_result));
    for (unsigned tick = 0; tick < 4; tick++)
        (void) browser_engine_advance_runtime(engine, 16u, 4u, NULL);
    CHECK(nav->history_index == 1 && strcmp(nav->page.document.title, "two") == 0);
    for (unsigned visit = 0; visit < 2; visit++) {
        nav->next_visit = visit ? SCRIPT_VISIT_RELOAD : SCRIPT_VISIT_TRAVERSE;
        CHECK(navigation_commit_html(nav, navigation_begin(nav), "https://other.test/",
            restored, sizeof(restored) - 1u, 480, NULL, NULL, false));
        navigation_bind_history_document(nav);
        CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
            "document.title=String(initial)+':'+history.state+':'+initialBack",
            "<redirected-state>", &nav->page.script_result));
        CHECK(strcmp(nav->page.document.title, "null:null:false") == 0);
    }
    CHECK(nav->history[1].script_history_position == 0 && !nav->history[1].script_state);
    browser_engine_destroy(engine);
    return 0;
}

/* This test is about script-navigation deferral, not the script watchdog.
   A commit on a JavaScript-enabled engine creates the page realm under
   the 10 s script watchdog, which reads the platform monotonic clock. A
   host stall of 10 s inside the commit (seen at high load; reproduced by
   stopping the process for 11 s) interrupted it, and the commit failed with
   "InternalError: interrupted". On the CPU-paced clock
   (tilefinch_test_clocks.h) the watchdog counts only this process's CPU
   time, as on an unloaded host. */
int test_deferred_script_navigation(void)
{
    TestCpuPacedClock clock;
    test_cpu_paced_clock_install(&clock);
    int failed = test_deferred_script_navigation_on_clock();
    if (failed == 0) failed = test_deferred_script_traversal();
    tilefinch_platform_set_services(NULL);
    return failed;
}

int test_text_content_does_not_retain_scratch(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.resources.enabled = false;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL);
    static const char page[] = "<!doctype html><div hidden id=large></div>"
        "<div id=small>a<!--excluded--><b>\xc3\xa9</b>c</div><div hidden id=wide></div>";
    CHECK(browser_engine_commit_html(engine, "https://text-memory.test/",
        page, sizeof(page) - 1u, true));
    NavigationSession *nav = browser_engine_navigation(engine);
    lxb_dom_node_t *large = test_reader_find_id(
        lxb_dom_interface_node(nav->page.document.html), "large");
    lxb_dom_node_t *wide = test_reader_find_id(
        lxb_dom_interface_node(nav->page.document.html), "wide");
    CHECK(large != NULL && wide != NULL);
    const size_t part = 160u * 1024u;
    char *source = malloc(part);
    CHECK(source != NULL);
    memset(source, 'x', part);
    BudgetAllocationOwner owner = document_allocation_owner_enter(&nav->page.document);
    for (unsigned i = 0; i < 2; i++) {
        lxb_dom_text_t *text = lxb_dom_document_create_text_node(
            &nav->page.document.html->dom_document,
            (const lxb_char_t *) source, part);
        CHECK(text != NULL && lxb_dom_node_append_child(large,
            lxb_dom_interface_node(text)) == LXB_DOM_EXCEPTION_OK);
    }
    lxb_dom_text_t *tail = lxb_dom_document_create_text_node(
        &nav->page.document.html->dom_document, (const lxb_char_t *) "\xc4\x80", 2);
    CHECK(tail != NULL && lxb_dom_node_append_child(large,
        lxb_dom_interface_node(tail)) == LXB_DOM_EXCEPTION_OK);
    document_allocation_owner_leave(&nav->page.document, owner);
    free(source);
    owner = document_allocation_owner_enter(&nav->page.document);
    for (unsigned i = 0; i < 33000; i++) {
        lxb_dom_text_t *text = lxb_dom_document_create_text_node(
            &nav->page.document.html->dom_document, (const lxb_char_t *) "z", 1);
        CHECK(text != NULL && lxb_dom_node_append_child(wide,
            lxb_dom_interface_node(text)) == LXB_DOM_EXCEPTION_OK);
    }
    document_allocation_owner_leave(&nav->page.document, owner);
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "globalThis.largeTextNode=document.getElementById('large');"
        "globalThis.wideTextNode=document.getElementById('wide');",
        "<text-memory-warm>", &nav->page.script_result));
    size_t before = nav->budget->categories[BUDGET_CATEGORY_DOM].current;
    uint64_t started = tilefinch_platform_monotonic_time_us();
    bool text_read_okay = script_runtime_evaluate_diagnostic(nav->page.runtime,
        "(()=>{for(let i=0;i<8;i++){const t=largeTextNode.textContent;"
        "if(t.length!==327681||t[0]!=='x'||t.charCodeAt(t.length-1)!==256)throw Error('text');}"
        "if(wideTextNode.textContent.length!==33000)throw Error('truncated wide tree');"
        "const s=document.getElementById('small');"
        "if(s.textContent!=='a\u00e9c'||s.childNodes[1].textContent!=='excluded')"
        "throw Error('text semantics');})()",
        "<text-memory-read>", &nav->page.script_result);
    if (!text_read_okay) fprintf(stderr, "text-memory: %s\n", nav->page.script_result.error);
    CHECK(text_read_okay);
    size_t after = nav->budget->categories[BUDGET_CATEGORY_DOM].current;
    printf("text-content-memory: bytes=%zu reads=8 dom-before=%zu dom-after=%zu elapsed-us=%llu\n",
        part * 2u, before, after,
        (unsigned long long)(tilefinch_platform_monotonic_time_us() - started));
    CHECK(after == before);
    (void)script_runtime_collect_and_trim(nav->page.runtime);
    size_t heap_before = script_runtime_heap_used(nav->page.runtime);
    JS_SetMemoryLimit(nav->page.runtime->runtime,
        heap_before + part * 2u + 128u * 1024u);
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "globalThis.heldText=largeTextNode.textContent;",
        "<text-memory-retain>", &nav->page.script_result));
    (void)script_runtime_collect_and_trim(nav->page.runtime);
    size_t heap_after = script_runtime_heap_used(nav->page.runtime);
    /* One late wide character must not double all preceding ASCII text.
       Include ample fixed overhead for the bounded immutable chunk graph. */
    CHECK(heap_after <= heap_before + part * 2u + 128u * 1024u);
    JS_SetMemoryLimit(nav->page.runtime->runtime, nav->page.runtime->base_memory_limit);
    CHECK(browser_engine_shutdown(engine));
    BrowserEngineMetrics metrics = {0};
    CHECK(browser_engine_metrics(engine, &metrics) && metrics.budget_current == 0);
    browser_engine_destroy(engine);
    return 0;
}

int test_loading_interaction_journey(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.resources.enabled = false;
    config.tile_capacity = 8;
    char html[16384];
    size_t used = (size_t) snprintf(html, sizeof(html),
        "<!doctype html><title>Interaction journey</title><style>"
        "body{margin:4px}a{display:block;height:100px}"
        "a:focus{outline:3px solid red}summary{height:30px}</style>"
        "<body><details id=section><summary id=toggle>History</summary>"
        "<p>Expanded article prose remains usable while tasks wait.</p>"
        "</details>");
    for (unsigned i = 0; i < 12; i++) {
        int n = snprintf(html + used, sizeof(html) - used,
            "<a id=result%u href='/watch/%u'>Result %u with useful title</a>", i, i, i);
        CHECK(n > 0 && (size_t) n < sizeof(html) - used);
        used += (size_t) n;
    }
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL);
    uint64_t focus_times[32] = {0};
    size_t sample_count = 0;
    for (unsigned cycle = 0; cycle < 4; cycle++) {
        if (cycle == 2) {
            browser_engine_destroy(engine);
            /* Exercise a roomier host cache too; PSP's shipped cap stays 8. */
            config.device.maximum_tile_capacity = 16;
            config.tile_capacity = 16;
            engine = browser_engine_create(&config, error, sizeof(error));
            CHECK(engine != NULL);
        }
        CHECK(browser_engine_commit_html(engine, "https://journey.test/page",
            html, used, true));
        NavigationSession *navigation = browser_engine_navigation(engine);
        CHECK(navigation != NULL && navigation->page.runtime != NULL);
        CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
            "globalThis.journeyTimer=setInterval(()=>{},1000)",
            "<journey-pending-task>", &navigation->page.script_result));
        CHECK(navigation->page.script_result.pending_tasks != 0);
        BrowserEngineMetrics before = {0}, after = {0};
        CHECK(browser_engine_metrics(engine, &before));
        CHECK(browser_engine_render_frame(engine, NULL));
        CHECK(browser_engine_metrics(engine, &after));
        /* Foreground publication must only schedule optional prefetch. */
        CHECK(after.idle_slices == before.idle_slices);
        CHECK(after.idle_jobs_scheduled > before.idle_jobs_scheduled);
        size_t pixel_count = 0;
        const uint16_t *initial_pixels = browser_engine_framebuffer(engine, &pixel_count);
        uint64_t previous = frame_checksum(initial_pixels, pixel_count);
        lxb_dom_node_t *first_result = test_reader_find_id(
            lxb_dom_interface_node(navigation->page.document.html), "result0");
        CHECK(first_result != NULL);
        bool focused = browser_engine_focus_node(engine, first_result);
        if (!focused) fprintf(stderr, "journey focus failed: links=%zu controls=%zu error=%s\n",
            navigation->page.layout.link_count, navigation->page.layout.control_count,
            browser_engine_last_error(engine));
        CHECK(focused);
        for (unsigned press = 0; press < 8; press++) {
            uint64_t started = tilefinch_platform_monotonic_time_us();
            CHECK(browser_engine_focus_direction(engine, CONTROLLER_FOCUS_DOWN));
            CHECK(browser_engine_metrics(engine, &before));
            BrowserRenderJobStatus status = BROWSER_RENDER_JOB_PENDING;
            for (unsigned slice = 0; slice < 128
                 && status == BROWSER_RENDER_JOB_PENDING; slice++)
                status = browser_engine_render_frame_bounded(engine, 1000, 1);
            CHECK(status == BROWSER_RENDER_JOB_COMPLETE);
            focus_times[sample_count++] = tilefinch_platform_monotonic_time_us() - started;
            const uint16_t *pixels = browser_engine_framebuffer(engine, &pixel_count);
            uint64_t next = frame_checksum(pixels, pixel_count);
            CHECK(next != previous);
            previous = next;
            CHECK(browser_engine_metrics(engine, &after)
                && after.idle_slices == before.idle_slices);
            CHECK(navigation->page.script_result.pending_tasks != 0);
            ControllerAction action = {0};
            CHECK(browser_engine_activate(engine, &action)
                && action.type == CONTROLLER_ACTION_NAVIGATE
                && strstr(action.url, "/watch/") != NULL);
        }
        CHECK(navigation_current(navigation)->scroll_y > 272);
        for (unsigned direction = 0; direction < 2; direction++) {
            size_t baseline_foreground = 0, baseline_total = 0;
            uint64_t scroll_frames[64] = {0};
            for (unsigned prefetch = 0; prefetch < 2; prefetch++) {
                CHECK(browser_engine_scroll_to_edge(engine, direction != 0)
                    && browser_engine_refresh_render_shell(engine)
                    && browser_engine_render_frame(engine, NULL));
                const TileCache *cache = browser_engine_render_metrics_view(engine);
                size_t foreground_tiles = 0, total_before = cache->rasterized;
                for (unsigned held = 0; held < 64; held++) {
                    CHECK(browser_engine_scroll_by(engine, direction ? -8 : 8));
                    size_t before_tiles = cache->rasterized;
                    CHECK(browser_engine_render_frame(engine, NULL));
                    foreground_tiles += cache->rasterized - before_tiles;
                    const uint16_t *pixels = browser_engine_framebuffer(engine, &pixel_count);
                    uint64_t checksum = frame_checksum(pixels, pixel_count);
                    if (prefetch) CHECK(checksum == scroll_frames[held]);
                    else scroll_frames[held] = checksum;
                    if (prefetch) (void) tile_cache_run_idle_work(
                        browser_engine_render_shell(engine), 1000, 1);
                }
                size_t total_tiles = cache->rasterized - total_before;
                if (!prefetch) {
                    baseline_foreground = foreground_tiles;
                    baseline_total = total_tiles;
                } else {
                    CHECK(foreground_tiles <= baseline_foreground);
                    CHECK(total_tiles <= baseline_total);
                }
                if (cycle % 2 == 0) fprintf(stderr, "held-scroll: capacity=%zu direction=%u prefetch=%u foreground-tiles=%zu total-tiles=%zu\n",
                    config.tile_capacity, direction, prefetch, foreground_tiles, total_tiles);
            }
        }
        /* A shell replacement resets its local frame count but must not
           strand input-to-publication diagnostics in this navigation. */
        CHECK(browser_engine_scroll_to_edge(engine, false)
            && browser_engine_render_frame(engine, NULL));
        uint64_t shell_serial = browser_engine_render_shell_serial(engine);
        CHECK(browser_engine_refresh_render_shell(engine)
            && browser_engine_render_shell_serial(engine) != shell_serial
            && browser_engine_render_metrics_view(engine)->frames_rendered == 0
            && browser_engine_render_frame(engine, NULL));
        lxb_dom_node_t *toggle = test_reader_find_id(
            lxb_dom_interface_node(navigation->page.document.html), "toggle");
        lxb_dom_node_t *section = test_reader_find_id(
            lxb_dom_interface_node(navigation->page.document.html), "section");
        CHECK(toggle != NULL && section != NULL);
        int collapsed_height = navigation->page.layout.height;
        ControllerAction disclosure = {0};
        CHECK(browser_engine_focus_node(engine, toggle)
            && browser_engine_activate(engine, &disclosure)
            && disclosure.type == CONTROLLER_ACTION_CONTROL
            && navigation->page.layout.height > collapsed_height
            && browser_engine_render_frame(engine, NULL));
        size_t open_length = 0;
        CHECK(document_attribute(section, "open", &open_length) != NULL);
        /* Pending raster work is cancelable and restarting it remains safe. */
        CHECK(browser_engine_scroll_by(engine, 200));
        (void) browser_engine_render_frame_bounded(engine, 1, 1);
        browser_engine_cancel_render_job(engine);
        CHECK(!browser_engine_render_frame_pending(engine)
            && browser_engine_render_frame(engine, NULL));
        bool changed = false;
        (void) browser_engine_run_idle_work(engine, &changed);
        CHECK(browser_engine_metrics(engine, &after)
            && after.idle_slices > before.idle_slices);
        /* Cancellation and admission refusal must leave the incumbent
           interactive, including its pending realm tasks and render owner. */
        CHECK(fetch_trace_replay_begin(TILEFINCH_TEST_SOURCE_DIR
            "/tests/fixtures/http-browser-engine-async", error, sizeof(error)));
        CHECK(browser_engine_begin_navigation_url(engine,
            "https://async-engine.test/page", 65536, 1000, true));
        browser_engine_cancel_navigation(engine, "journey cancellation");
        fetch_trace_end();
        CHECK(navigation->page.loaded && browser_engine_render_frame(engine, NULL));
        Budget *budget = navigation->budget;
        size_t limit = budget->limit;
        budget->limit = budget->current;
        bool admitted = browser_engine_begin_navigation_url(engine,
            "https://journey.test/refused", 65536, 1000, true);
        budget->limit = limit;
        CHECK(!admitted && navigation->page.loaded
            && browser_engine_focus_direction(engine, CONTROLLER_FOCUS_UP)
            && browser_engine_render_frame(engine, NULL));
        /* Model the page lifecycle around a native-player handoff without
           creating a second media pipeline or producing audio in host tests. */
        CHECK(browser_engine_set_page_visibility(engine, false));
        browser_engine_suspend_page_presentations(engine);
        CHECK(browser_engine_set_page_visibility(engine, true)
            && browser_engine_focus_direction(engine, CONTROLLER_FOCUS_DOWN)
            && browser_engine_render_frame(engine, NULL));
        CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
            "globalThis.journeyChild=document.createElement('iframe');"
            "journeyChild.srcdoc='<p>Bounded child document</p>';"
            "document.body.appendChild(journeyChild)",
            "<journey-frame>", &navigation->page.script_result));
        for (unsigned tick = 0; tick < 8; tick++) {
            bool damage = false;
            CHECK(browser_engine_advance_runtime(engine, 16, 4, &damage));
        }
        /* srcdoc uses the local frame realm, not a remote NavigationFrame
           slot. Exercise that realm before detaching and replacing its page. */
        CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
            "journeyChild.contentDocument.title='Journey child';"
            "if(journeyChild.contentWindow.document.title!=='Journey child')"
            "throw new Error('child realm not usable')",
            "<journey-frame-check>", &navigation->page.script_result));
        CHECK(script_runtime_evaluate_diagnostic(navigation->page.runtime,
            "journeyChild.parentNode.removeChild(journeyChild);journeyChild=null",
            "<journey-frame-retire>", &navigation->page.script_result));
        for (unsigned tick = 0; tick < 8; tick++) {
            bool damage = false;
            CHECK(browser_engine_advance_runtime(engine, 16, 4, &damage));
        }
        CHECK(browser_engine_render_frame(engine, NULL));
    }
    /* Fixed sample storage and insertion sort keep the reporting bounded. */
    for (size_t i = 1; i < sample_count; i++) {
        uint64_t value = focus_times[i];
        size_t at = i;
        while (at != 0 && focus_times[at - 1] > value) {
            focus_times[at] = focus_times[at - 1];
            at--;
        }
        focus_times[at] = value;
    }
    printf("interaction-journey: focus-to-raster-us n=%zu p50=%llu p95=%llu max=%llu\n",
        sample_count, (unsigned long long) focus_times[sample_count / 2],
        (unsigned long long) focus_times[(sample_count * 95u - 1u) / 100u],
        (unsigned long long) focus_times[sample_count - 1]);
    CHECK(browser_engine_shutdown(engine));
    BrowserEngineMetrics final = {0};
    CHECK(browser_engine_metrics(engine, &final)
        && final.budget_current == 0 && final.budget_active_allocations == 0
        && final.budget_external_reserved == 0);
    browser_engine_destroy(engine);
    return 0;
}

static bool geometry_records_flush(void *opaque)
{
    return navigation_relayout(opaque);
}

/* Used-geometry reads (width, height, padding) answered from the
   computed-style geometry records must equal the full ancestor walk. The
   first pass mutates the document before each property read, so every
   read walks; the second reads the same elements cyclically in one epoch,
   as Internet Archive search does, over more ancestors than the 64-entry
   ring holds. `mode` 1 adds a container query (records stay off: the
   walk's unit basis can depend on the ancestors it resolved), mode 2 an
   element with more ancestors than a walk takes. */
static int computed_style_geometry_records_case(int mode)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    config.memory_limit = 24u * MIB;
    config.javascript.enabled = true;
    /* The uncached reference walk is slow in a sanitizer build; this case
       compares values, not time. */
    config.javascript.runtime_timeout_ms = 120000;
    config.resources.enabled = false;
    char page[2048];
    int page_length = snprintf(page, sizeof(page),
        "<!doctype html><style>body{margin:0}"
        "#root{width:440px;padding:0 5%%}"
        ".col{padding:0 10%% 0 4%%}.cont{display:contents}"
        ".inl{padding:0 7%%}"
        ".rel{position:relative;width:300px;padding:0 12px}"
        ".leaf{width:50%%;height:7px;padding:1px 10%% 2px 5%%}"
        ".abs{position:absolute;top:0;left:0;width:40px}"
        ".fix{position:fixed;top:0;left:0;width:30px}"
        ".leaf::before{content:'';display:block;padding-left:10%%}"
        ".deep{padding-left:1%%}%s</style><div id=root></div>",
        mode == 1 ? "#root{container-type:inline-size}"
                    "@container (min-width:100px){.leaf{padding-left:3cqw}}"
                  : "");
    CHECK(page_length > 0 && (size_t) page_length < sizeof(page));
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL);
    CHECK(browser_engine_commit_html(engine, "https://geometry-records.test/",
        page, (size_t) page_length, true));
    NavigationSession *navigation = browser_engine_navigation(engine);
    CHECK(navigation != NULL && navigation->page.runtime != NULL);
    ScriptRuntime *runtime = navigation->page.runtime;
    script_runtime_set_synchronous_layout_callback(runtime,
        geometry_records_flush, navigation);
    ScriptResult result = {0};
    char build[2048];
    int build_length = snprintf(build, sizeof(build),
        "(()=>{const root=document.getElementById('root'),el=(t,c)=>{"
        "const e=document.createElement(t);e.className=c;return e};"
        "globalThis.leaves=[];"
        "for(let i=0;i<%d;i++){const a=el(i%%3?'div':'span',"
        "['inl','col','cont'][i%%3]),b=el('div','col'),"
        "c=el('div',i%%4?'col':'rel'),"
        "leaf=el('div','leaf'+(i%%4?(i%%9?'':' fix'):' abs'));"
        "c.appendChild(leaf);b.appendChild(c);a.appendChild(b);"
        "root.appendChild(a);leaves.push(leaf)}"
        "if(%d){let at=root;for(let i=0;i<70;i++){const d=el('div','deep');"
        "at.appendChild(d);at=d}const leaf=el('div','leaf');"
        "at.appendChild(leaf);leaves.push(leaf)}"
        "let n=0;globalThis.readGeometry=(e,fresh)=>{"
        "const s=getComputedStyle(e),p=getComputedStyle(e,'::before');"
        "return [[s,'width'],[s,'height'],[s,'padding'],[s,'paddingLeft'],"
        "[s,'paddingRight'],[p,'paddingLeft']].map(([d,k])=>{"
        "if(fresh)document.body.setAttribute('data-n',String(n++));"
        "return d[k]}).join('|')};"
        "globalThis.walked=leaves.map(e=>readGeometry(e,true))})()", mode == 2 ? 4 : 72, mode == 2 ? 1 : 0);
    CHECK(build_length > 0 && (size_t) build_length < sizeof(build));
    bool walked = script_runtime_evaluate_diagnostic(runtime, build,
        "<geometry-records-walk>", &result);
    if (!walked) printf("geometry records walk: %s\n", result.error);
    CHECK(walked);
    /* The reference pass really walked. */
    size_t hits_before = runtime->bridge.computed_style_cache.geometry_hits;
    CHECK(hits_before == 0);
    bool same = script_runtime_evaluate_diagnostic(runtime,
        "(()=>{const bad=[];for(let pass=0;pass<3;pass++)"
        "leaves.forEach((e,i)=>{const got=readGeometry(e);"
        "if(got!==walked[i]&&bad.length<4)bad.push(i+':'+got+' vs '+walked[i])});"
        "if(walked[1].split('|')[3]==='0px')bad.push('no percentage padding');"
        "pocSummary=bad.length?bad.join(' ; '):'SAME'})()",
        "<geometry-records-read>", &result);
    if (!same || strcmp(result.summary, "SAME") != 0)
        printf("geometry records mode %d: %s %s\n", mode, result.summary,
               result.error);
    CHECK(same && strcmp(result.summary, "SAME") == 0);
    size_t geometry_hits =
        runtime->bridge.computed_style_cache.geometry_hits - hits_before;
    bool off = runtime->bridge.computed_style_cache.geometry_off;
    printf("geometry records mode %d: hits=%zu off=%d\n", mode,
           geometry_hits, off ? 1 : 0);
    if (mode == 0) CHECK(geometry_hits >= 3u * 72u && !off);
    if (mode == 1) CHECK(geometry_hits == 0 && !off);
    if (mode == 2) CHECK(geometry_hits == 0 && off);
    browser_engine_destroy(engine);
    return 0;
}

/* The ring and the memo record which retained styles depend on container
   geometry: OWN where the element's own cascade consulted a container
   query or unit, CHAIN there and below it. A style revalidated against an
   unchanged parent key takes its CHAIN bit from the current parent. */
int test_computed_style_consulted_bits(void)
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
        "@container (min-width:100px){.q{border-top-color:rgb(1, 2, 3)}}"
        "</style><div id=box><div id=x class=q><span id=y>y</span></div>"
        "</div><div id=z>z</div>";
    CHECK(engine != NULL && browser_engine_commit_html(engine,
        "https://container-bits.test/", page, sizeof(page) - 1u, true));
    NavigationSession *nav = browser_engine_navigation(engine);
    DomBridge *bridge = &nav->page.runtime->bridge;
    lxb_dom_node_t *root = lxb_dom_interface_node(nav->page.document.html);
    lxb_dom_node_t *box = test_reader_find_id(root, "box"),
                   *x = test_reader_find_id(root, "x"),
                   *y = test_reader_find_id(root, "y"),
                   *z = test_reader_find_id(root, "z");
    CHECK(box != NULL && x != NULL && y != NULL && z != NULL);
    ScriptResult result = {0};
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "globalThis.read=(id,p)=>getComputedStyle(document.getElementById(id))[p];"
        "if(read('y','color')!=='rgb(0, 0, 0)')throw Error('y');",
        "<consulted-bits-read>", &result) && result.success);
    const int own = COMPUTED_STYLE_CONSULTED_OWN,
              chain = COMPUTED_STYLE_CONSULTED_CHAIN;
    CHECK(js_rt_bridge_computed_style_consulted(bridge, box, false) == 0);
    CHECK(js_rt_bridge_computed_style_consulted(bridge, x, false)
          == (own | chain));
    CHECK(js_rt_bridge_computed_style_consulted(bridge, y, false) == chain);
    CHECK(js_rt_bridge_computed_style_consulted(bridge, y, true) == 1);
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "if(read('z','color')!=='rgb(0, 0, 0)')throw Error('z');",
        "<consulted-bits-free>", &result) && result.success);
    CHECK(js_rt_bridge_computed_style_consulted(bridge, z, false) == 0);
    CHECK(js_rt_bridge_computed_style_consulted(bridge, z, true) == 0);
    /* x stops matching the container rule (the opacity read lays the page
       out and goes through the ring): x no longer consults, and y, valid
       or resolved again under it, no longer depends on the container. */
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "document.getElementById('x').className='';"
        "if(read('y','opacity')!=='1')throw Error('y again');",
        "<consulted-bits-revalidate>", &result) && result.success);
    CHECK(js_rt_bridge_computed_style_consulted(bridge, x, false) == 0);
    CHECK(js_rt_bridge_computed_style_consulted(bridge, y, false) == 0);
    CHECK(js_rt_bridge_computed_style_consulted(bridge, y, true) == 0);
    /* x matches again; then a child inserted into x drops x's own entry
       alone (its :empty), so y is kept by its parent key, not resolved:
       its CHAIN bit is recomputed from x's as it is revalidated. */
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "document.getElementById('x').className='q';"
        "if(read('y','opacity')!=='1')throw Error('y class');",
        "<consulted-bits-class>", &result) && result.success);
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "document.getElementById('x').appendChild("
        "document.createElement('i'));",
        "<consulted-bits-insert>", &result) && result.success);
    size_t misses = bridge->computed_style_cache.misses;
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "if(read('y','opacity')!=='1')throw Error('y revalidated');",
        "<consulted-bits-revalidated>", &result) && result.success);
    int revalidated = js_rt_bridge_computed_style_consulted(bridge, y, false);
    if (revalidated != chain)
        fprintf(stderr, "consulted bits: revalidated y %d, misses %zu\n",
                revalidated, bridge->computed_style_cache.misses - misses);
    CHECK(js_rt_bridge_computed_style_consulted(bridge, x, false)
          == (own | chain));
    CHECK(revalidated == chain);
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

int test_computed_style_geometry_records(void)
{
    CHECK(computed_style_geometry_records_case(0) == 0);
    CHECK(computed_style_geometry_records_case(1) == 0);
    CHECK(computed_style_geometry_records_case(2) == 0);
    return 0;
}

/* The two images of one row, requested together, share one flow even when
   decoding the second takes several owner pumps after the first is in, as
   on the PSP: pumps spent decoding do not count toward the wait for the
   second. A second response still on the network after the first is in
   holds the first for at most a few pumps. `collect_delay` withholds each
   finished decode for that many pumps (host fault). Counts publications. */
static bool image_command_bound(const NavigationSession *nav,
                                const lxb_dom_node_t *node)
{
    const LayoutDocument *layout = &nav->page.layout;
    for (size_t i = 0; i < layout->count; i++)
        if (layout->commands[i].type == DRAW_IMAGE
            && layout->commands[i].image != NULL
            && layout->commands[i].image->node == node) return true;
    return false;
}

static int deferred_image_pair_case(const char *url, unsigned collect_delay,
                                    size_t *publications, uint64_t *frame,
                                    unsigned *pumps_to_first)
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
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL);
    bool replaying = fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/tests/fixtures/http-interactive-image-pair",
        error, sizeof(error));
    if (!replaying) fprintf(stderr, "image pair replay: %s\n", error);
    CHECK(replaying);
    CHECK(browser_engine_load_url(engine, url, true));
    NavigationSession *nav = browser_engine_navigation(engine);
    CHECK(nav->page.loaded && nav->page.image_continuation_pending
        && nav->page.deferred_image_count == 2u);
    lxb_dom_node_t *root = lxb_dom_interface_node(nav->page.document.html);
    lxb_dom_node_t *left = test_reader_find_id(root, "left");
    CHECK(left != NULL);
    tilefinch_test_faults()->image_decode_collect_delay = collect_delay;
    tilefinch_test_faults()->image_decode_collect_delayed = 0;
    /* Every publication, a flow or a fixed-image paint, counts once. */
    size_t before = nav->incremental_relayouts;
    *pumps_to_first = 0;
    for (unsigned pump = 0; nav->page.image_continuation_pending && pump < 1024; pump++) {
        bool changed = false;
        (void) browser_engine_run_deferred_image_work(engine, &changed);
        if (*pumps_to_first == 0 && image_command_bound(nav, left))
            *pumps_to_first = pump + 1u;
    }
    unsigned delayed = tilefinch_test_faults()->image_decode_collect_delayed;
    tilefinch_test_faults()->image_decode_collect_delay = 0;
    *publications = nav->incremental_relayouts - before;
    CHECK(!nav->page.image_continuation_pending
        && nav->performance.background_image_failures == 0
        && nav->page.images.stats.failed == 0
        && nav->performance.background_images_loaded == 2u);
    /* Both went through the resumable raster decode the fault slows. */
    CHECK(collect_delay == 0 || delayed >= 2u * collect_delay);
    CHECK(browser_engine_render_frame(engine, NULL));
    size_t count = 0;
    const uint16_t *pixels = browser_engine_framebuffer(engine, &count);
    CHECK(pixels != NULL && count != 0);
    *frame = frame_checksum(pixels, count);
    fetch_trace_end();
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

/* steam (Portal 2 capsule and masthead logo) and weather.gov (agency
   banners): an image with no declared size has no layout box until its
   pixels arrive. The post-commit queue ranked such images after every
   sized image below the screen, so a page's on-screen masthead loaded
   last. They are placed by their alt text, or by their nearest boxed
   ancestor, and load first; they still stay off the commit path. */
int test_deferred_unsized_visible_images_load_first(void)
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
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL && fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/tests/fixtures/http-interactive-image-unsized",
        error, sizeof(error)));
    CHECK(browser_engine_load_url(engine, "https://interactive-images.test/page", true));
    NavigationSession *nav = browser_engine_navigation(engine);
    lxb_dom_node_t *root = lxb_dom_interface_node(nav->page.document.html);
    lxb_dom_node_t *logo = test_reader_find_id(root, "logo");
    lxb_dom_node_t *icon = test_reader_find_id(root, "icon");
    lxb_dom_node_t *far = test_reader_find_id(root, "far");
    lxb_dom_node_t *further = test_reader_find_id(root, "further");
    CHECK(logo != NULL && icon != NULL && far != NULL && further != NULL);
    /* The queue still keeps every <img> off the commit path. */
    CHECK(nav->page.loaded && nav->page.runtime != NULL
        && nav->page.image_continuation_pending
        && nav->page.deferred_image_count == 4u
        && images_find_node(&nav->page.images, logo) == NULL
        && layout_box_for_node(&nav->page.layout, logo) == NULL
        && layout_box_for_node(&nav->page.layout, far) != NULL
        && browser_engine_render_frame(engine, NULL));
    CHECK(navigation_run_deferred_image_work(nav));
    CHECK(nav->page.deferred_image_targets != NULL
        && nav->page.deferred_image_targets[0].node == logo
        && nav->page.deferred_image_targets[1].node == icon
        && nav->page.deferred_image_batch_count == 2u);
    bool far_before_logo = false;
    for (unsigned pump = 0; nav->page.image_continuation_pending && pump < 512; pump++) {
        bool changed = false;
        (void) browser_engine_run_deferred_image_work(engine, &changed);
        CHECK(nav->page.loaded && browser_engine_last_error(engine)[0] == '\0');
        if (!image_resource_available(images_find_node(&nav->page.images, logo))
            && image_resource_available(images_find_node(&nav->page.images, far)))
            far_before_logo = true;
    }
    CHECK(!far_before_logo && !nav->page.image_continuation_pending
        && image_resource_available(images_find_node(&nav->page.images, logo))
        && image_resource_available(images_find_node(&nav->page.images, icon))
        && image_resource_available(images_find_node(&nav->page.images, far))
        && browser_engine_render_frame(engine, NULL));
    fetch_trace_end();
    CHECK(browser_engine_shutdown(engine));
    BrowserEngineMetrics metrics = {0};
    CHECK(browser_engine_metrics(engine, &metrics)
        && metrics.budget_current == 0 && metrics.budget_active_allocations == 0);
    browser_engine_destroy(engine);
    return 0;
}

int test_deferred_image_pair_shares_one_flow(void)
{
    static const char page[] = "https://image-pair.test/page";
    size_t relayouts = 0, slow_relayouts = 0; /* publications */
    uint64_t frame = 0, slow_frame = 0;
    unsigned first = 0, slow_first = 0;
    CHECK(deferred_image_pair_case(page, 0, &relayouts, &frame, &first) == 0);
    CHECK(deferred_image_pair_case(page, 6, &slow_relayouts, &slow_frame,
                                   &slow_first) == 0);
    fprintf(stderr, "image pair: relayouts=%zu/%zu first-at=%u/%u\n",
            relayouts, slow_relayouts, first, slow_first);
    CHECK(relayouts == 1u && slow_relayouts == 1u && frame == slow_frame);
    /* A second response that is still on the network does not hold the
       first image back: it appears within a few pumps of its decode, and
       the second gets a flow of its own. */
    size_t network_relayouts = 0;
    uint64_t network_frame = 0;
    unsigned network_first = 0;
    CHECK(deferred_image_pair_case("https://image-pair.test/slow-page", 0,
        &network_relayouts, &network_frame, &network_first) == 0);
    fprintf(stderr, "image pair slow network: relayouts=%zu first-at=%u\n",
            network_relayouts, network_first);
    CHECK(network_relayouts == 2u && network_first <= first + 4u
        && network_frame == frame);
    return 0;
}

/* Internet Archive search on the PSP: a deferred thumbnail's JPEG decode
   spans several owner pumps, and the page's next script cycle can change
   what an image shows inside that window. The relayout's image load then
   meets a decoder it did not start, and refusing it cost a full relayout
   with a whole image-table rebuild (about 8 s each on the device), seen as
   `full:image-scan-failed`. The relayout gives the deferred batch up
   instead and stays incremental; the batch is loaded again afterwards. */
int test_relayout_image_load_while_deferred_decode_held(void)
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
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    /* Keyed, as the device journeys replay: a given-up batch fetches its
       thumbnails again. */
    CHECK(engine != NULL && fetch_trace_replay_begin_response_keyed(
        TILEFINCH_TEST_SOURCE_DIR "/tests/fixtures/http-interactive-image-pair",
        error, sizeof(error)));
    CHECK(browser_engine_load_url(engine, "https://image-pair.test/page", true));
    NavigationSession *nav = browser_engine_navigation(engine);
    CHECK(nav->page.loaded && nav->page.runtime != NULL
        && nav->page.deferred_image_count == 2u);
    lxb_dom_node_t *root = lxb_dom_interface_node(nav->page.document.html);
    lxb_dom_node_t *left = test_reader_find_id(root, "left");
    lxb_dom_node_t *right = test_reader_find_id(root, "right");
    CHECK(left != NULL && right != NULL);
    /* Hold each finished decode, as the PSP worker still decoding would. */
    tilefinch_test_faults()->image_decode_collect_delay = 1000;
    tilefinch_test_faults()->image_decode_collect_delayed = 0;
    for (unsigned pump = 0; pump < 512
         && !images_priority_load_holds_decoder(nav->page.deferred_image_job);
         pump++) {
        bool changed = false;
        (void) browser_engine_run_deferred_image_work(engine, &changed);
    }
    CHECK(images_priority_load_holds_decoder(nav->page.deferred_image_job));
    /* The page restyles the paragraph around an icon: the relayout refreshes
       the icon's image synchronously. */
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "document.querySelector('p').insertAdjacentHTML('beforeend',"
        "'<svg id=icon width=12 height=12><rect width=12 height=12 "
        "fill=red /></svg>')",
        "<decode-held-relayout>", &nav->page.script_result));
    size_t full_before = nav->performance.full_relayouts;
    CHECK(navigation_relayout(nav));
    lxb_dom_node_t *icon = test_reader_find_id(root, "icon");
    CHECK(nav->performance.full_relayouts == full_before);
    CHECK(icon != NULL && image_resource_available(
        images_find_node(&nav->page.images, icon)));
    CHECK(!images_priority_load_holds_decoder(nav->page.deferred_image_job));
    /* The given-up batch loads again once the decoder is free. */
    tilefinch_test_faults()->image_decode_collect_delay = 0;
    for (unsigned pump = 0; nav->page.image_continuation_pending && pump < 1024;
         pump++) {
        bool changed = false;
        (void) browser_engine_run_deferred_image_work(engine, &changed);
    }
    CHECK(!nav->page.image_continuation_pending
        && image_resource_available(images_find_node(&nav->page.images, left))
        && image_resource_available(images_find_node(&nav->page.images, right))
        && browser_engine_render_frame(engine, NULL));
    fetch_trace_end();
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

/* A deferred batch waits on the network while the page's scripts add images
   and a relayout's scan puts them in the same table. Giving that batch up
   later (here: its decode holds the decoder when the next relayout comes)
   rolled the table back to the batch's start, freeing the script's image and
   restoring older counters, and a journal-scoped scan never came back to it. */
int test_given_up_deferred_batch_keeps_script_images(void)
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
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL && fetch_trace_replay_begin_response_keyed(
        TILEFINCH_TEST_SOURCE_DIR "/tests/fixtures/http-interactive-image-pair",
        error, sizeof(error)));
    CHECK(browser_engine_load_url(engine, "https://image-pair.test/page", true));
    NavigationSession *nav = browser_engine_navigation(engine);
    CHECK(nav->page.loaded && nav->page.runtime != NULL
        && nav->page.deferred_image_count == 2u);
    lxb_dom_node_t *root = lxb_dom_interface_node(nav->page.document.html);
    tilefinch_test_faults()->image_decode_collect_delay = 1000;
    tilefinch_test_faults()->image_decode_collect_delayed = 0;
    /* The batch is out on the network (its responses take 20 pumps). */
    for (unsigned pump = 0; pump < 8 && nav->page.deferred_image_job == NULL;
         pump++) {
        bool changed = false;
        (void) browser_engine_run_deferred_image_work(engine, &changed);
    }
    CHECK(nav->page.deferred_image_job != NULL
        && !images_priority_load_holds_decoder(nav->page.deferred_image_job));
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "document.querySelector('p').insertAdjacentHTML('beforeend',"
        "'<svg id=early width=12 height=12><rect width=12 height=12 "
        "fill=red /></svg>')",
        "<waiting-batch-scan>", &nav->page.script_result));
    CHECK(navigation_relayout(nav));
    lxb_dom_node_t *early = test_reader_find_id(root, "early");
    CHECK(early != NULL && image_resource_available(
        images_find_node(&nav->page.images, early)));
    CHECK(nav->page.deferred_image_job != NULL);
    ExternalImageStats with_early = nav->page.images.stats;
    for (unsigned pump = 0; pump < 512
         && !images_priority_load_holds_decoder(nav->page.deferred_image_job);
         pump++) {
        bool changed = false;
        (void) browser_engine_run_deferred_image_work(engine, &changed);
    }
    CHECK(images_priority_load_holds_decoder(nav->page.deferred_image_job));
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "document.querySelector('p').insertAdjacentHTML('beforeend',"
        "'<svg id=late width=12 height=12><rect width=12 height=12 "
        "fill=blue /></svg>')",
        "<given-up-batch-scan>", &nav->page.script_result));
    size_t full_before = nav->performance.full_relayouts;
    CHECK(navigation_relayout(nav));
    CHECK(nav->performance.full_relayouts == full_before
        && !images_priority_load_holds_decoder(nav->page.deferred_image_job));
    lxb_dom_node_t *late = test_reader_find_id(root, "late");
    CHECK(late != NULL && image_resource_available(
        images_find_node(&nav->page.images, late)));
    /* The earlier script image and its accounting survive the give-up. The
       given-up batch returns the attempts of its unpublished requests (its
       targets are charged again when they are admitted again), so the late
       image's attempt can stand in for one of them; the late icon is an
       exempt attempt, which the batch's photographs are not, so the exempt
       count shows it was charged. */
    CHECK(image_resource_available(images_find_node(&nav->page.images, early)));
    CHECK(nav->page.images.stats.count_exempt > with_early.count_exempt);
    CHECK(nav->page.images.stats.attempted >= with_early.attempted
        && nav->page.images.stats.loaded > with_early.loaded
        && nav->page.images.stats.decoded_bytes > with_early.decoded_bytes);
    /* And the batch still loads afterwards. */
    tilefinch_test_faults()->image_decode_collect_delay = 0;
    for (unsigned pump = 0; nav->page.image_continuation_pending && pump < 1024;
         pump++) {
        bool changed = false;
        (void) browser_engine_run_deferred_image_work(engine, &changed);
    }
    CHECK(!nav->page.image_continuation_pending
        && image_resource_available(images_find_node(&nav->page.images, early))
        && image_resource_available(images_find_node(&nav->page.images, late))
        && browser_engine_render_frame(engine, NULL));
    fetch_trace_end();
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

/* Internet Archive search filters some of its elements (a colour filter such
   as grayscale). Such a filter changes each command's own pixels and none
   around it, so an arriving fixed-size thumbnail still publishes by paint
   alone. Refusing that made every thumbnail and icon reached while
   scrolling cost a relayout of the whole page (about 2.4 s each on the
   device). The thumbnail here is filtered itself, and the painted frame must
   equal a full flow's. */
int test_filtered_page_fixed_images_publish_by_paint(void)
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
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL && fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/tests/fixtures/http-interactive-image-pair",
        error, sizeof(error)));
    CHECK(browser_engine_load_url(engine, "https://image-pair.test/page", true));
    static const char css[] = "#left{filter:invert(1)}";
    CHECK(browser_engine_apply_user_css(engine, css, sizeof(css) - 1u));
    NavigationSession *nav = browser_engine_navigation(engine);
    CHECK(nav->page.loaded && nav->page.image_continuation_pending
        && nav->page.deferred_image_count == 2u);
    bool filtered = false;
    for (size_t i = 0; i < nav->page.layout.count; i++)
        filtered = filtered
            || draw_command_filter_code(&nav->page.layout.commands[i]) != 0;
    CHECK(filtered && browser_engine_render_frame(engine, NULL));
    size_t flows = nav->performance.background_image_relayouts;
    size_t publications = nav->incremental_relayouts;
    for (unsigned pump = 0; nav->page.image_continuation_pending && pump < 1024;
         pump++) {
        bool changed = false;
        (void) browser_engine_run_deferred_image_work(engine, &changed);
    }
    CHECK(!nav->page.image_continuation_pending
        && nav->performance.background_images_loaded == 2u
        && nav->performance.background_image_failures == 0);
    CHECK(nav->performance.background_image_relayouts == flows
        && nav->incremental_relayouts > publications);
    CHECK(browser_engine_render_frame(engine, NULL));
    size_t count = 0;
    const uint16_t *pixels = browser_engine_framebuffer(engine, &count);
    CHECK(pixels != NULL && count != 0);
    uint64_t painted = frame_checksum(pixels, count);
    CHECK(navigation_relayout(nav) && browser_engine_render_frame(engine, NULL));
    size_t reference_count = 0;
    const uint16_t *reference = browser_engine_framebuffer(engine, &reference_count);
    CHECK(reference_count == count
        && frame_checksum(reference, reference_count) == painted);
    fetch_trace_end();
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

/* A card photo positioned to fill a placeholder its container sizes (width
   and height 100% of its containing block) has a box that does not depend
   on the photo. It is painted into that box when it arrives, without a flow,
   and the frame matches what a full relayout draws. */
int test_positioned_card_images_publish_by_paint(void)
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
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL && fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/tests/fixtures/http-positioned-image-slots",
        error, sizeof(error)));
    CHECK(browser_engine_load_url(engine, "https://positioned-images.test/page", true));
    NavigationSession *nav = browser_engine_navigation(engine);
    lxb_dom_node_t *root = lxb_dom_interface_node(nav->page.document.html);
    lxb_dom_node_t *first = test_reader_find_id(root, "first");
    lxb_dom_node_t *second = test_reader_find_id(root, "second");
    CHECK(first != NULL && second != NULL && nav->page.loaded
        && nav->page.image_continuation_pending
        && nav->page.deferred_image_count == 2u
        && browser_engine_render_frame(engine, NULL));
    size_t flows = nav->performance.background_image_relayouts;
    size_t publications = nav->incremental_relayouts;
    for (unsigned pump = 0; nav->page.image_continuation_pending && pump < 1024;
         pump++) {
        bool changed = false;
        (void) browser_engine_run_deferred_image_work(engine, &changed);
    }
    CHECK(!nav->page.image_continuation_pending
        && nav->performance.background_images_loaded == 2u
        && nav->performance.background_image_failures == 0
        && image_resource_available(images_find_node(&nav->page.images, first))
        && image_resource_available(images_find_node(&nav->page.images, second)));
    CHECK(nav->performance.background_image_relayouts == flows
        && nav->incremental_relayouts > publications);
    CHECK(browser_engine_render_frame(engine, NULL));
    size_t count = 0;
    const uint16_t *pixels = browser_engine_framebuffer(engine, &count);
    CHECK(pixels != NULL && count != 0);
    uint64_t painted = frame_checksum(pixels, count);
    CHECK(navigation_relayout(nav) && browser_engine_render_frame(engine, NULL));
    size_t reference_count = 0;
    const uint16_t *reference = browser_engine_framebuffer(engine, &reference_count);
    CHECK(reference_count == count
        && frame_checksum(reference, reference_count) == painted);
    fetch_trace_end();
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

/* Internet Archive search repeats the same inline-SVG icons in every tile of
   a long list. Built up by the page's scripts, the list fills the image table
   with aliases of icons far below the reader, and a full table refused the
   images the page added next (the thumbnails near the top among them): only
   viewport looks found those again, each costing the reader a flow. A scan
   now makes the room it needs from laid-out entries far from the reader. */
int test_full_image_table_gives_far_aliases_up_to_a_scan(void)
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
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL);
    static char html[32768];
    size_t used = (size_t) snprintf(html, sizeof(html),
        "<!doctype html><style>div.t{height:40px}</style><body>"
        "<div id=top>Results</div>");
    for (unsigned i = 0; i < IMAGE_TRACKED_NODE_LIMIT + 8u; i++) {
        int n = snprintf(html + used, sizeof(html) - used,
            "<div class=t id=t%u><svg width=12 height=12><rect width=12 "
            "height=12 fill=green /></svg></div>", i);
        CHECK(n > 0 && (size_t) n < sizeof(html) - used);
        used += (size_t) n;
    }
    int n = snprintf(html + used, sizeof(html) - used,
                     "<script>setInterval(function(){},1000)</script>");
    CHECK(n > 0 && (size_t) n < sizeof(html) - used);
    used += (size_t) n;
    CHECK(browser_engine_commit_html(engine, "https://icons.test/", html,
                                     used, true));
    NavigationSession *nav = browser_engine_navigation(engine);
    CHECK(nav->page.loaded && nav->page.runtime != NULL
        && browser_engine_render_frame(engine, NULL));
    CHECK(nav->page.images.count == IMAGE_TRACKED_NODE_LIMIT);
    lxb_dom_node_t *root = lxb_dom_interface_node(nav->page.document.html);
    char far_id[16];
    snprintf(far_id, sizeof(far_id), "t%u", IMAGE_TRACKED_NODE_LIMIT - 1u);
    lxb_dom_node_t *far_tile = test_reader_find_id(root, far_id);
    CHECK(far_tile != NULL && far_tile->first_child != NULL
        && images_find_node(&nav->page.images, far_tile->first_child) != NULL);
    /* The page adds an icon of its own beside the reader. */
    CHECK(script_runtime_evaluate_diagnostic(nav->page.runtime,
        "document.getElementById('top').insertAdjacentHTML('beforeend',"
        "'<svg id=fresh width=20 height=20><circle cx=10 cy=10 r=9 "
        "fill=blue /></svg>')",
        "<full-table-scan>", &nav->page.script_result));
    size_t full_before = nav->performance.full_relayouts;
    CHECK(navigation_relayout(nav));
    lxb_dom_node_t *fresh = test_reader_find_id(root, "fresh");
    CHECK(nav->performance.full_relayouts == full_before);
    CHECK(fresh != NULL && image_resource_available(
        images_find_node(&nav->page.images, fresh)));
    /* The room came from the far end of the list. */
    CHECK(images_find_node(&nav->page.images, far_tile->first_child) == NULL
        && nav->performance.viewport_image_evictions != 0);
    CHECK(browser_engine_render_frame(engine, NULL));
    CHECK(browser_engine_shutdown(engine));
    browser_engine_destroy(engine);
    return 0;
}

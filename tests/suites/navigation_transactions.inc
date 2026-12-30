static bool replacement_prepare(void *opaque,
                                NavigationSession *candidate)
{
    (void) opaque;
    (void) candidate;
    return true;
}

static void replacement_abort(void *opaque)
{
    CandidateHookProbe *probe = opaque;
    probe->replacement_abort_calls++;
}

static void replacement_commit(void *opaque)
{
    CandidateHookProbe *probe = opaque;
    probe->replacement_commit_calls++;
}

static bool replacing_prepare(void *opaque,
                              NavigationSession *candidate)
{
    /* A staged presentation can publish damage before shell admission fails. */
    candidate->relayout_damage_valid = true;
    candidate->relayout_damage_left = 0;
    candidate->relayout_damage_top = 0;
    candidate->relayout_damage_right = 480;
    candidate->relayout_damage_bottom = 272;
    navigation_publish_layout(candidate);
    CandidateHookProbe *probe = opaque;
    return navigation_set_candidate_commit_hooks(
               probe->navigation, replacement_prepare,
               replacement_abort, replacement_commit, probe)
        && false;
}

static void original_abort(void *opaque)
{
    CandidateHookProbe *probe = opaque;
    probe->original_abort_calls++;
}

static void original_commit(void *opaque)
{
    CandidateHookProbe *probe = opaque;
    probe->original_commit_calls++;
}

/* navigation_commit_document runs in phases separated by named
   checkpoints. A refusal at the end of each phase (a supervisor cancel at
   the checkpoint, or a cancelled layout build in the final phase) must
   leave the incumbent page, its realm and display list, its history entry
   and the session state the commit replaced exactly as they were. */
typedef struct {
    const char *phase;
    bool prefix;
    bool refused;
} CommitPhaseRefusal;

static bool refuse_commit_phase(void *opaque, const char *phase, size_t work)
{
    (void) work;
    CommitPhaseRefusal *refusal = opaque;
    if (refusal->refused || phase == NULL) return true;
    bool match = refusal->prefix
        ? strncmp(phase, refusal->phase, strlen(refusal->phase)) == 0
        : strcmp(phase, refusal->phase) == 0;
    if (!match) return true;
    refusal->refused = true;
    return false;
}

static bool commit_phase_refusal_keeps_incumbent(const char *phase,
                                                 bool prefix)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    if (!budget_install_lexbor(&budget)) return false;
    NavigationSession navigation;
    static const char incumbent_html[] =
        "<!doctype html><title>Prior</title>"
        "<style>p{color:#123456}</style>"
        "<script>window.kept = 1;</script><body><p>retained</p>";
    uint64_t generation = 0;
    bool ok = navigation_init(&navigation, &budget, 4);
    if (ok) {
        navigation_enable_scripts(&navigation, 3 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 64 * 1024, 32 * 1024, 1000);
        generation = navigation_begin(&navigation);
        ok = navigation_commit_html(
            &navigation, generation, "https://prior.test/#old",
            incumbent_html, sizeof(incumbent_html) - 1, 480, NULL, NULL,
            true);
    }
    lxb_html_document_t *document = navigation.page.document.html;
    ScriptRuntime *runtime = navigation.page.runtime;
    DrawCommand *commands = navigation.page.layout.commands;
    size_t command_count = navigation.page.layout.count;
    size_t history_count = navigation.history_count;
    size_t history_index = navigation.history_index;
    ViewportContext viewport = navigation.viewport;
    const FontSet *fonts = navigation.fonts;
    const ImageResources *images = navigation.images;
    uint64_t fingerprint = navigation.resource_fingerprint;
    bool style_rebuild_required = navigation.style_rebuild_required;
    size_t committed = navigation.loads_committed;
    ok = ok && runtime != NULL && commands != NULL;

    static const char candidate[] =
        "<!doctype html><title>Refused candidate</title>"
        "<meta name=viewport content='width=device-width'>"
        "<style>p{color:red;margin:3em}</style>"
        "<script>document.title = 'Refused script';</script>"
        "<body><p>replacement</p><p>second</p>";
    CommitPhaseRefusal refusal = {.phase = phase, .prefix = prefix};
    TilefinchPlatformServices services = {
        .context = &refusal, .cooperate = refuse_commit_phase
    };
    if (ok) {
        generation = navigation_begin(&navigation);
        tilefinch_platform_set_services(&services);
        ok = !navigation_commit_html(
            &navigation, generation, "https://candidate.test/", candidate,
            sizeof(candidate) - 1, 480, NULL, NULL, true);
        tilefinch_platform_set_services(NULL);
    }
    ok = ok && refusal.refused
        && navigation.page.loaded
        && navigation.page.document.html == document
        && navigation.page.runtime == runtime
        && navigation.page.layout.commands == commands
        && navigation.page.layout.count == command_count
        && strcmp(navigation.page.document.title, "Prior") == 0
        && strcmp(navigation.page.document_url, "https://prior.test/#old") == 0
        && navigation.history_count == history_count
        && navigation.history_index == history_index
        && memcmp(&navigation.viewport, &viewport, sizeof(viewport)) == 0
        && navigation.fonts == fonts && navigation.images == images
        && navigation.resource_fingerprint == fingerprint
        && navigation.style_rebuild_required == style_rebuild_required
        && navigation.loads_committed == committed
        && incumbent_is_renderable(&navigation);
    if (!ok) fprintf(stderr, "commit refusal at %s%s left the incumbent "
                     "changed (refused=%d)\n", phase, prefix ? "*" : "",
                     (int) refusal.refused);
    navigation_destroy(&navigation);
    ok = ok && budget.current == 0 && budget_categories_reconcile(&budget);
    return budget_uninstall_lexbor(&budget) && ok;
}

static bool test_commit_phase_refusals_keep_incumbent(void)
{
    static const struct {
        const char *phase;
        bool prefix;
    } phases[] = {
        { "navigation-setup", false },
        { "navigation-style", false },
        { "navigation-stylesheets", false },
        { "navigation-scripts", false },
        { "navigation-post-script-style", false },
        { "navigation-final-style", false },
        { "navigation-fonts", false },
        { "navigation-images", false },
        /* The layout-and-publish phase: its authoritative build, then the
           finalize checkpoint that follows it. */
        { "layout", true },
        { "navigation-finalize", false }
    };
    bool ok = true;
    for (size_t i = 0; i < sizeof(phases) / sizeof(phases[0]); i++) {
        ok = commit_phase_refusal_keeps_incumbent(
                 phases[i].phase, phases[i].prefix) && ok;
    }
    return ok;
}

static bool unload_prepared_page(void *opaque, NavigationSession *candidate)
{
    (void) opaque;
    candidate->page.loaded = false;
    return true;
}

static bool cancel_prepared_page(void *opaque, NavigationSession *candidate)
{
    (void) opaque;
    navigation_cancel(candidate, candidate->generation);
    return true;
}

static bool switch_next_hooks(void *opaque, NavigationSession *candidate)
{
    (void) candidate;
    CandidateHookProbe *probe = opaque;
    return navigation_set_replacement_mode(probe->navigation,
               NAVIGATION_REPLACEMENT_LOW_MEMORY)
        && navigation_set_candidate_commit_hooks(probe->navigation,
               replacement_prepare, replacement_abort, replacement_commit, probe);
}

static bool test_unloaded_candidate_cannot_publish(void)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    if (!budget_install_lexbor(&budget)) return false;
    NavigationSession navigation = {0};
    CandidateHookProbe probe = {.navigation = &navigation};
    bool ok = navigation_init(&navigation, &budget, 4)
        && prior_page(&navigation) && navigation_set_scroll(&navigation, 51)
        && navigation_set_candidate_commit_hooks(&navigation, unload_prepared_page,
               original_abort, original_commit, &probe);
    lxb_html_document_t *original = navigation.page.document.html;
    for (size_t attempt = 0; ok && attempt < 3; attempt++) {
        bool streamed = attempt != 0;
        if (attempt == 2 && !navigation_set_candidate_commit_hooks(&navigation,
                cancel_prepared_page, original_abort, original_commit, &probe)) {
            ok = false;
            break;
        }
        if (streamed && !replay_begin()) { ok = false; break; }
        uint64_t generation = navigation_begin(&navigation);
        static const char html[] = "<title>New</title><p>candidate";
        bool committed = streamed
            ? navigation_load_url(&navigation, generation, "https://stream.test/document",
                                  4096, 1000, 480, NULL, NULL, true)
            : navigation_commit_html(&navigation, generation, "https://candidate.test/",
                                     html, sizeof(html) - 1, 480, NULL, NULL, true);
        if (streamed) fetch_trace_end();
        ok = !committed && probe.original_abort_calls == attempt + 1
            && navigation.page.loaded && navigation.page.document.html == original
            && navigation.history_count == 1 && navigation_current(&navigation)
            && navigation_current(&navigation)->scroll_y == 51
            && incumbent_is_renderable(&navigation);
    }
    /* Retry on the surviving page. Installing new hooks during preparation
       must not switch the current commit, or be lost on promotion. */
    bool replay = ok && replay_begin();
    ok = replay && navigation_set_candidate_commit_hooks(&navigation,
        switch_next_hooks, original_abort, original_commit, &probe)
        && navigation_load_url(&navigation, navigation_begin(&navigation),
               "https://stream.test/document", 4096, 1000, 480, NULL, NULL, true)
        && navigation.page.loaded && navigation.history_count == 2
        && navigation.replacement_mode == NAVIGATION_REPLACEMENT_LOW_MEMORY
        && navigation.candidate_hooks.prepare == replacement_prepare
        && probe.original_commit_calls == 1 && probe.replacement_commit_calls == 0;
    if (replay) fetch_trace_end();
    navigation_destroy(&navigation);
    return budget_uninstall_lexbor(&budget) && budget.current == 0 && ok;
}

static bool test_candidate_hook_set_is_transactional(void)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    if (!budget_install_lexbor(&budget)) return false;
    NavigationSession navigation;
    CandidateHookProbe probe = {.navigation = &navigation};
    bool ok = navigation_init(&navigation, &budget, 4)
        && prior_page(&navigation)
        && navigation_set_candidate_commit_hooks(
               &navigation, replacing_prepare, original_abort,
               original_commit, &probe);
    static const char candidate[] =
        "<!doctype html><title>Rejected hook candidate</title><p>new";
    const size_t published = navigation.incremental_relayouts;
    navigation.owed_damage[2] = 7;
    navigation.owed_damage[3] = 12;
    navigation.owed_layout_damage = false;
    uint64_t generation = ok ? navigation_begin(&navigation) : 0;
    ok = ok && !navigation_commit_html(
        &navigation, generation, "https://candidate.test/", candidate,
        sizeof(candidate) - 1, 480, NULL, NULL, true);
    ok = ok && probe.original_abort_calls == 1
        && navigation.incremental_relayouts == published
        && navigation.owed_damage[2] == 7 && navigation.owed_damage[3] == 12
        && !navigation.owed_layout_damage
        && probe.replacement_abort_calls == 0
        && navigation.page.loaded
        && strcmp(navigation.page.document.title, "Prior") == 0;
    /* Pre-shell graph restoration has the same captured abort ownership;
       swapping live hooks from inside it cannot redirect rollback. */
    ok = ok && navigation_set_candidate_commit_hooks(
        &navigation, replacement_prepare, original_abort, original_commit, &probe);
    navigation.candidate_hooks.restore = replacing_prepare;
    generation = ok ? navigation_begin(&navigation) : 0;
    ok = ok && !navigation_commit_html(&navigation, generation,
        "https://candidate.test/", candidate, sizeof(candidate) - 1,
        480, NULL, NULL, true)
        && probe.original_abort_calls == 2 && probe.replacement_abort_calls == 0
        && navigation.page.loaded && !strcmp(navigation.page.document.title, "Prior");
    navigation_destroy(&navigation);
    ok = ok && budget.current == 0 && budget_uninstall_lexbor(&budget);
    return ok;
}

static bool test_script_oom_retains_usable_target(void)
{
    static const char html[] =
        "<!doctype html><title>OOM survivor</title>"
        "<style>#survivor{display:block;color:#123456}</style>"
        "<body><p id=survivor>Readable target survives.</p>"
        "<script>document.addEventListener('DOMContentLoaded',()=>{"
        "globalThis.retained=new ArrayBuffer(8*1024*1024)})</script>";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = lexbor_installed
        && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_enable_scripts(&navigation, 3 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 64 * 1024, 32 * 1024, 1000);
        /* Exercises exhaustion itself: keep the configured heap fixed. */
        navigation_set_fixed_script_memory_limits(&navigation, true);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool committed = ready && navigation_commit_html(
        &navigation, generation, "https://oom-target.test/", html,
        sizeof(html) - 1, 480, NULL, NULL, true);
    lxb_dom_node_t *survivor = committed
        ? test_find_id(lxb_dom_interface_node(navigation.page.document.html),
                       "survivor") : NULL;
    ComputedStyle style = survivor == NULL ? (ComputedStyle) {0}
        : style_for_node(&navigation.page.stylesheet, survivor, NULL);
    bool ok = committed && navigation.page.loaded && survivor != NULL
        && style.display == DISPLAY_BLOCK && style.color == 0x123456
        && strcmp(navigation.page.document.title, "OOM survivor") == 0
        && strstr(navigation.page.script_result.error,
                  "out of memory") != NULL;
    if (ready) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_late_script_oom_reveals_staged_page_shell(void)
{
    static const char html[] =
        "<!doctype html><title>Late OOM survivor</title>"
        "<style>body.staged{display:none}</style><body>"
        "<main id=survivor><h1>Published server heading</h1><p>"
        "This substantial server-rendered paragraph remains useful when a "
        "late application task exhausts its bounded JavaScript realm after "
        "the bootstrap has temporarily hidden the whole document body."
        "</p></main><script>setTimeout(()=>{"
        "document.body.className='staged';globalThis.pocSummary='staged';"
        "setTimeout(()=>{globalThis.retained=[];for(let i=0;i<64;i++)"
        "retained.push(new ArrayBuffer(128*1024))},1)},1)</script></body>";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = lexbor_installed
        && navigation_init(&navigation, &budget, 4);
    if (ready) {
        /* The test still drives a much larger author allocation through the
           late-OOM path; this reserve only admits bounded bootstrap growth. */
        navigation_enable_scripts(
            &navigation, 2 * MIB + 64 * 1024, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 64 * 1024, 32 * 1024, 1000);
        /* Exercises exhaustion itself: keep the configured heap fixed. */
        navigation_set_fixed_script_memory_limits(&navigation, true);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool committed = ready && navigation_commit_html(
        &navigation, generation, "https://late-oom-target.test/", html,
        sizeof(html) - 1u, 480, NULL, NULL, true);
    size_t initial_commands = committed ? navigation.page.layout.count : 0;
    bool staged = committed
        && navigation_advance_runtime(&navigation, 2, 4)
        && navigation.page.layout.count == 0;
    /* Mark only the live sheet, not the retained source, to distinguish an
       actual resample after realm retirement from relayout of the same CSS. */
    size_t original_rules = navigation.page.stylesheet.count;
    if (staged) {
        const char partial[] = "main{color:blue}";
        staged = stylesheet_add_user_css(&navigation.page.stylesheet,
                                         partial, sizeof(partial) - 1)
            && navigation.page.stylesheet.count > original_rules;
        navigation.page.stylesheet_resources.dropped_large_source_by_ceiling = true;
    }
    bool retired = staged
        && navigation_advance_runtime(&navigation, 2, 4);
    lxb_dom_node_t *survivor = retired ? test_find_id(
        lxb_dom_interface_node(navigation.page.document.html),
        "survivor") : NULL;
    bool ok = committed && initial_commands != 0 && staged && retired
        && navigation.page.runtime == NULL
        && navigation.page.stylesheet.static_custom_element_fallback
        && !navigation.page.stylesheet_resources.dropped_large_source_by_ceiling
        && navigation.page.stylesheet.count == original_rules
        && navigation.page.layout.count != 0 && survivor != NULL
        && strstr(navigation.page.script_result.summary,
                  "JavaScript stopped") != NULL;
    if (!ok) {
        fprintf(stderr,
                "late OOM ready=%d committed=%d initial=%zu staged=%d "
                "retired=%d runtime=%p fallback=%d commands=%zu "
                "summary=\"%s\" error=\"%s\" refusal=\"%s\"\n",
                ready, committed, initial_commands, staged, retired,
                (void *) navigation.page.runtime,
                navigation.page.stylesheet.static_custom_element_fallback,
                navigation.page.layout.count,
                navigation.page.script_result.summary,
                navigation.page.script_result.error, navigation.last_error);
    }
    if (ready) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

/* A task that hides the page's shell and then catches one oversized
   allocation refusal, with the heap otherwise free: the realm is kept (the
   memory rule judges what the realm can obtain, not what the page shows),
   and the refusal it leaves is what the frontend's Basic view offer reads
   (browser_engine_page_memory_recovery_due). */
static bool test_caught_large_allocation_keeps_staged_page_realm(void)
{
    static const char html[] =
        "<!doctype html><title>Caught OOM survivor</title>"
        "<style>body.staged{display:none}</style><body><main><h1>"
        "Published server heading</h1><p>This complete server-rendered "
        "paragraph remains useful after an author task catches one oversized "
        "allocation refusal while nominal heap headroom still remains."
        "</p></main><script>setTimeout(()=>{document.body.className='staged';"
        "try{new ArrayBuffer(16*1024*1024);globalThis.pocSummary='missed'}"
        "catch(error){globalThis.pocSummary='caught'}},1)</script></body>";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = lexbor_installed
        && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_enable_scripts(&navigation, 8 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 64 * 1024, 32 * 1024, 1000);
        /* Exercises exhaustion itself: keep the configured heap fixed. */
        navigation_set_fixed_script_memory_limits(&navigation, true);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool committed = ready && navigation_commit_html(
        &navigation, generation, "https://caught-oom.test/", html,
        sizeof(html) - 1u, 480, NULL, NULL, true);
    bool advanced = committed
        && navigation_advance_runtime(&navigation, 2, 4);
    bool ok = advanced && navigation.page.runtime != NULL
        && !navigation.page.script_memory_limited
        && !navigation.page.stylesheet.static_custom_element_fallback
        && navigation_layout_is_visually_blank(&navigation.page.layout)
        && script_runtime_heap_rejections(navigation.page.runtime) != 0u
        && strcmp(navigation.page.script_result.summary, "caught") == 0;
    if (ready) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_caught_large_allocation_keeps_visible_runtime(void)
{
    static const char html[] =
        "<!doctype html><title>Visible allocation refusal</title><body>"
        "<main><h1>Visible application</h1><p>This complete visible page "
        "continues to paint useful text and must keep its healthy JavaScript "
        "runtime when author code catches one oversized allocation refusal."
        "</p></main><script>setTimeout(()=>{"
        "try{new ArrayBuffer(16*1024*1024)}catch(error){"
        "globalThis.pocSummary='caught-visible'}},1)</script></body>";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = lexbor_installed
        && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_enable_scripts(&navigation, 8 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 64 * 1024, 32 * 1024, 1000);
        /* Exercises exhaustion itself: keep the configured heap fixed. */
        navigation_set_fixed_script_memory_limits(&navigation, true);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool committed = ready && navigation_commit_html(
        &navigation, generation, "https://visible-oom.test/", html,
        sizeof(html) - 1u, 480, NULL, NULL, true);
    size_t commands = committed ? navigation.page.layout.count : 0u;
    bool advanced = committed
        && navigation_advance_runtime(&navigation, 2, 4);
    bool ok = advanced && navigation.page.runtime != NULL
        && navigation.page.layout.count == commands && commands != 0u
        && !navigation.page.stylesheet.static_custom_element_fallback
        && strcmp(navigation.page.script_result.summary,
                  "caught-visible") == 0;
    if (ready) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_caught_allocation_keeps_gradient_presentation(void)
{
    static const char html[] =
        "<!doctype html><title>Gradient allocation refusal</title>"
        "<style>html,body{margin:0;width:100%;height:100%;background:#fff}"
        "body{background-image:linear-gradient(#fff,#ccddee)}"
        "main{display:none}</style><body><main><h1>Retained report</h1>"
        "<p>This hidden semantic report must not replace an already visible "
        "gradient merely because a later optional allocation is refused.</p>"
        "</main><script>setTimeout(()=>{try{new ArrayBuffer(16*1024*1024)}"
        "catch(error){globalThis.pocSummary='caught-gradient'}},1)"
        "</script></body>";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = lexbor_installed
        && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_enable_scripts(&navigation, 8 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 64 * 1024, 32 * 1024, 1000);
        /* Exercises exhaustion itself: keep the configured heap fixed. */
        navigation_set_fixed_script_memory_limits(&navigation, true);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool committed = ready && navigation_commit_html(
        &navigation, generation, "https://gradient-oom.test/", html,
        sizeof(html) - 1u, 480, NULL, NULL, true);
    bool visible_before = committed
        && !navigation_layout_is_visually_blank(&navigation.page.layout);
    bool advanced = committed
        && navigation_advance_runtime(&navigation, 2, 4);
    bool ok = visible_before && advanced && navigation.page.runtime != NULL
        && !navigation_layout_is_visually_blank(&navigation.page.layout)
        && !navigation.page.stylesheet.static_custom_element_fallback
        && strcmp(navigation.page.script_result.summary,
                  "caught-gradient") == 0;
    if (ready) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_caught_allocation_keeps_bounded_reader_runtime(void)
{
    static const char prefix[] =
        "<!doctype html><title>Bounded Reader refusal</title>"
        "<style>body.staged{display:none}</style><body><main>"
        "<h1>Oversized server report</h1>";
    static const char unit[] =
        "<p>Bounded semantic paragraph with useful retained evidence.</p>";
    static const char suffix[] =
        "</main><script>setTimeout(()=>{"
        "document.body.className='staged';"
        "try{new ArrayBuffer(16*1024*1024)}catch(error){"
        "globalThis.pocSummary='caught-bounded'}},1)</script></body>";
    /* More paragraphs than the extraction bound this budget's free room
       allows (one node per KiB above the reserve, Basic view's rule). */
    const size_t paragraph_count = 5000u;
    const size_t html_length = sizeof(prefix) - 1u
        + paragraph_count * (sizeof(unit) - 1u)
        + sizeof(suffix) - 1u;
    char *html = malloc(html_length + 1u);
    if (html == NULL) return false;
    size_t at = 0u;
    memcpy(html + at, prefix, sizeof(prefix) - 1u);
    at += sizeof(prefix) - 1u;
    for (size_t paragraph = 0; paragraph < paragraph_count; paragraph++) {
        memcpy(html + at, unit, sizeof(unit) - 1u);
        at += sizeof(unit) - 1u;
    }
    memcpy(html + at, suffix, sizeof(suffix));
    at += sizeof(suffix) - 1u;

    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = lexbor_installed
        && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_enable_scripts(&navigation, 8 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 64 * 1024, 32 * 1024, 1000);
        /* Exercises exhaustion itself: keep the configured heap fixed. */
        navigation_set_fixed_script_memory_limits(&navigation, true);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool committed = ready && at == html_length
        && navigation_commit_html(
            &navigation, generation, "https://bounded-oom.test/", html,
            html_length, 480, NULL, NULL, true);
    free(html);
    bool analyzed = committed
        && reader_document_prepare_with_stylesheet(
            &navigation.page.document, &navigation.page.stylesheet,
            &navigation.page.reader_analysis)
        && navigation.page.reader_analysis.bounded_out
        && navigation.page.reader_analysis.extraction_truncated;
    bool advanced = committed
        && navigation_advance_runtime(&navigation, 2, 4);
    bool ok = analyzed && advanced && navigation.page.runtime != NULL
        && navigation.page.layout.count == 0u
        && !navigation.page.stylesheet.static_custom_element_fallback
        && navigation.page.reader_analysis.prepared
        && navigation.page.reader_analysis.bounded_out
        && navigation.page.reader_analysis.extraction_truncated
        && strcmp(navigation.page.script_result.summary,
                  "caught-bounded") == 0;
    if (!ok && ready) {
        fprintf(stderr,
                "bounded late OOM committed=%d analyzed=%d advanced=%d runtime=%p "
                "commands=%zu fallback=%d prepared=%d bounded=%d "
                "truncated=%d summary=\"%s\" last-error=\"%s\"\n",
                committed, analyzed, advanced, (void *) navigation.page.runtime,
                navigation.page.layout.count,
                navigation.page.stylesheet.static_custom_element_fallback,
                navigation.page.reader_analysis.prepared,
                navigation.page.reader_analysis.bounded_out,
                navigation.page.reader_analysis.extraction_truncated,
                navigation.page.script_result.summary,
                navigation.last_error);
    }
    if (ready) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_caught_large_allocation_does_not_reveal_raw_app_shell(void)
{
    static const char html[] =
        "<!doctype html><title>Raw application shell</title>"
        "<style>body.staged{display:none}</style><body><div id=app>"
        "<form><label>Account identifier <input name=account></label>"
        "<p>Sign in to continue to the application dashboard and manage "
        "your private account preferences from this interactive form.</p>"
        "<button>Continue</button></form></div><script>setTimeout(()=>{"
        "document.body.className='staged';"
        "try{new ArrayBuffer(16*1024*1024)}catch(error){"
        "globalThis.pocSummary='caught-raw'}},1)</script></body>";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = lexbor_installed
        && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_enable_scripts(&navigation, 8 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 64 * 1024, 32 * 1024, 1000);
        /* Exercises exhaustion itself: keep the configured heap fixed. */
        navigation_set_fixed_script_memory_limits(&navigation, true);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool committed = ready && navigation_commit_html(
        &navigation, generation, "https://raw-oom.test/login", html,
        sizeof(html) - 1u, 480, NULL, NULL, true);
    bool advanced = committed
        && navigation_advance_runtime(&navigation, 2, 4);
    bool ok = advanced && navigation.page.runtime != NULL
        && navigation.page.layout.count == 0u
        && navigation.page.layout.link_count == 0u
        && navigation.page.layout.control_count == 0u
        && !navigation.page.stylesheet.static_custom_element_fallback
        && strcmp(navigation.page.script_result.summary, "caught-raw") == 0;
    if (ready) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

/* A content page whose app runs out of memory and tears the server page
   down in the same task (React unmounts its root on an uncaught render
   error; xe.com's 1 MB app did this once admission let it run). The body
   carries a large data script, as xe.com's does, so only a script-free copy
   fits the snapshot bound. `tear_down` false is the control: the same
   refusal with the page left intact keeps its realm. */
static bool memory_rescue_page_run(bool tear_down, bool hoard,
                                   bool *rescued_out,
                                   bool *runtime_kept_out,
                                   bool *content_out, bool *data_gone_out,
                                   bool *copy_released_out)
{
    static const char prefix[] =
        "<!doctype html><title>Memory rescue</title><body><main id=survivor>"
        "<h1>Server-rendered exchange rates</h1><p>This complete "
        "server-rendered page shows its useful text and links before its "
        "application starts, and must not end blank because the "
        "application ran out of memory while starting.</p>"
        "<a id=survivor-link href='/next'>Next rates</a></main>"
        "<script type=application/json id=page-data>{\"filler\":\"";
    static const char teardown_suffix[] =
        "\"}</script><script>setTimeout(()=>{let keep=[];"
        "try{for(;;)keep.push(new ArrayBuffer(256*1024))}catch(error){}"
        "keep=null;document.body.textContent='';"
        "globalThis.pocSummary='torn-down'},1)</script></body>";
    static const char control_suffix[] =
        "\"}</script><script>setTimeout(()=>{let keep=[];"
        "try{for(;;)keep.push(new ArrayBuffer(256*1024))}catch(error){}"
        "keep=null;globalThis.pocSummary='kept'},1)</script></body>";
    static const char caught_stop_suffix[] =
        "\"}</script><script>setTimeout(()=>{globalThis.kept=[];"
        "try{for(let i=0;i<64;i++)kept.push(new ArrayBuffer(256*1024))}"
        "catch(error){kept.pop();kept.pop();document.body.textContent=''}"
        "globalThis.pocSummary='caught-and-torn-down'},1)</script></body>";
    const char *suffix = hoard ? caught_stop_suffix
        : tear_down ? teardown_suffix : control_suffix;
    size_t suffix_length = strlen(suffix);
    /* Past the 256 KiB body snapshot bound with its scripts. */
    const size_t filler = 300u * 1024u;
    size_t html_length = sizeof(prefix) - 1u + filler + suffix_length;
    char *html = malloc(html_length + 1u);
    if (html == NULL) return false;
    memcpy(html, prefix, sizeof(prefix) - 1u);
    memset(html + sizeof(prefix) - 1u, 'x', filler);
    memcpy(html + sizeof(prefix) - 1u + filler, suffix, suffix_length + 1u);

    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = lexbor_installed
        && navigation_init(&navigation, &budget, 4);
    if (ready) {
        /* Heap growth stays on: the rescue copy is taken as growth is
           refused. */
        navigation_enable_scripts(&navigation, 3 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 64 * 1024, 32 * 1024, 1000);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool committed = ready && navigation_commit_html(
        &navigation, generation, "https://memory-rescue.test/", html,
        html_length, 480, NULL, NULL, true);
    free(html);
    size_t links_before = committed ? navigation.page.layout.link_count : 0;
    size_t rejections_before = committed && navigation.page.runtime != NULL
        ? script_runtime_heap_rejections(navigation.page.runtime) : 0;
    /* Leave ample page Budget for a snapshot but not ample heap for a keep.
       The buffers released in the catch leave room to mutate the body. */
    if (hoard && committed && navigation.page.runtime != NULL)
        script_runtime_enable_heap_growth(navigation.page.runtime, 5 * MIB,
                                           512u * 1024u);
    bool advanced = committed;
    for (int tick = 0; advanced && tick < 3; tick++)
        advanced = navigation_advance_runtime(&navigation, 2, 4);
    bool refused = navigation.page.runtime == NULL
        || script_runtime_heap_rejections(navigation.page.runtime)
               > rejections_before;
    lxb_dom_node_t *root = advanced
        ? lxb_dom_interface_node(navigation.page.document.html) : NULL;
    *rescued_out = advanced && navigation_page_memory_rescued(&navigation);
    *runtime_kept_out = advanced && navigation.page.runtime != NULL;
    *content_out = advanced && links_before != 0u
        && test_find_id(root, "survivor") != NULL
        && test_find_id(root, "survivor-link") != NULL
        && !navigation_layout_is_visually_blank(&navigation.page.layout)
        && navigation.page.layout.link_count == links_before;
    *data_gone_out = advanced && test_find_id(root, "page-data") == NULL;
    DocumentBodySnapshot leftover = {0};
    *copy_released_out = !(navigation.page.runtime != NULL
        && script_runtime_take_memory_rescue(
               navigation.page.runtime, &leftover));
    document_body_snapshot_destroy(&leftover);
    bool ok = committed && advanced && refused;
    if (!ok || (tear_down && !*rescued_out)) {
        fprintf(stderr,
                "memory rescue tear-down=%d hoard=%d committed=%d advanced=%d "
                "refused=%d rescued=%d runtime=%p links=%zu/%zu "
                "commands=%zu summary=\"%s\" error=\"%s\"\n",
                tear_down, hoard, committed, advanced, refused, *rescued_out,
                (void *) navigation.page.runtime, links_before,
                navigation.page.layout.link_count,
                navigation.page.layout.count,
                navigation.page.script_result.summary,
                navigation.page.script_result.error);
    }
    if (ready) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_memory_exhaustion_restores_torn_down_server_page(void)
{
    bool rescued = false, runtime_kept = true, content = false;
    bool data_gone = false, released = false;
    bool ran = memory_rescue_page_run(true, false, &rescued, &runtime_kept,
                                      &content, &data_gone, &released);
    return ran && rescued && !runtime_kept && content && data_gone
        && released;
}

/* The caught refusal completes the callback normally but leaves the realm
   too full to keep. Retirement must publish the already captured body. */
static bool test_caught_memory_stop_restores_torn_down_server_page(void)
{
    bool rescued = false, runtime_kept = true, content = false;
    bool data_gone = false, released = false;
    bool ran = memory_rescue_page_run(true, true, &rescued, &runtime_kept,
                                      &content, &data_gone, &released);
    return ran && rescued && !runtime_kept && content && data_gone
        && released;
}

static bool test_memory_refusal_keeps_intact_page_and_realm(void)
{
    bool rescued = true, runtime_kept = false, content = false;
    bool data_gone = true, released = false;
    bool ran = memory_rescue_page_run(false, false, &rescued, &runtime_kept,
                                      &content, &data_gone, &released);
    return ran && !rescued && runtime_kept && content && !data_gone
        && released;
}

static bool test_late_script_oom_frees_queued_frame_messages(void)
{
    static const char html[] =
        "<!doctype html><style>body.staged{display:none}</style><body><main>"
        "<h1>Queued message retirement</h1><p>"
        "This server-rendered page remains available after the bounded script "
        "realm exhausts its heap while a frame message is waiting for delivery."
        "</p><div id=message-anchor></div></main><script>"
        /* Fill the realm to a fixed 80 KiB of headroom synchronously (the
           author's timers deliberately do not run before the delivery point
           below). The refused oversized delivery then finds an exhausted
           realm whatever the trusted bootstrap happens to leave free; the
           retirement trigger must not depend on the bootstrap's size. */
        "{const m=performance.memory;globalThis.filler=[];"
        "let room=m.jsHeapSizeLimit-m.usedJSHeapSize-80*1024;"
        "while(room>=65536){filler.push(new ArrayBuffer(65536));room-=65536}"
        "if(room>0)filler.push(new ArrayBuffer(room))}"
        "setTimeout(()=>{"
        "document.body.className='staged';"
        "setTimeout("
        "()=>{globalThis.retained=[];for(let i=0;i<64;i++)retained.push("
        "new ArrayBuffer(128*1024))},1)},1)</script></body>";
    static const char child_html[] =
        "<!doctype html><body><p>Message source</p></body>";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = lexbor_installed
        && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_enable_scripts(&navigation, 3 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 64 * 1024, 32 * 1024, 1000);
        /* This covers retiring a realm that has run out of heap; keep its
           limit fixed so the page cannot grow out of the exhaustion. */
        navigation_set_fixed_script_memory_limits(&navigation, true);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool committed = ready && navigation_commit_html(
        &navigation, generation, "https://queued-oom.test/", html,
        sizeof(html) - 1u, 480, NULL, NULL, true);
    bool primed = committed
        && navigation_advance_runtime(&navigation, 2, 4)
        && navigation.page.runtime != NULL;
    NavigationFrame *frame = primed ? navigation_test_add_frame(&navigation)
                                    : NULL;
    bool child_ready = frame != NULL && document_parse(
        &frame->document, &budget, child_html, sizeof(child_html) - 1u, 8u);
    if (child_ready) {
        lxb_dom_node_t *anchor = test_find_id(
            lxb_dom_interface_node(navigation.page.document.html),
            "message-anchor");
        long anchor_handle = anchor == NULL ? 0
            : script_runtime_node_handle(navigation.page.runtime, anchor);
        frame->runtime = script_runtime_create(
            &frame->document, &budget,
            test_small_realm_bytes(&budget, TEST_SMALL_REALM_MARGIN_BYTES), 1000,
            "https://queued-oom-child.test/", &frame->script_result);
        frame->parent_runtime = navigation.page.runtime;
        frame->element = anchor;
        frame->parent_handle = anchor_handle;
        frame->lifecycle_generation = 1u;
        frame->loaded = frame->runtime != NULL;
        snprintf(frame->url, sizeof(frame->url), "%s",
                 "https://queued-oom-child.test/");
        child_ready = frame->runtime != NULL && anchor_handle > 0;
    }
    size_t dropped_before = navigation.frame_messages_dropped;
    size_t charged_before = budget.current;
    if (child_ready) {
        NavigationMessage *first = &navigation.page.messages[0];
        NavigationMessage *second = &navigation.page.messages[1];
        /* Oversized by construction: one byte over the 64 KiB dispatch limit,
           so delivery is refused. The author script filled the realm to
           80 KiB of headroom, so the refused delivery retires an exhausted
           realm and frees the queue. */
        const size_t oversized_json = 64u * 1024u + 1u;
        first->json = budget_malloc(&budget, oversized_json);
        first->target_origin = budget_malloc(&budget, 2u);
        second->json = budget_malloc(&budget, 8u);
        second->target_origin = budget_malloc(&budget, 2u);
        if (first->json != NULL && first->target_origin != NULL
            && second->json != NULL && second->target_origin != NULL) {
            first->json[0] = '"';
            memset(first->json + 1u, 'x', oversized_json - 3u);
            first->json[oversized_json - 2u] = '"';
            first->json[oversized_json - 1u] = '\0';
            memcpy(first->target_origin, "*", 2u);
            memcpy(second->json, "\"later\"", 8u);
            memcpy(second->target_origin, "*", 2u);
            for (size_t i = 0; i < 2u; i++) {
                NavigationMessage *message = &navigation.page.messages[i];
                message->source = frame->runtime;
                message->source_frame_handle = frame->parent_handle;
                message->source_generation = frame->lifecycle_generation;
                snprintf(message->source_origin,
                         sizeof(message->source_origin), "%s",
                         "https://queued-oom-child.test");
            }
            navigation.page.message_count = 2u;
        }
    }
    bool queued = child_ready && navigation.page.message_count == 2u
        && budget.current > charged_before;
    /* Keep this synthetic queue for the post-frame delivery point: the normal
       frame-progress pump also drains messages when a scheduler is attached. */
    FetchScheduler *scheduler = navigation.page.resource_scheduler;
    navigation.page.resource_scheduler = NULL;
    /* Do not advance the synthetic author's next timer before reaching the
       delivery point this test owns.  A zero-time turn still drains queued
       cross-frame messages, making the intended oversized-message OOM—not
       unrelated timer scheduling—the deterministic retirement trigger. */
    bool retired = queued
        && navigation_advance_runtime(&navigation, 0, 4);
    navigation.page.resource_scheduler = scheduler;
    bool freed = retired && navigation.page.runtime == NULL
        && navigation.page.message_count == 0u
        && navigation.page.messages[0].json == NULL
        && navigation.page.messages[0].target_origin == NULL
        && navigation.page.messages[1].json == NULL
        && navigation.page.messages[1].target_origin == NULL
        && navigation.performance.frame_message_soft_failures == 1u
        && navigation.frame_messages_dropped == dropped_before + 1u;
    if (!(committed && primed && queued && retired && freed)) {
        fprintf(stderr,
                "queued OOM committed=%d primed=%d queued=%d retired=%d "
                "freed=%d child=%d runtime=%p messages=%zu dropped=%zu/%zu "
                "soft=%zu "
                "charged=%zu/%zu error=\"%s\" last=\"%s\" frame=\"%s\"\n",
                committed, primed, queued, retired, freed,
                child_ready,
                (void *) navigation.page.runtime,
                navigation.page.message_count, dropped_before,
                navigation.frame_messages_dropped,
                navigation.performance.frame_message_soft_failures,
                charged_before,
                budget.current, navigation.page.script_result.error,
                navigation.last_error, frame->script_result.error);
    }
    if (ready) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return committed && primed && child_ready && queued && retired && freed
        && clean;
}

/* Iframe setup in a page realm at its JS heap limit. The author script
   exhausts the realm from inside the frame-setup step itself (an accessor
   the bootstrap reads there, or the frame's error listener), so the
   allocator refusal lands in that step whatever the arenas have left. */
#define FRAME_OOM_EXHAUST_JS \
    "globalThis.hoard=null;globalThis.exhaust=()=>{let h=null;" \
    "for(const n of [65536,4096,512,64,16,1]){try{for(;;)" \
    "h={b:new ArrayBuffer(n),n:h}}catch(e){}}" \
    "try{for(;;)h={n:h}}catch(e){}globalThis.hoard=h};"

static bool frame_oom_layout_has_text(const NavigationSession *navigation,
                                      const char *needle)
{
    size_t needle_length = strlen(needle);
    for (size_t i = 0; i < navigation->page.layout.count; i++) {
        const DrawCommand *command = &navigation->page.layout.commands[i];
        if (command->type == DRAW_TEXT && command->text != NULL
            && strncmp(command->text, needle, needle_length) == 0)
            return true;
    }
    return false;
}

/* Every frame record the failed setup touched is retired with nothing still
   owned: no fetch, realm, document or queued message. */
static bool frame_oom_records_released(const NavigationSession *navigation)
{
    for (size_t i = 0; i < navigation->page.frame_count; i++) {
        const NavigationFrame *frame = navigation->page.frames[i];
        if (!frame->retired || frame->fetch_pending || frame->loaded
            || frame->runtime != NULL || frame->document.html != NULL)
            return false;
    }
    return navigation->page.message_count == 0u;
}

/* The page committed, paints, and stopped JavaScript the way every other
   realm OOM does. */
static bool frame_oom_page_degraded(const NavigationSession *navigation)
{
    return navigation->page.loaded && navigation->page.runtime == NULL
        && navigation->page.script_memory_limited
        && strcmp(navigation->page.script_result.summary,
                  "JavaScript stopped at its memory limit") == 0
        && frame_oom_layout_has_text(navigation, "Survivor");
}

static bool frame_oom_session_init(Budget *budget,
                                   NavigationSession *navigation,
                                   bool *lexbor_installed)
{
    budget_init(budget, 16 * MIB);
    *lexbor_installed = budget_install_lexbor(budget);
    if (!*lexbor_installed || !navigation_init(navigation, budget, 4))
        return false;
    navigation_enable_scripts(navigation, 3 * MIB, 1000);
    navigation_enable_document_scripts(navigation, 4, 64 * 1024, 32 * 1024,
                                       1000);
    /* Exercises exhaustion itself: keep the configured heap fixed. */
    navigation_set_fixed_script_memory_limits(navigation, true);
    return true;
}

static bool frame_oom_session_clean(Budget *budget,
                                    NavigationSession *navigation,
                                    bool ready, bool lexbor_installed)
{
    if (ready) navigation_destroy(navigation);
    bool clean = budget->current == 0
        && budget_active_allocations(budget, NULL) == 0
        && budget_categories_reconcile(budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(budget) && clean;
    return clean;
}

/* A later navigation in the same session starts its iframe normally. */
static bool frame_oom_next_page_starts_frames(NavigationSession *navigation)
{
    static const char next_html[] =
        "<!doctype html><body><p>Next page</p>"
        "<iframe src='https://frame-oom-next.test/child.html'></iframe>"
        "</body>";
    size_t discovered = navigation->frames_discovered;
    uint64_t generation = navigation_begin(navigation);
    bool committed = navigation_commit_html(
        navigation, generation, "https://frame-oom-next.test/", next_html,
        sizeof(next_html) - 1u, 480, NULL, NULL, true);
    /* The unit fetch backend has no frame responses: the frame is set up
       in the new realm and its fetch then fails as on any test page. */
    return committed && navigation->page.runtime != NULL
        && navigation->frames_discovered == discovered + 1u
        && navigation->page.frame_count == 1u
        && !navigation->page.frames[0]->retired
        && navigation->page.frames[0]->parent_runtime
               == navigation->page.runtime;
}

static bool frame_oom_report(const char *name, const NavigationSession *n,
                             bool committed, bool degraded, bool dropped,
                             bool idle, bool next)
{
    bool ok = committed && degraded && dropped && idle && next;
    if (!ok) {
        fprintf(stderr,
                "%s committed=%d degraded=%d dropped=%d idle=%d next=%d "
                "runtime=%p frames=%zu discovered=%zu failed=%zu "
                "summary=\"%s\" error=\"%s\" last=\"%s\"\n",
                name, committed, degraded, dropped, idle, next,
                (void *) n->page.runtime, n->page.frame_count,
                n->frames_discovered, n->frames_failed,
                n->page.script_result.summary, n->page.script_result.error,
                n->last_error);
    }
    return ok;
}

static bool test_frame_window_setup_oom_commits_top_document(void)
{
    /* The bootstrap reads the iframe's isConnected while it creates the
       frame's WindowProxy (script_runtime_set_frame_window_state). The
       accessor exhausts the realm there, once, for the first iframe; the
       second iframe must not start after the realm is retired. */
    static const char html[] =
        "<!doctype html><title>Frame setup OOM</title><body><main>"
        "<h1>Survivor heading</h1><p>The top document commits and paints "
        "although its realm ran out of memory creating an iframe window."
        "</p></main>"
        "<iframe id=victim src='https://frame-oom.test/a.html'></iframe>"
        "<iframe id=later src='https://frame-oom.test/b.html'></iframe>"
        "<script>" FRAME_OOM_EXHAUST_JS
        "let armed=true;__tilefinchTestBrowserPatch(Object.getPrototypeOf("
        "document.getElementById('victim')),'isConnected',{"
        "get(){if(armed&&this.id==='victim'){armed=false;exhaust()}"
        "return true}},true)"
        "</script></body>";
    Budget budget;
    bool lexbor_installed = false;
    NavigationSession navigation = {0};
    bool ready = frame_oom_session_init(&budget, &navigation,
                                        &lexbor_installed);
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    /* The exhausting isConnected accessor is installed through the test
       seam (__tilefinchTestBrowserPatch). */
    bool committed = ready && navigation_commit_html(
        &navigation, generation, "https://frame-oom.test/", html,
        sizeof(html) - 1u, 480, NULL, NULL, true);
    bool degraded = committed && frame_oom_page_degraded(&navigation);
    bool dropped = committed && navigation.page.frame_count == 1u
        && navigation.frames_discovered == 1u
        && navigation.frames_failed == 1u
        && frame_oom_records_released(&navigation);
    /* The retired page keeps ticking as a static page. */
    bool idle = committed && navigation_advance_runtime(&navigation, 16, 4);
    bool next = degraded && dropped && idle
        && frame_oom_next_page_starts_frames(&navigation);
    bool ok = frame_oom_report("frame window OOM", &navigation, committed,
                               degraded, dropped, idle, next);
    bool clean = frame_oom_session_clean(&budget, &navigation, ready,
                                         lexbor_installed);
    return ok && clean;
}

static bool test_frame_error_event_oom_commits_top_document(void)
{
    /* The unit fetch backend cannot start a frame fetch, so discovery
       dispatches a load event at the first iframe while setting it up; its
       listener exhausts the realm. The second iframe must not start after
       the realm is retired. */
    static const char html[] =
        "<!doctype html><title>Frame error OOM</title><body><main>"
        "<h1>Survivor heading</h1><p>The top document commits and paints "
        "although a frame load listener ran its realm out of memory."
        "</p></main>"
        "<iframe id=victim src='https://frame-oom.test/a.html'></iframe>"
        "<iframe id=later src='https://frame-oom.test/b.html'></iframe>"
        "<script>" FRAME_OOM_EXHAUST_JS
        "document.getElementById('victim').addEventListener('load',"
        "()=>exhaust())</script></body>";
    Budget budget;
    bool lexbor_installed = false;
    NavigationSession navigation = {0};
    bool ready = frame_oom_session_init(&budget, &navigation,
                                        &lexbor_installed);
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool committed = ready && navigation_commit_html(
        &navigation, generation, "https://frame-oom.test/", html,
        sizeof(html) - 1u, 480, NULL, NULL, true);
    bool degraded = committed && frame_oom_page_degraded(&navigation);
    bool dropped = committed && navigation.page.frame_count == 1u
        && navigation.frames_discovered == 1u
        && navigation.frames_failed == 1u
        && frame_oom_records_released(&navigation);
    bool idle = committed && navigation_advance_runtime(&navigation, 16, 4);
    bool next = degraded && dropped && idle
        && frame_oom_next_page_starts_frames(&navigation);
    bool ok = frame_oom_report("frame error OOM", &navigation, committed,
                               degraded, dropped, idle, next);
    bool clean = frame_oom_session_clean(&budget, &navigation, ready,
                                         lexbor_installed);
    return ok && clean;
}

static bool frame_oom_ignore_message(void *opaque, ScriptRuntime *source,
                                     long target_frame_handle,
                                     const char *json,
                                     const char *target_origin,
                                     const char *task_kind,
                                     uint64_t task_sequence,
                                     const uint8_t *key_bytes,
                                     size_t key_length)
{
    (void) opaque; (void) source; (void) target_frame_handle; (void) json;
    (void) target_origin; (void) task_kind; (void) task_sequence;
    (void) key_bytes; (void) key_length;
    return false;
}

static bool test_frame_messaging_refusal_keeps_page_and_realm(void)
{
    /* Configuring a top realm's messaging allocates nothing, so it cannot
       run out of memory; its one refusal is a realm that already has child
       frame globals. Force that, then insert an iframe: the runtime turn
       that discovers it keeps the page and its healthy realm, starts no
       frame, and the realm keeps running. */
    static const char html[] =
        "<!doctype html><title>Frame messaging refusal</title><body><main>"
        "<h1>Survivor heading</h1><p>Text.</p></main></body>";
    Budget budget;
    bool lexbor_installed = false;
    NavigationSession navigation = {0};
    bool ready = frame_oom_session_init(&budget, &navigation,
                                        &lexbor_installed);
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool committed = ready && navigation_commit_html(
        &navigation, generation, "https://frame-oom.test/", html,
        sizeof(html) - 1u, 480, NULL, NULL, true);
    ScriptResult probe = {0};
    bool forced = committed
        && script_runtime_configure_messaging(
            navigation.page.runtime, true, true, false, true,
            frame_oom_ignore_message, NULL)
        && !script_runtime_configure_messaging(
            navigation.page.runtime, false, true, false, true,
            frame_oom_ignore_message, NULL)
        && script_runtime_evaluate_diagnostic(
            navigation.page.runtime,
            "const f=document.createElement('iframe');"
            "f.src='https://frame-oom.test/late.html';"
            "document.body.appendChild(f);",
            "frame-oom-test", &probe);
    size_t failed_before = navigation.frames_failed;
    bool advanced = forced
        && navigation_advance_runtime(&navigation, 16, 4);
    bool contained = advanced && navigation.page.loaded
        && navigation.page.runtime != NULL
        && navigation.page.frame_count == 0u
        && navigation.frames_failed == failed_before + 1u
        && frame_oom_layout_has_text(&navigation, "Survivor");
    bool alive = contained
        && script_runtime_evaluate_diagnostic(
            navigation.page.runtime, "'alive'", "frame-oom-test", &probe)
        && navigation_advance_runtime(&navigation, 16, 4);
    bool ok = frame_oom_report("frame messaging refusal", &navigation,
                               committed, forced && advanced, contained,
                               alive, true);
    bool clean = frame_oom_session_clean(&budget, &navigation, ready,
                                         lexbor_installed);
    return ok && clean;
}

/* Frame completion: the runtime pump finishes a discovered frame's fetch
   and the parent realm records the result (its WindowProxy state, then a
   load or error event). The page commits with one iframe whose fetch the
   unit backend refused at discovery; the test completes that same frame
   with a synthetic response, as the pump would. */
static bool frame_completion_oom_commit(NavigationSession *navigation,
                                        const char *html, size_t length,
                                        const char *arm_js)
{
    uint64_t generation = navigation_begin(navigation);
    ScriptResult probe = {0};
    return navigation_commit_html(
               navigation, generation, "https://frame-oom.test/", html,
               length, 480, NULL, NULL, true)
        && navigation->page.runtime != NULL
        && navigation->page.frame_count == 1u
        && !navigation->page.frames[0]->retired
        && !navigation->page.frames[0]->fetch_pending
        && (arm_js == NULL
            || script_runtime_evaluate_diagnostic(
                   navigation->page.runtime, arm_js, "frame-oom-test",
                   &probe));
}

static const char frame_completion_child_html[] =
    "<!doctype html><body><p>Child document</p></body>";

/* Script retirement leaves the page scheduler and static content alive.
   An unclaimed response must not occupy a scheduler slot until navigation. */
static bool frame_finish_unclaimed_response(bool consume)
{
    static const char html[] =
        "<!doctype html><body><p>Survivor</p>"
        "<iframe src='/loaded'></iframe><iframe src='/page'></iframe>";
    Budget budget;
    NavigationSession nav = {0};
    bool installed = false;
    bool ready = frame_oom_session_init(&budget, &nav, &installed);
    bool ok = ready && navigation_commit_html(
        &nav, navigation_begin(&nav), "https://async-engine.test/", html,
        sizeof(html) - 1u, 480, NULL, NULL, true)
        && nav.page.frame_count == 2u && nav.page.runtime != NULL;
    if (!ok) {
        (void) frame_oom_session_clean(&budget, &nav, ready, installed);
        return false;
    }
    NavigationFrame *loaded = nav.page.frames[0];
    NavigationFrame *waiting = nav.page.frames[1];
    if (ok) nav.images = &nav.page.images;
    ok = ok && navigation_test_complete_frame(
            &nav, loaded, 200, frame_completion_child_html,
            sizeof(frame_completion_child_html) - 1u)
        && loaded->loaded && loaded->presentation != NULL
        && !waiting->retired && !waiting->fetch_pending;
    FetchScheduler *scheduler = nav.page.resource_scheduler;
    const FetchRequest request = {.method = "GET"};
    uint64_t id = 0;
    char error[128] = {0};
    bool replay = consume && fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/tests/fixtures/http-browser-engine-async", error, sizeof(error));
    if (ok && scheduler != NULL && (!consume || replay)) {
        if (!consume) fetch_inject_failure_once(FETCH_INJECT_CANCELLED);
        id = fetch_scheduler_enqueue(scheduler, waiting->url, &request, 1024, 100);
        fetch_inject_failure_once(FETCH_INJECT_NONE);
        waiting->fetch_request_id = id;
        waiting->fetch_pending = id != 0;
    }
    if (consume) {
        /* A successfully delivered document keeps its frame but no longer
           owns a transport request. */
        for (int i = 0; id && waiting->fetch_pending && i < 8; ++i)
            if (!navigation_advance_runtime(&nav, 16, 4)) break;
        if (replay) fetch_trace_end();
        bool cleared = id && waiting->loaded && !waiting->fetch_pending && !waiting->fetch_request_id
            && !fetch_scheduler_request_complete(scheduler, id);
        if (!cleared) fprintf(stderr, "frame completion: loaded=%d pending=%d id=%llu\n",
            waiting->loaded, waiting->fetch_pending, (unsigned long long)waiting->fetch_request_id);
        navigation_cancel_network_work(&nav, "stop after frame");
        return frame_oom_session_clean(&budget, &nav, ready, installed) && cleared;
    }
    bool queued = ok && fetch_scheduler_request_complete(scheduler, id);
    if (queued) {
        navigation_retire_current_page_scripts(&nav);
        navigation_retire_current_page_scripts(&nav);
    }
    bool released = queued && !fetch_scheduler_request_complete(scheduler, id)
        && waiting->retired && !waiting->fetch_pending
        && waiting->parent_runtime == NULL;
    bool kept = queued && loaded->loaded && !loaded->retired
        && loaded->runtime == NULL && loaded->parent_runtime == NULL
        && loaded->document.html != NULL && loaded->presentation != NULL
        && navigation_advance_runtime(&nav, 16, 4)
        && frame_oom_layout_has_text(&nav, "Survivor");
    if (!released || !kept)
        fprintf(stderr, "frame retirement: setup=%d frames=%zu loaded=%d "
                "pending=%d queued=%d released=%d kept=%d\n",
                ok, nav.page.frame_count, loaded->loaded,
                waiting->fetch_pending, queued, released, kept);
    bool clean = frame_oom_session_clean(&budget, &nav, ready, installed);
    return released && kept && clean;
}

static bool test_frame_retirement_with_unclaimed_response(void)
{
    return frame_finish_unclaimed_response(false) && frame_finish_unclaimed_response(true);
}

/* A fifth frame the page has no memory for is not a failed network
   request. The same source can start once an earlier element is gone. */
static bool test_frame_source_waits_for_slot(void)
{
    static const char html[] =
        "<!doctype html><body><div id=statusline></div>"
        "<iframe id=first src='/a'></iframe><iframe src='/b'></iframe>"
        "<iframe src='/c'></iframe><iframe src='/d'></iframe>"
        "<iframe src='/waiting'></iframe>";
    Budget budget;
    NavigationSession nav = {0};
    bool installed = false;
    bool ready = frame_oom_session_init(&budget, &nav, &installed);
    ScriptResult result = {0};
    /* With the memory for it, all five start. */
    bool ok = ready && navigation_commit_html(
        &nav, navigation_begin(&nav), "https://frame-oom.test/", html,
        sizeof(html) - 1u, 480, NULL, NULL, true)
        && nav.page.frame_count == 5u;
    size_t kept_free = NAVIGATION_FRAME_ADMISSION_BYTES - 64u * 1024u;
    void *ballast = budget_malloc(&budget, budget_remaining(&budget)
                                  - kept_free);
    nav.frames_discovered = 0;
    ok = ok && ballast != NULL && navigation_commit_html(
        &nav, navigation_begin(&nav), "https://frame-oom.test/", html,
        sizeof(html) - 1u, 480, NULL, NULL, true)
        && nav.page.frame_count == NAVIGATION_FRAME_UNASKED
        && nav.frames_discovered == 5u
        && script_runtime_evaluate_diagnostic(nav.page.runtime,
            "document.getElementById('statusline').textContent='busy'",
            "frame-wait", &result)
        && navigation_advance_runtime(&nav, 16, 4)
        && nav.frames_discovered == 5u
        && script_runtime_evaluate_diagnostic(nav.page.runtime,
            "document.getElementById('first').remove()", "frame-wait", &result)
        && navigation_advance_runtime(&nav, 16, 4)
        && navigation_advance_runtime(&nav, 16, 4)
        && !nav.page.frames[0]->retired
        && !strcmp(nav.page.frames[0]->url, "https://frame-oom.test/waiting")
        && nav.frames_discovered == 6u;
    if (!ok)
        fprintf(stderr, "frame wait: count=%zu failed=%zu attempts=%zu retired=%d\n",
                nav.page.frame_count, nav.frames_failed, nav.frames_discovered,
                nav.page.frames[0]->retired);
    budget_free(&budget, ballast);
    return frame_oom_session_clean(&budget, &nav, ready, installed) && ok;
}

/* A rescan after an unrelated mutation is not a new request. Neither a
   redirect nor a terminal failure changes the element's source. */
static bool test_frame_source_lifetime(void)
{
    static const char html[] =
        "<!doctype html><body><div id=statusline></div>"
        "<iframe id=child src='/start'></iframe>";
    Budget budget;
    NavigationSession nav = {0};
    bool installed = false;
    bool ready = frame_oom_session_init(&budget, &nav, &installed);
    ScriptResult result = {0};
    bool ok = ready && frame_completion_oom_commit(&nav, html, sizeof(html) - 1u,
        "var f=document.getElementById('child'),"
        "line=document.getElementById('statusline')");
    if (!ok) {
        (void) frame_oom_session_clean(&budget, &nav, ready, installed);
        return false;
    }
    NavigationFrame *frame = nav.page.frames[0];
    if (ok) nav.images = &nav.page.images;
    ok = ok && navigation_test_complete_frame(&nav, frame, 200,
        frame_completion_child_html, sizeof(frame_completion_child_html) - 1u);
    lxb_dom_node_t *node = frame->element;
    ok = ok && images_find_node(&nav.page.images, node) != NULL;
    /* A nested frame disappearing also changes only the pixels of the
       outer snapshot. Its image record and its geometry do not move. */
    nav.relayout_damage_valid = false;
    bool repaint = ok && script_runtime_evaluate_diagnostic(frame->runtime,
        "document.body.style.background='red'", "frame-pixels", &result)
        && navigation_test_refresh_frame_presentation(&nav, frame)
        && nav.relayout_damage_valid;
    /* Simulate the effective URL committed by the redirecting transport. */
    snprintf(frame->url, sizeof(frame->url), "https://frame-oom.test/final");
    bool stable = ok && script_runtime_evaluate_diagnostic(nav.page.runtime,
        "line.textContent='unrelated'", "frame-source", &result)
        && navigation_advance_runtime(&nav, 16, 4)
        && nav.frames_discovered == 1u && frame->loaded;
    bool replaced = ok && script_runtime_evaluate_diagnostic(nav.page.runtime,
        "f.src='about:blank'", "frame-source", &result)
        && navigation_advance_runtime(&nav, 16, 4)
        && frame->retired && images_find_node(&nav.page.images, node) == NULL;
    bool failed = ok && script_runtime_evaluate_diagnostic(nav.page.runtime,
        "f.src='/missing'", "frame-source", &result)
        && navigation_advance_runtime(&nav, 16, 4) && !frame->retired
        && script_runtime_evaluate_diagnostic(nav.page.runtime,
            "var loads=0;f.onload=()=>{line.textContent=String(++loads)}",
            "frame-source", &result)
        && navigation_test_complete_frame(&nav, frame, 0, "", 0);
    size_t attempts = nav.frames_discovered;
    bool quiet = failed && navigation_advance_runtime(&nav, 16, 4)
        && navigation_advance_runtime(&nav, 16, 4)
        && frame->retired && nav.frames_discovered == attempts
        && script_runtime_evaluate_diagnostic(nav.page.runtime,
            "if(loads!==1)throw Error('load count')", "frame-source", &result);
    bool retry = quiet && script_runtime_evaluate_diagnostic(nav.page.runtime,
        "f.src='/missing'", "frame-source", &result)
        && navigation_advance_runtime(&nav, 16, 4)
        && nav.frames_discovered == attempts + 1u && !frame->retired;
    if (!repaint || !stable || !replaced || !quiet || !retry)
        fprintf(stderr, "frame source: setup=%d repaint=%d stable=%d cleared=%d failed=%d "
                "quiet=%d retry=%d attempts=%zu/%zu\n",
                ok, repaint, stable, replaced, failed, quiet, retry, attempts,
                nav.frames_discovered);
    bool clean = frame_oom_session_clean(&budget, &nav, ready, installed);
    return repaint && stable && replaced && quiet && retry && clean;
}

static bool test_remote_frame_local_replacement(void)
{
    static const char html[] =
        "<!doctype html><body><p>Parent survives</p>"
        "<iframe id=victim src='https://frame-oom.test/old'></iframe></body>";
    static const char *const changes[] = {
        "f.srcdoc='<p>Local replacement</p>';",
        "f.removeAttribute('src');",
        "f.src='';",
        "f.src='about:blank';",
        "f.src=URL.createObjectURL(new Blob(['<p>Blob replacement</p>'],"
            "{type:'text/html'}));"
    };
    bool all_ok = true;
    for (size_t variant = 0; variant < sizeof(changes) / sizeof(changes[0]);
         variant++) {
        Budget budget;
        NavigationSession navigation = {0};
        bool installed = false;
        bool ready = frame_oom_session_init(&budget, &navigation, &installed);
        bool ok = ready && frame_completion_oom_commit(
            &navigation, html, sizeof(html) - 1u, NULL)
            && navigation_test_complete_frame(
                &navigation, navigation.page.frames[0], 200,
                frame_completion_child_html,
                sizeof(frame_completion_child_html) - 1u);
        ScriptResult probe = {0};
        /* Retire a loaded descendant as well as messages already accepted
           from both old realms. They must not outlive the local replacement. */
        if (variant == 0u) {
            ok = ok && script_runtime_evaluate_diagnostic(
                navigation.page.frames[0]->runtime,
                "var child=document.createElement('iframe');"
                "child.src='https://frame-oom.test/nested';"
                "document.body.appendChild(child);",
                "frame-local-test", &probe)
                && navigation_advance_runtime(&navigation, 16, 4)
                && navigation.page.frame_count == 2u
                && navigation_test_complete_frame(
                    &navigation, navigation.page.frames[1], 200,
                    frame_completion_child_html,
                    sizeof(frame_completion_child_html) - 1u)
                && script_runtime_evaluate_diagnostic(
                    navigation.page.frames[1]->runtime,
                    "parent.postMessage('old descendant','*');",
                    "frame-local-test", &probe);
        }
        ok = ok && script_runtime_evaluate_diagnostic(
            navigation.page.frames[0]->runtime,
            "parent.postMessage('old remote','*');",
            "frame-local-test", &probe)
            && navigation.page.message_count != 0u;
        size_t discovered = navigation.frames_discovered;
        uint64_t old_generation = navigation.page.frames[0]->lifecycle_generation;
        char script[512];
        snprintf(script, sizeof(script),
            "var f=document.getElementById('victim');%s"
            "f.contentWindow.replacementMarker='kept';", changes[variant]);
        ok = ok && script_runtime_evaluate_diagnostic(
            navigation.page.runtime, script, "frame-local-test", &probe)
            && navigation_advance_runtime(&navigation, 16, 4);
        /* srcdoc and blob: text loads in the old frame's place, and needs
           no realm; the others leave a blank document. */
        bool has_text = variant == 0u || variant == 4u;
        const NavigationFrame *left = navigation.page.frames[0];
        bool retired = ok && left->runtime == NULL && !left->fetch_pending
            && left->loaded == has_text && left->local == has_text
            && left->retired == !has_text
            && navigation.frames_discovered == discovered + has_text
            && navigation.page.message_count == 0u;
        if (variant == 0u)
            retired = retired && navigation.page.frames[1]->retired
                && navigation.page.frames[1]->runtime == NULL;
        bool local = ok && script_runtime_evaluate_diagnostic(
            navigation.page.runtime,
            "if(f.contentWindow.replacementMarker!=='kept')"
            "throw Error('replacement proxy was reset');",
            "frame-local-test", &probe);
        bool restarted = local && script_runtime_evaluate_diagnostic(
            navigation.page.runtime,
            "f.removeAttribute('srcdoc');"
            "f.src='https://frame-oom.test/new';",
            "frame-local-test", &probe)
            && navigation_advance_runtime(&navigation, 16, 4)
            && !navigation.page.frames[0]->retired
            && navigation.page.frames[0]->lifecycle_generation > old_generation
            && navigation_test_complete_frame(
                &navigation, navigation.page.frames[0], 200,
                frame_completion_child_html,
                sizeof(frame_completion_child_html) - 1u)
            && navigation.page.frames[0]->loaded
            && navigation.page.frames[0]->runtime != NULL;
        bool clean = frame_oom_session_clean(
            &budget, &navigation, ready, installed);
        if (!retired || !local || !restarted || !clean) {
            fprintf(stderr, "local frame replacement %zu: setup=%d "
                    "retired=%d local=%d restarted=%d clean=%d\n",
                    variant, ok, retired, local, restarted, clean);
            all_ok = false;
        }
    }
    return all_ok;
}

/* Advances the page, then runs an assertion that throws when it fails. */
static bool frame_memory_check(NavigationSession *nav, unsigned turns,
                               const char *assertion)
{
    ScriptResult result = {0};
    for (unsigned i = 0; i < turns; i++)
        if (!navigation_advance_runtime(nav, 16, 4)) return false;
    bool ok = script_runtime_evaluate_diagnostic(
        nav->page.runtime, assertion, "frame-memory", &result);
    if (!ok)
        fprintf(stderr, "frame from memory: %s; page: %s; frames=%zu\n",
                result.error, nav->page.script_result.error,
                nav->page.frame_count);
    return ok;
}

/* Documents the page makes itself: each kind loads once, runs its scripts,
   and has the origin its source gives it. */
static bool test_frames_from_memory(void)
{
#define TELL(name) "<script>parent.postMessage('" name "|'+origin+'|'+location.href.split(',')[0].split('/')[0],'*')<\\/script>"
#define TELL_ATTRIBUTE(name) "<script>parent.postMessage('" name "|'+origin+'|'+location.href.split(',')[0].split('/')[0],'*')</script>"
    static const char html[] =
        "<!doctype html><body><script>var got=[],loads=[];"
        "onmessage=e=>got.push(e.data+(e.origin===origin?'':'|'+e.origin));"
        "</script>"
        "<iframe id=a srcdoc=\"" TELL_ATTRIBUTE("doc") "\"></iframe>"
        "<iframe id=b sandbox srcdoc=\"" TELL_ATTRIBUTE("quiet") "\"></iframe>"
        "<iframe id=c sandbox=allow-scripts srcdoc=\""
        TELL_ATTRIBUTE("boxed") "<script>{let n=document.createElement("
        "'iframe');n.srcdoc='<script>top.postMessage(`nested|`+origin,`*`)"
        "</scr'+'ipt>';document.documentElement.append(n)}</script>"
        "\"></iframe>"
        "<iframe id=d src=\"data:text/html," TELL_ATTRIBUTE("data")
        "\"></iframe><iframe id=e></iframe><iframe id=f></iframe>"
        "<iframe id=g></iframe><script>"
        "for(const f of document.querySelectorAll('iframe'))"
        "f.addEventListener('load',()=>loads.push(f.id));"
        "e.contentDocument.open();e.contentDocument.write(\""
        TELL("written") "\");e.contentDocument.close();"
        "f.src=URL.createObjectURL(new Blob([\"" TELL("blob") "\"],"
        "{type:'text/html'}));"
        "g.contentDocument.body.textContent='put in';"
        "</script></body>";
#undef TELL
#undef TELL_ATTRIBUTE
    Budget budget;
    NavigationSession nav = {0};
    bool installed = false;
    bool ready = frame_oom_session_init(&budget, &nav, &installed);
    budget.limit = 40 * MIB;
    bool ok = ready && navigation_commit_html(
        &nav, navigation_begin(&nav), "https://frame-oom.test/", html,
        sizeof(html) - 1u, 480, NULL, NULL, true)
        && frame_memory_check(&nav, 24,
            "{const want=['blob|https://frame-oom.test|blob:https:',"
            "'boxed|null|about:srcdoc|null','data|null|data:text|null',"
            "'doc|https://frame-oom.test|about:srcdoc','nested|null|null',"
            "'written|https://frame-oom.test|https:'].join();"
            "if(got.sort().join()!==want)throw Error(got.join());"
            "if(new Set(loads).size!==loads.length"
            "||!['a','b','c','d','e','f'].every(x=>loads.includes(x)))"
            "throw Error('loads '+loads);"
            "if(a.contentDocument.URL!=='about:srcdoc'||c.contentDocument"
            "||d.contentDocument)throw Error('reach')}");
    /* A document without script draws without a realm. */
    size_t still = 0;
    for (size_t i = 0; ok && i < nav.page.frame_count; i++)
        still += nav.page.frames[i]->loaded
            && nav.page.frames[i]->runtime == NULL;
    if (ok && still != 2u) {
        fprintf(stderr, "frame from memory: %zu without realm\n", still);
        ok = false;
    }
    return frame_oom_session_clean(&budget, &nav, ready, installed) && ok;
}

/* The page's policy holds in every document it makes, and decides which
   addresses a frame may load. */
static bool test_frames_from_memory_policy(void)
{
#define PAIR(name) "<script nonce=n>parent.postMessage('" name "','*')<\\/script><script>parent.postMessage('" name " bare','*')<\\/script>"
    static const char html[] =
        "<!doctype html><meta http-equiv=Content-Security-Policy "
        "content=\"script-src 'nonce-n'; frame-src 'self'\"><body>"
        "<iframe id=a></iframe><iframe id=b></iframe><iframe id=c></iframe>"
        "<iframe id=d></iframe><script nonce=n>var got=[];"
        "onmessage=e=>got.push(e.data);"
        "a.srcdoc=\"" PAIR("doc") "\";"
        "b.contentDocument.write(\"" PAIR("written") "\");"
        "b.contentDocument.close();"
        "c.src='data:text/html,'+encodeURIComponent(\"" PAIR("data") "\");"
        "d.src=URL.createObjectURL(new Blob([\"" PAIR("blob") "\"],"
        "{type:'text/html'}));</script></body>";
#undef PAIR
    Budget budget;
    NavigationSession nav = {0};
    bool installed = false;
    bool ready = frame_oom_session_init(&budget, &nav, &installed);
    budget.limit = 40 * MIB;
    bool ok = ready && navigation_commit_html(
        &nav, navigation_begin(&nav), "https://frame-oom.test/", html,
        sizeof(html) - 1u, 480, NULL, NULL, true)
        && frame_memory_check(&nav, 24,
            "if(got.sort().join()!=='doc,written')throw Error(got.join())");
    return frame_oom_session_clean(&budget, &nav, ready, installed) && ok;
}

/* A link or form goes to the frame its target names, and a frame's own to
   the frame; the page stays. A sandbox can refuse a form. */
static bool test_frame_targets(void)
{
    static const char html[] =
        "<!doctype html><body><iframe name=fr></iframe>"
        "<iframe name=box sandbox=allow-scripts></iframe>"
        "<form id=f action='/post' method=post target=fr>"
        "<input name=a value='1 2'></form>"
        "<a id=l href='/link' target=fr>link</a></body>";
    static const char child[] = "<!doctype html><body>"
        "<a id=own href='/own'>own</a>"
        "<a id=up href='/up'>up</a><a id=out href='/out'>out</a>"
        "<form id=form action='/sent' method=post><input name=c value=d>"
        "</form></body>";
    static const struct { const char *name, *script; bool from_frame;
        const char *url; ScriptFrameNavigationKind kind; const char *body;
    } steps[] = {
        {"form", "f.submit()", false, "https://frame-oom.test/post",
         SCRIPT_FRAME_POST, "a=1+2"},
        {"link", "l.click()", false, "https://frame-oom.test/link",
         SCRIPT_FRAME_GET, ""},
        {"own link", "own.click()", true, "https://frame-oom.test/own",
         SCRIPT_FRAME_GET, ""},
        /* <base> cannot send the page around the frame on. */
        {"base _top", "document.head.innerHTML='<base target=_top>';"
         "up.click()", true, "https://frame-oom.test/up",
         SCRIPT_FRAME_GET, ""},
        {"base _blank", "document.head.innerHTML='<base target=_blank>';"
         "out.click()", true, "https://frame-oom.test/out",
         SCRIPT_FRAME_GET, ""},
        {"own form", "form.submit()", true, "https://frame-oom.test/sent",
         SCRIPT_FRAME_POST, "c=d"}
    };
    Budget budget;
    NavigationSession nav = {0};
    bool installed = false;
    bool ready = frame_oom_session_init(&budget, &nav, &installed);
    budget.limit = 40 * MIB;
    bool ok = ready && navigation_commit_html(
        &nav, navigation_begin(&nav), "https://frame-oom.test/", html,
        sizeof(html) - 1u, 480, NULL, NULL, true)
        && navigation_advance_runtime(&nav, 16, 4);
    for (size_t i = 0; ok && i < sizeof(steps) / sizeof(steps[0]); i++) {
        ScriptResult result = {0};
        NavigationFrame *frame = nav.page.frame_count == 0
            ? NULL : nav.page.frames[0];
        ok = script_runtime_evaluate_diagnostic(
                steps[i].from_frame ? frame->runtime : nav.page.runtime,
                steps[i].script, "frame-target", &result)
            && navigation_advance_runtime(&nav, 16, 4)
            && navigation_advance_runtime(&nav, 16, 4);
        frame = nav.page.frame_count == 0 ? NULL : nav.page.frames[0];
        ok = ok && frame != NULL && frame->request != NULL
            && strcmp(frame->url, steps[i].url) == 0
            && frame->request->kind == steps[i].kind
            && strcmp(frame->request->body, steps[i].body) == 0
            && nav.page.frame_count == 1u
            && navigation_test_complete_frame(&nav, frame, 200, child,
                                              sizeof(child) - 1u)
            && frame->loaded && frame->runtime != NULL;
        if (!ok)
            fprintf(stderr, "frame target %s: %s url=%s frames=%zu\n",
                    steps[i].name, result.error,
                    frame == NULL ? "" : frame->url, nav.page.frame_count);
    }
    /* The same document under a sandbox without allow-forms. */
    ScriptResult result = {0};
    ok = ok && script_runtime_evaluate_diagnostic(nav.page.runtime,
            "document.querySelector('[name=box]').src='/boxed'",
            "frame-target", &result)
        && navigation_advance_runtime(&nav, 16, 4)
        && nav.page.frame_count == 2u
        && navigation_test_complete_frame(&nav, nav.page.frames[1], 200,
                                          child, sizeof(child) - 1u)
        && script_runtime_evaluate_diagnostic(nav.page.frames[1]->runtime,
            "form.submit()", "frame-target", &result)
        && navigation_advance_runtime(&nav, 16, 4)
        && navigation_advance_runtime(&nav, 16, 4)
        && nav.page.frames[1]->loaded
        && strcmp(nav.page.frames[1]->url,
                  "https://frame-oom.test/boxed") == 0;
    if (!ok) fprintf(stderr, "frame targets failed: %s\n", result.error);
    return frame_oom_session_clean(&budget, &nav, ready, installed) && ok;
}

/* The window's load event waits for what the page asked for, here a frame
   and a script the page adds, but not for a frame that never answers. */
static bool load_event_case(bool answered)
{
    static const char html[] =
        "<!doctype html><head><script>var log=[];"
        "document.onreadystatechange=()=>log.push(document.readyState);"
        "onpageshow=e=>log.push('show:'+e.persisted);"
        "</script></head><body onload=\"log.push('load')\""
        " onoffline=\"log.push('offline:'+(onoffline===document.body.onoffline))\">"
        "<iframe src=/slow onload=\"log.push('frame')\"></iframe>"
        "<iframe src=/far loading=lazy></iframe>"
        "<script>document.addEventListener('DOMContentLoaded',()=>{"
        "log.push('dcl');const l=document.createElement('link');"
        "l.rel='prefetch';l.onload=()=>log.push('link');l.href='/later';"
        "document.head.append(l);"
        "const no=document.createElement('link');no.rel='preload';"
        "no.onload=()=>log.push('no as');no.href='/x';"
        "document.head.append(no);dispatchEvent(new Event('offline'))})"
        "</script></body>";
    static const char child[] = "<!doctype html><p>child</p>";
    Budget budget;
    NavigationSession nav = {0};
    bool installed = false;
    bool ready = frame_oom_session_init(&budget, &nav, &installed);
    budget.limit = 40 * MIB;
    ScriptResult result = {0};
    bool ok = ready && navigation_commit_html(
        &nav, navigation_begin(&nav), "https://frame-oom.test/", html,
        sizeof(html) - 1u, 480, NULL, NULL, true);
    /* The test transport answers at once with a failure. Ask again: no answer
       comes for a request the scheduler does not know. */
    ok = ok && nav.page.frame_count != 0;
    if (ok) {
        nav.page.frames[0]->fetch_request_id = 0;
        nav.page.frames[0]->fetch_pending = true;
    }
    for (int i = 0; ok && i < 4; i++)
        ok = navigation_advance_runtime(&nav, 16, 4);
    ok = ok && script_runtime_waits_for_load(nav.page.runtime)
        && script_runtime_evaluate_diagnostic(
               nav.page.runtime, "pocSummary=log.join()", "load-event", &result)
        && strcmp(result.summary, "interactive,dcl,offline:true,frame,link") == 0;
    if (ok && answered)
        ok = navigation_test_complete_frame(&nav, nav.page.frames[0], 200,
                                            child, sizeof(child) - 1u);
    uint64_t started = tilefinch_platform_monotonic_time_us();
    while (ok && script_runtime_waits_for_load(nav.page.runtime)
           && tilefinch_platform_monotonic_time_us() - started < 5000000u) {
        ok = navigation_advance_runtime(&nav, 16, 4);
        if (!answered) usleep(20000);
    }
    ok = ok && script_runtime_evaluate_diagnostic(
            nav.page.runtime, "pocSummary=log.slice(5).join()", "load-event", &result)
        && strcmp(result.summary, answered
                  ? "frame,complete,load,show:false"
                  : "complete,load,show:false") == 0;
    if (!ok)
        fprintf(stderr, "load event (answered=%d): %s %s %s\n", answered, nav.last_error,
                result.summary, result.error);
    return frame_oom_session_clean(&budget, &nav, ready, installed) && ok;
}

static bool test_load_event_waits(void) { return load_event_case(true); }
static bool test_load_event_limit(void) { return load_event_case(false); }

/* While a managed challenge frame works, the page's idle realm gives back
   the garbage its own automatic collection has not reached, before the
   frame runs, when the page Budget is short. An ordinary frame, or a page
   with room, leaves the parent's collection to its own pacing. The parent
   still gets the frame's message afterwards. */
static bool challenge_frame_collect_case(const char *frame_url, bool pressure,
                                         size_t *freed_out)
{
    static const char parent_script[] =
        "addEventListener('message',function(e){globalThis.got=e.data;});";
    static const char child_html[] =
        "<!doctype html><body><p>Child</p>"
        "<script>parent.postMessage('done','*');</script></body>";
    /* Keep the cycles reachable until construction has finished. Otherwise
       an ordinary GC mid-loop can reclaim most of the fixture before the
       navigation turn whose reclamation this test is measuring. */
    static const char garbage[] =
        "(function(){var roots=[];for(var i=0;i<1200;i++){var o={i:i,"
        "pad:[i,i,i,i,i,i,i,i,i,i,i,i]};o.self=o;roots.push(o);}})();";
    char html[512];
    snprintf(html, sizeof(html),
             "<!doctype html><body><p>Checking</p><script>%s</script>"
             "<iframe src='%s'></iframe></body>", parent_script, frame_url);
    Budget budget;
    NavigationSession navigation = {0};
    bool installed = false;
    bool ready = frame_oom_session_init(&budget, &navigation, &installed);
    /* Room for the garbage under the parent's own collection threshold. */
    if (ready) navigation_enable_scripts(&navigation, 8 * MIB, 1000);
    ScriptResult probe = {0};
    bool ok = ready && frame_completion_oom_commit(
            &navigation, html, strlen(html), NULL)
        && navigation_test_complete_frame(
            &navigation, navigation.page.frames[0], 200, child_html,
            sizeof(child_html) - 1u)
        && navigation.page.frames[0]->runtime != NULL;
    ScriptRuntime *parent = ok ? navigation.page.runtime : NULL;
    /* Start the measurement just after a real collection so the dirty
       interval is independent of the bootstrap's last automatic GC. */
    if (ok) (void) script_runtime_collect_and_trim(parent);
    size_t clean_heap = ok ? script_runtime_heap_used(parent) : 0;
    ok = ok && script_runtime_evaluate_diagnostic(
        parent, garbage, "challenge-collect-test", &probe);
    size_t dirty_heap = ok ? script_runtime_heap_used(parent) : 0;
    /* Under a quarter of the Budget free, or plenty. */
    void *ballast = NULL;
    size_t free_bytes = budget_remaining(&budget);
    size_t leave = pressure ? budget.limit / 8u : budget.limit / 2u;
    if (ok && free_bytes > leave)
        ballast = budget_malloc(&budget, free_bytes - leave);
    ok = ok && dirty_heap > clean_heap + 256u * 1024u
        && (free_bytes <= leave || ballast != NULL)
        && navigation_advance_runtime(&navigation, 16, 4);
    size_t after_heap = ok ? script_runtime_heap_used(parent) : 0;
    ok = ok && script_runtime_evaluate_diagnostic(
        parent, "if(globalThis.got!=='done')throw Error('no message');",
        "challenge-collect-test", &probe);
    *freed_out = ok && dirty_heap > after_heap ? dirty_heap - after_heap : 0;
    if (!ok)
        fprintf(stderr, "challenge collect %s pressure=%d: clean=%zu "
                "dirty=%zu after=%zu error=\"%s\"\n", frame_url, pressure,
                clean_heap, dirty_heap, after_heap, probe.error);
    budget_free(&budget, ballast);
    return frame_oom_session_clean(&budget, &navigation, ready, installed)
        && ok;
}

static bool test_challenge_frame_collects_idle_parent(void)
{
    static const char platform[] =
        "https://challenges.cloudflare.com/cdn-cgi/challenge-platform/h/g/"
        "turnstile/f/av0/rch/x/0x4AAAA/light/fbE/new/normal?lang=auto";
    static const char ordinary[] = "https://frame-oom.test/child";
    size_t challenge = 0, unrelated = 0, roomy = 0;
    bool ok = challenge_frame_collect_case(platform, true, &challenge)
        && challenge_frame_collect_case(ordinary, true, &unrelated)
        && challenge_frame_collect_case(platform, false, &roomy);
    if (!ok || challenge < 256u * 1024u || unrelated > 64u * 1024u
        || roomy > 64u * 1024u) {
        fprintf(stderr, "challenge collect: ok=%d challenge=%zu "
                "ordinary=%zu roomy=%zu\n", ok, challenge, unrelated, roomy);
        return false;
    }
    return true;
}

static bool frame_completion_window_state_failure_keeps_page(unsigned failure)
{
    /* The parent realm runs out of heap while it records the completed
       frame: the WindowProxy lookup the bootstrap makes in that step is
       wrapped to exhaust the realm and then allocate. The pump used to fail
       the turn ("dynamic frame completion failed"); the frame is dropped and
       the page continues without JavaScript. */
    static const char html[] =
        "<!doctype html><title>Frame completion OOM</title><body><main>"
        "<h1>Survivor heading</h1><p>The page keeps painting although its "
        "realm ran out of memory recording a completed iframe.</p></main>"
        "<iframe id=victim src='https://frame-oom.test/a.html'></iframe>"
        "<script>" FRAME_OOM_EXHAUST_JS "</script></body>";
    /* After exhaust() the arenas may still hold a few free blocks, enough
       for the lookup itself; allocating until refused keeps the failure in
       this step however much is left. */
    static const char arm[] =
        "const frameWindow=globalThis.__tilefinchFrameWindow;"
        "__tilefinchTestBrowserPatch(globalThis,'__tilefinchFrameWindow',h=>{exhaust();"
        "const w=frameWindow(h);for(;;)globalThis.hoard={n:globalThis.hoard,w}});";
    static const char recover_arm[] =
        "const frameWindow=globalThis.__tilefinchFrameWindow;let failed=false;"
        "__tilefinchTestBrowserPatch(globalThis,'__tilefinchFrameWindow',"
        "h=>{if(!failed){failed=true;"
        "exhaust();globalThis.hoard=null;throw null}return frameWindow(h)});";
    static const char author_arm[] =
        "const frameWindow=globalThis.__tilefinchFrameWindow;let failed=false;"
        "__tilefinchTestBrowserPatch(globalThis,'__tilefinchFrameWindow',"
        "h=>{if(!failed){failed=true;"
        "throw null}return frameWindow(h)});";
    Budget budget;
    bool lexbor_installed = false;
    NavigationSession navigation = {0};
    bool ready = frame_oom_session_init(&budget, &navigation,
                                        &lexbor_installed);
    /* The page injects the failure by replacing __tilefinchFrameWindow
       through the test seam (__tilefinchTestBrowserPatch). */
    bool committed = ready && frame_completion_oom_commit(
        &navigation, html, sizeof(html) - 1u,
        failure == 2u ? author_arm : failure == 1u ? recover_arm : arm);
    bool completed = committed && navigation_test_complete_frame(
        &navigation, navigation.page.frames[0], 200,
        frame_completion_child_html,
        sizeof(frame_completion_child_html) - 1u);
    bool degraded = completed && (failure == 2u
        ? navigation.page.runtime != NULL && !navigation.page.script_memory_limited
            && frame_oom_layout_has_text(&navigation, "Survivor")
        : frame_oom_page_degraded(&navigation));
    bool dropped = completed && navigation.page.frame_count == 1u
        && navigation.frames_failed == 2u
        && navigation.frames_loaded == 0u
        && frame_oom_records_released(&navigation);
    bool idle = completed && navigation_advance_runtime(&navigation, 16, 4);
    bool next = degraded && dropped && idle
        && frame_oom_next_page_starts_frames(&navigation);
    bool ok = frame_oom_report("frame completion window OOM", &navigation,
                               completed, degraded, dropped, idle, next);
    bool clean = frame_oom_session_clean(&budget, &navigation, ready,
                                         lexbor_installed);
    return ok && clean;
}

static bool test_frame_completion_window_state_oom_keeps_page(void)
{
    return frame_completion_window_state_failure_keeps_page(0u);
}

static bool test_frame_completion_oom_cleanup_cannot_erase_failure(void)
{
    return frame_completion_window_state_failure_keeps_page(1u);
}

static bool test_frame_completion_author_error_keeps_realm(void)
{
    return frame_completion_window_state_failure_keeps_page(2u);
}

#if defined(TILEFINCH_FRAME_LITE)
/* frame_lite lazy_realm (prototype switch, internal/include/tilefinch/frame_lite.h):
   a child document with nothing that can run script or take a press
   commits without a realm and is still drawn; one with a script, or with a
   link, gets a realm as before; the parent's contentWindow.eval still
   works, and posting to the realm-less child is harmless. */
static bool frame_lite_complete_child(const char *child, size_t length,
                                      bool *skipped, bool *has_runtime,
                                      bool *presented, char *eval_result,
                                      size_t eval_result_size)
{
    static const char html[] =
        "<!doctype html><body><p id=out>parent</p>"
        "<iframe id=f src='https://frame-lite.test/child.html'></iframe>"
        "</body>";
    Budget budget;
    bool lexbor_installed = false;
    NavigationSession navigation = {0};
    bool ready = frame_oom_session_init(&budget, &navigation,
                                        &lexbor_installed);
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool committed = ready && navigation_commit_html(
        &navigation, generation, "https://frame-lite.test/", html,
        sizeof(html) - 1u, 480, NULL, NULL, true)
        && navigation.page.runtime != NULL
        && navigation.page.frame_count == 1u;
    bool completed = committed && navigation_test_complete_frame(
        &navigation, navigation.page.frames[0], 200, child, length);
    NavigationFrame *frame = completed ? navigation.page.frames[0] : NULL;
    *skipped = frame != NULL && frame->lite_realm_skipped;
    *has_runtime = frame != NULL && frame->runtime != NULL;
    /* The unit session has no parent layout box for the frame, so the
       snapshot is deferred (presentation_dirty) rather than built. */
    *presented = frame != NULL && frame->loaded
        && (frame->presentation != NULL || frame->presentation_dirty);
    ScriptResult probe = {0};
    bool evaluated = completed && script_runtime_evaluate_diagnostic(
        navigation.page.runtime,
        "const w=document.getElementById('f').contentWindow;"
        "w.postMessage('ping','*');"
        "document.getElementById('out').setAttribute('data-r',"
        "String(w.eval('6*7')));",
        "frame-lite-test", &probe);
    bool idle = evaluated && navigation_advance_runtime(&navigation, 16, 4);
    lxb_dom_node_t *out = idle ? test_find_id(
        lxb_dom_interface_node(navigation.page.document.html), "out")
        : NULL;
    size_t value_length = 0;
    const char *value = out == NULL ? NULL
        : document_attribute(out, "data-r", &value_length);
    snprintf(eval_result, eval_result_size, "%.*s",
             value == NULL ? 0 : (int) value_length,
             value == NULL ? "" : value);
    bool clean = frame_oom_session_clean(&budget, &navigation, ready,
                                         lexbor_installed);
    return completed && idle && clean;
}

static bool test_frame_lite_lazy_realm(void)
{
    static const char plain[] =
        "<!doctype html><body><p>Static child</p></body>";
    static const char scripted[] =
        "<!doctype html><body><script>window.x=1</script></body>";
    static const char linked[] =
        "<!doctype html><body><a href='/next'>Next</a></body>";
    TilefinchFrameLiteSwitches saved = *tilefinch_frame_lite();
    bool ok = true;
    for (int on = 0; on <= 1; on++) {
        tilefinch_frame_lite_set("lazy_realm", on ? "1" : "0");
        bool skipped = false, runtime = false, presented = false;
        char result[16];
        bool done = frame_lite_complete_child(
            plain, sizeof(plain) - 1u, &skipped, &runtime, &presented,
            result, sizeof(result));
        bool plain_ok = done && skipped == (on != 0)
            && runtime == (on == 0) && presented
            && strcmp(result, "42") == 0;
        if (!plain_ok)
            fprintf(stderr, "frame-lite plain on=%d done=%d skipped=%d "
                    "runtime=%d presented=%d eval=%s\n", on, done,
                    skipped, runtime, presented, result);
        done = frame_lite_complete_child(
            scripted, sizeof(scripted) - 1u, &skipped, &runtime,
            &presented, result, sizeof(result));
        bool scripted_ok = done && !skipped && runtime && presented;
        if (!scripted_ok)
            fprintf(stderr, "frame-lite scripted on=%d done=%d\n", on, done);
        done = frame_lite_complete_child(
            linked, sizeof(linked) - 1u, &skipped, &runtime, &presented,
            result, sizeof(result));
        bool linked_ok = done && !skipped && runtime && presented;
        if (!linked_ok)
            fprintf(stderr, "frame-lite linked on=%d done=%d\n", on, done);
        ok = ok && plain_ok && scripted_ok && linked_ok;
    }
    tilefinch_frame_lite_restore(&saved);
    return ok;
}
#endif

/* A display:none frame gets its layout (its script sees the 300x150
   viewport) but no pixels: nothing in the parent's image table. Once the
   parent shows it, the owner tick finds its box and draws it at the box's
   size, and the parent paints it. */
static bool test_hidden_frame_snapshot_drawn_when_shown(void)
{
    static const char html[] =
        "<!doctype html><body><p id=out>parent</p>"
        "<iframe id=f style='display:none;width:200px;height:100px;border:0'"
        " src='https://frame-hidden.test/child.html'></iframe></body>";
    static const char child[] =
        "<!doctype html><body style='margin:0;background:#0000ff'>"
        "<p>Child</p><img id=eager src='data:image/svg+xml,"
        "%3Csvg xmlns=%22http://www.w3.org/2000/svg%22 width=%222%22 "
        "height=%222%22/%3E'>"
        "<script>window.seen=innerWidth+':'+innerHeight</script></body>";
    Budget budget;
    bool lexbor_installed = false;
    NavigationSession navigation = {0};
    bool ready = frame_oom_session_init(&budget, &navigation,
                                        &lexbor_installed);
    if (ready)
        navigation_enable_external_resources(&navigation,
            4, 64 * 1024, 16 * 1024, 8, 256 * 1024, 64 * 1024, 128 * 1024,
            1000);
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool committed = ready && navigation_commit_html(
        &navigation, generation, "https://frame-hidden.test/", html,
        sizeof(html) - 1u, 480, NULL, NULL, true)
        && navigation.page.runtime != NULL
        && navigation.page.frame_count == 1u;
    if (committed) navigation.images = &navigation.page.images;
    bool completed = committed && navigation_test_complete_frame(
        &navigation, navigation.page.frames[0], 200, child,
        sizeof(child) - 1u);
    NavigationFrame *frame = completed ? navigation.page.frames[0] : NULL;
    int width = 0, height = 0;
    bool drawn_hidden = false;
    bool hidden = frame != NULL && frame->runtime != NULL
        && navigation_test_frame_presentation(frame, &width, &height,
                                              &drawn_hidden)
        && drawn_hidden && !frame->presentation_dirty
        && images_find_node(&navigation.page.images, frame->element) == NULL
        && layout_box_for_node(&navigation.page.layout, frame->element)
               == NULL;
    ScriptResult probe = {0};
    bool viewport = hidden && script_runtime_evaluate_diagnostic(
        frame->runtime, "globalThis.pocSummary=window.seen",
        "frame-hidden-viewport", &probe)
        && strcmp(probe.summary, "300:150") == 0;
    /* Another tick while hidden draws nothing. */
    bool still_hidden = viewport
        && navigation_advance_runtime(&navigation, 16, 4)
        && navigation_test_frame_presentation(frame, NULL, NULL,
                                              &drawn_hidden)
        && drawn_hidden && images_find_node(&navigation.page.images, frame->element) == NULL;
    bool eager = still_hidden && script_runtime_evaluate_diagnostic(
        frame->runtime,
        "globalThis.pocSummary=String(document.getElementById('eager').naturalWidth)",
        "frame-hidden-eager-image", &probe)
        && strcmp(probe.summary, "2") == 0;
    bool shown_script = eager && script_runtime_evaluate_diagnostic(
        navigation.page.runtime,
        "document.getElementById('f').style.display='block'",
        "frame-hidden-show", &probe);
    const ImageResource *image = NULL;
    for (int tick = 0; shown_script && image == NULL && tick < 6; tick++) {
        if (!navigation_advance_runtime(&navigation, 16, 4)) break;
        image = images_find_node(&navigation.page.images, frame->element);
    }
    bool drawn = image != NULL && image->pixels != NULL
        && navigation_test_frame_presentation(frame, &width, &height,
                                              &drawn_hidden)
        && !drawn_hidden && width == 200 && height == 100
        && image->width == 200 && image->height == 100
        && layout_box_for_node(&navigation.page.layout, frame->element)
               != NULL;
    /* The child's own pixels: its blue body, mid-frame. */
    const unsigned char *pixel = drawn
        ? image->pixels + ((size_t) 50 * 200u + 100u) * 4u : NULL;
    bool painted = pixel != NULL && pixel[2] > 200 && pixel[0] < 60
        && pixel[1] < 60;
    bool resized = painted && script_runtime_evaluate_diagnostic(
        frame->runtime, "globalThis.pocSummary=innerWidth+':'+innerHeight",
        "frame-shown-viewport", &probe)
        && strcmp(probe.summary, "200:100") == 0;
    if (!resized)
        fprintf(stderr, "hidden frame: committed=%d completed=%d hidden=%d "
                "viewport=%d still=%d eager=%d shown=%d drawn=%d painted=%d "
                "resized=%d summary=%s\n", committed, completed, hidden,
                viewport, still_hidden, eager, shown_script, drawn, painted,
                resized, probe.summary);
    bool clean = frame_oom_session_clean(&budget, &navigation, ready,
                                         lexbor_installed);
    return resized && clean;
}

static bool test_frame_load_event_oom_retires_realm(void)
{
    /* A load listener that runs the top realm out of heap retires it at
       once, as at discovery; the loaded frame keeps its snapshot. */
    static const char html[] =
        "<!doctype html><title>Frame load OOM</title><body><main>"
        "<h1>Survivor heading</h1><p>The page keeps painting although a "
        "frame load listener ran its realm out of memory.</p></main>"
        "<iframe id=victim src='https://frame-oom.test/a.html'></iframe></body>";
    Budget budget;
    bool lexbor_installed = false;
    NavigationSession navigation = {0};
    bool ready = frame_oom_session_init(&budget, &navigation,
                                        &lexbor_installed);
    bool committed = ready && frame_completion_oom_commit(
        &navigation, html, sizeof(html) - 1u,
        FRAME_OOM_EXHAUST_JS "globalThis.pocSummary='';"
        "document.getElementById('victim').addEventListener('load',"
        "()=>exhaust())");
    bool completed = committed && navigation_test_complete_frame(
        &navigation, navigation.page.frames[0], 200,
        frame_completion_child_html,
        sizeof(frame_completion_child_html) - 1u);
    const NavigationFrame *frame = navigation.page.frames[0];
    bool degraded = completed && frame_oom_page_degraded(&navigation);
    bool kept = completed && navigation.frames_loaded == 1u
        && frame->loaded && !frame->retired && frame->runtime == NULL
        && navigation.page.message_count == 0u
        && navigation.page.script_stop.reason == NAVIGATION_SCRIPT_STOP_MEMORY
        && navigation.page.script_stop.heap_limit_kib != 0u;
    bool idle = completed && navigation_advance_runtime(&navigation, 16, 4);
    bool next = degraded && kept && idle
        && frame_oom_next_page_starts_frames(&navigation);
    bool ok = frame_oom_report("frame load OOM", &navigation, completed,
                               degraded, kept, idle, next);
    bool clean = frame_oom_session_clean(&budget, &navigation, ready,
                                         lexbor_installed);
    return ok && clean;
}

/* A child realm that runs out of memory stops on its own: the page realm
   keeps running, the frame keeps its document, and the child's heap goes
   back to the page Budget at once. `budget_bound` gives both realms a heap
   limit above what the 16 MiB Budget can back, so the child is refused by
   the shared Budget (as login.live.com's fingerprint frame was on the PSP)
   rather than by its own limit. `in_timer` runs the child out in a timer
   (the runtime pump) instead of its load listener (frame completion). */
static bool frame_realm_oom_stops_only_child(bool budget_bound, bool in_timer)
{
    static const char html[] =
        "<!doctype html><title>Child OOM</title><body><main>"
        "<h1>Survivor heading</h1><p>The page and its realm go on although "
        "a third-party frame ran its own realm out of memory.</p></main>"
        "<iframe id=victim src='https://frame-oom-child.test/a.html'></iframe>"
        "<script>globalThis.ticks=0;setInterval(()=>ticks++,10)</script>"
        "</body>";
    /* Hoard 64 KiB buffers until refused, then ask for 1 MiB: refused
       too, with room left for the error, as a canvas encode is. The hoard
       stays reachable, so only stopping the realm returns it. */
#define CHILD_OOM_JS \
    "globalThis.hoard=null;const fill=()=>{let h=null;try{for(;;)" \
    "h={b:new ArrayBuffer(65536),n:h}}catch(e){}globalThis.hoard=h;" \
    "new ArrayBuffer(1<<20)};"
    static const char child_load[] =
        "<!doctype html><body><p>Child document</p><script>" CHILD_OOM_JS
        "addEventListener('load',fill)</script></body>";
    static const char child_timer[] =
        "<!doctype html><body><p>Child document</p><script>" CHILD_OOM_JS
        "setTimeout(fill,0)</script></body>";
#undef CHILD_OOM_JS
    const char *child = in_timer ? child_timer : child_load;
    size_t child_length = in_timer ? sizeof(child_timer) - 1u
                                   : sizeof(child_load) - 1u;
    Budget budget;
    bool lexbor_installed = false;
    NavigationSession navigation = {0};
    bool ready = frame_oom_session_init(&budget, &navigation,
                                        &lexbor_installed);
    if (ready && budget_bound) navigation_enable_scripts(&navigation,
                                                         24 * MIB, 1000);
    bool committed = ready && frame_completion_oom_commit(
        &navigation, html, sizeof(html) - 1u, NULL);
    bool completed = committed && navigation_test_complete_frame(
        &navigation, navigation.page.frames[0], 200, child, child_length);
    bool advanced = completed;
    for (unsigned tick = 0; advanced && tick < 4; tick++)
        advanced = navigation_advance_runtime(&navigation, 16, 4);
    const NavigationFrame *frame = navigation.page.frames[0];
    bool stopped = advanced && frame->loaded && !frame->retired
        && frame->runtime == NULL && frame->realm_memory_stopped
        && frame->document.html != NULL
        && navigation.frames_memory_stopped == 1u
        && strcmp(frame->script_result.summary,
                  "JavaScript stopped at its memory limit") == 0;
    /* The page realm still runs its timers. When the Budget refused the
       child, the page takes back memory the child held: 2 MiB, more than
       the Budget had left at that refusal. */
    ScriptResult probe = {0};
    bool alive = advanced && navigation.page.runtime != NULL
        && !navigation.page.script_memory_limited
        && navigation.page.script_stop.reason == 0
        && frame_oom_layout_has_text(&navigation, "Survivor")
        && script_runtime_evaluate_diagnostic(
               navigation.page.runtime,
               budget_bound
                   ? "if(!(ticks>0))throw Error('page timers stopped');"
                     "globalThis.kept=new Uint8Array(2<<20);kept[1]=1;"
                   : "if(!(ticks>0))throw Error('page timers stopped');"
                     "globalThis.kept=new Uint8Array(64<<10);kept[1]=1;",
               "frame-oom-test", &probe)
        && navigation_advance_runtime(&navigation, 16, 4)
        && navigation.page.runtime != NULL;
    if (!stopped || !alive)
        fprintf(stderr,
                "child realm OOM budget=%d timer=%d: completed=%d "
                "advanced=%d stopped=%d alive=%d frame-runtime=%p "
                "loaded=%d retired=%d memory-stopped=%zu summary=\"%s\" "
                "frame-error=\"%.120s\" page-summary=\"%s\" probe=\"%.120s\" "
                "last=\"%.160s\"\n",
                budget_bound, in_timer, completed, advanced, stopped, alive,
                (void *) frame->runtime, frame->loaded, frame->retired,
                navigation.frames_memory_stopped,
                frame->script_result.summary, frame->script_result.error,
                navigation.page.script_result.summary, probe.error,
                navigation.last_error);
    bool clean = frame_oom_session_clean(&budget, &navigation, ready,
                                         lexbor_installed);
    return stopped && alive && clean;
}

static bool test_child_realm_oom_stops_only_child(void)
{
    bool own_limit_load = frame_realm_oom_stops_only_child(false, false);
    bool own_limit_timer = frame_realm_oom_stops_only_child(false, true);
    bool budget_load = frame_realm_oom_stops_only_child(true, false);
    bool budget_timer = frame_realm_oom_stops_only_child(true, true);
    return own_limit_load && own_limit_timer && budget_load && budget_timer;
}

/* A child that catches its refusal and leaves room keeps its realm. */
static bool test_child_realm_caught_refusal_keeps_realm(void)
{
    static const char html[] =
        "<!doctype html><body><p>Survivor</p>"
        "<iframe id=victim src='https://frame-oom-child.test/a.html'></iframe>"
        "</body>";
    static const char child[] =
        "<!doctype html><body><script>globalThis.caught=0;"
        "addEventListener('load',()=>{try{new ArrayBuffer(64<<20)}"
        "catch(e){caught++}})</script></body>";
    Budget budget;
    bool lexbor_installed = false;
    NavigationSession navigation = {0};
    bool ready = frame_oom_session_init(&budget, &navigation,
                                        &lexbor_installed);
    /* Room for the 2 MiB the memory rule keeps a realm with. */
    if (ready) navigation_enable_scripts(&navigation, 8 * MIB, 1000);
    bool committed = ready && frame_completion_oom_commit(
        &navigation, html, sizeof(html) - 1u, NULL);
    bool completed = committed && navigation_test_complete_frame(
        &navigation, navigation.page.frames[0], 200,
        child, sizeof(child) - 1u)
        && navigation_advance_runtime(&navigation, 16, 4);
    const NavigationFrame *frame = navigation.page.frames[0];
    ScriptResult probe = {0};
    bool kept = completed && frame->runtime != NULL
        && !frame->realm_memory_stopped
        && navigation.frames_memory_stopped == 0u
        && script_runtime_evaluate_diagnostic(
               frame->runtime, "if(caught!==1)throw Error('not caught')",
               "frame-oom-test", &probe);
    if (!kept)
        fprintf(stderr, "child caught refusal: completed=%d runtime=%p "
                "stopped=%zu probe=\"%.120s\"\n", completed,
                (void *) frame->runtime, navigation.frames_memory_stopped,
                probe.error);
    bool clean = frame_oom_session_clean(&budget, &navigation, ready,
                                         lexbor_installed);
    return kept && clean;
}

/* The memory rule (docs/engineering/SCRIPT_MEMORY.md, "Exhaustion"): after
   a refused allocation the realm is judged at the next task boundary by the
   heap it can still obtain once collected, never by how the refusal reached
   the page. Each fixture runs one `act` on one surface:
   - a timer;
   - a promise reaction (a rejection);
   - an async function (a rejection);
   - a click listener (reported as an uncaught listener error);
   - the page's own try/catch (nothing reported);
   - a timer after a load-time script threw an unrelated TypeError.
   The page also schedules a later timer that records it ran. */
typedef enum {
    MEMORY_SURFACE_TIMER,
    MEMORY_SURFACE_REACTION,
    MEMORY_SURFACE_ASYNC,
    MEMORY_SURFACE_LISTENER,
    MEMORY_SURFACE_CAUGHT,
    MEMORY_SURFACE_AFTER_ERROR,
    MEMORY_SURFACE_COUNT
} MemorySurface;

static const char *const memory_surface_names[MEMORY_SURFACE_COUNT] = {
    "timer", "reaction", "async", "listener", "caught", "after-error"
};

/* Hoards 64 KiB buffers it keeps reachable until the heap refuses. */
#define MEMORY_ACT_HOARD \
    "globalThis.hoard=null;for(;;)hoard={b:new ArrayBuffer(65536),n:hoard}"
/* One request far past the heap limit; nothing else is held. */
#define MEMORY_ACT_OVERSIZED "globalThis.big=new ArrayBuffer(64<<20)"
/* Fills the heap with garbage it drops when the heap refuses. */
#define MEMORY_ACT_TRANSIENT \
    "let held=null;for(;;)held={b:new ArrayBuffer(65536),n:held}"

typedef struct {
    bool ran;       /* committed, and every turn and the click succeeded */
    bool stopped;   /* realm stopped for memory, with its summary */
    bool layout;    /* the server-rendered text is still laid out */
    bool later;     /* the realm is alive and its later timer ran */
} MemoryRuleOutcome;

static bool memory_rule_run(MemorySurface surface, const char *act,
                            unsigned pad_kib, size_t heap_limit,
                            MemoryRuleOutcome *outcome)
{
    static const char *const schedules[MEMORY_SURFACE_COUNT] = {
        "setTimeout(act,1)",
        "setTimeout(()=>Promise.resolve().then(act),1)",
        "setTimeout(async()=>{await null;act()},1)",
        "document.getElementById('go').addEventListener('click',act)",
        "setTimeout(()=>{try{act()}catch(error){}},1)",
        "setTimeout(act,1)"
    };
    *outcome = (MemoryRuleOutcome) {0};
    char html[2048];
    int length = snprintf(html, sizeof(html),
        "<!doctype html><title>Memory rule</title><body><main><h1>"
        "Survivor heading</h1><p>This server-rendered paragraph stays "
        "readable whatever the page's scripts do with their heap.</p>"
        "</main><button id=go>Go</button>%s"
        "<script>globalThis.pad=new ArrayBuffer(%u*1024)</script>"
        "<script>globalThis.later=0;const act=()=>{%s};%s;"
        "setTimeout(()=>{globalThis.later=1},40)</script></body>",
        surface == MEMORY_SURFACE_AFTER_ERROR
            ? "<script>window[window.missingQueueName]('start')</script>"
            : "",
        pad_kib, act, schedules[surface]);
    if (length <= 0 || (size_t) length >= sizeof(html)) return false;
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = lexbor_installed
        && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_enable_scripts(&navigation, heap_limit, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 64 * 1024, 32 * 1024, 1000);
        /* The limit is the limit (a heap_limit above the 16 MiB Budget is
           refused by the Budget instead). */
        navigation_set_fixed_script_memory_limits(&navigation, true);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool ok = ready && navigation_commit_html(
        &navigation, generation, "https://memory-rule.test/", html,
        (size_t) length, 480, NULL, NULL, true)
        && navigation.page.runtime != NULL;
    if (ok && surface == MEMORY_SURFACE_LISTENER)
        ok = navigation_dispatch_event(&navigation, "#go", "click");
    for (unsigned turn = 0; ok && turn < 6u
         && navigation.page.runtime != NULL; turn++)
        ok = navigation_advance_runtime(&navigation, 16, 4);
    outcome->ran = ok;
    outcome->stopped = ok && navigation.page.runtime == NULL
        && navigation.page.script_memory_limited
        && navigation.page.script_stop.reason == NAVIGATION_SCRIPT_STOP_MEMORY
        && strcmp(navigation.page.script_result.summary,
                  "JavaScript stopped at its memory limit") == 0;
    outcome->layout = ok && frame_oom_layout_has_text(&navigation, "Survivor");
    ScriptResult probe = {0};
    outcome->later = ok && navigation.page.runtime != NULL
        && !navigation.page.script_memory_limited
        && script_runtime_evaluate_diagnostic(
               navigation.page.runtime,
               "if(globalThis.later!==1)throw Error('later timer missing')",
               "memory-rule-test", &probe);
    if (!ok)
        fprintf(stderr, "memory rule %s: run failed runtime=%p "
                "summary=\"%s\" error=\"%.120s\" last=\"%.160s\"\n",
                memory_surface_names[surface],
                (void *) navigation.page.runtime,
                navigation.page.script_result.summary,
                navigation.page.script_result.error, navigation.last_error);
    if (ready) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return clean;
}

static bool memory_rule_report(const char *name, MemorySurface surface,
                               unsigned pad_kib, bool clean, bool ok,
                               const MemoryRuleOutcome *outcome)
{
    if (!clean || !ok)
        fprintf(stderr, "memory rule %s surface=%s pad=%uK: clean=%d ran=%d "
                "stopped=%d layout=%d later=%d\n", name,
                memory_surface_names[surface], pad_kib, clean, outcome->ran,
                outcome->stopped, outcome->layout, outcome->later);
    return clean && ok;
}

/* A page that fills its heap with what it keeps is stopped with its layout
   kept, on every surface. (Before the rule only the timer and the earlier-
   error timer stopped; the others kept a full realm running.) */
static bool test_memory_rule_hoard_stops_on_every_surface(void)
{
    bool all_ok = true;
    for (int surface = 0; surface < MEMORY_SURFACE_COUNT; surface++) {
        MemoryRuleOutcome outcome;
        bool clean = memory_rule_run((MemorySurface) surface,
                                     MEMORY_ACT_HOARD, 0, 8 * MIB, &outcome);
        all_ok &= memory_rule_report(
            "hoard", (MemorySurface) surface, 0, clean,
            outcome.ran && outcome.stopped && outcome.layout, &outcome);
    }
    return all_ok;
}

/* One request past the limit, refused with the heap otherwise free, keeps
   the realm on every surface, and a later timer still runs. (Before, the
   timer surfaces stopped it.) */
static bool test_memory_rule_oversized_request_kept_on_every_surface(void)
{
    bool all_ok = true;
    for (int surface = 0; surface < MEMORY_SURFACE_COUNT; surface++) {
        MemoryRuleOutcome outcome;
        bool clean = memory_rule_run((MemorySurface) surface,
                                     MEMORY_ACT_OVERSIZED, 0, 8 * MIB,
                                     &outcome);
        all_ok &= memory_rule_report(
            "oversized", (MemorySurface) surface, 0, clean,
            outcome.ran && !outcome.stopped && outcome.layout
                && outcome.later, &outcome);
    }
    return all_ok;
}

/* A transient peak: the page fills the heap with garbage, is refused and
   drops it. Collected at the boundary the heap is free again, so the realm
   is kept on every surface. (Before, the timer surfaces stopped it.) */
static bool test_memory_rule_transient_peak_kept(void)
{
    bool all_ok = true;
    for (int surface = 0; surface < MEMORY_SURFACE_COUNT; surface++) {
        MemoryRuleOutcome outcome;
        bool clean = memory_rule_run((MemorySurface) surface,
                                     MEMORY_ACT_TRANSIENT, 0, 8 * MIB,
                                     &outcome);
        all_ok &= memory_rule_report(
            "transient", (MemorySurface) surface, 0, clean,
            outcome.ran && !outcome.stopped && outcome.layout
                && outcome.later, &outcome);
    }
    return all_ok;
}

/* Which operation first meets the limit moves with every byte of heap in
   front of it. The hoarding timer here catches its refusal and then asks
   for 16 KiB more: whether that fits depends on the few KiB the hoard left,
   so before the rule the realm was kept at most paddings (the catch fit)
   and stopped at the rest (it threw). Padding the heap from 0 to 64 KiB in
   1 KiB steps now gives one outcome: stopped, layout kept. */
static bool test_memory_rule_padding_invariant(void)
{
    static const char act[] =
        "globalThis.hoard=null;try{for(;;)hoard={b:new ArrayBuffer(65536),"
        "n:hoard}}catch(error){globalThis.note=new ArrayBuffer(16384)}";
    bool all_ok = true;
    unsigned stopped = 0, kept = 0;
    for (unsigned pad = 0; pad <= 64u; pad++) {
        MemoryRuleOutcome outcome;
        bool clean = memory_rule_run(MEMORY_SURFACE_TIMER, act, pad, 8 * MIB,
                                     &outcome);
        if (outcome.stopped) stopped++;
        else kept++;
        all_ok &= memory_rule_report(
            "padding", MEMORY_SURFACE_TIMER, pad, clean,
            outcome.ran && outcome.stopped && outcome.layout, &outcome);
    }
    if (!all_ok)
        fprintf(stderr, "memory rule padding: stopped=%u kept=%u\n",
                stopped, kept);
    return all_ok;
}

/* A heap limit (24 MiB) above what the 16 MiB page Budget can back: the
   Budget refuses first. The hoard is stopped and the oversized request (a
   15 MiB buffer, under the limit, past the Budget's free memory) is kept,
   on every surface, as for the realm's own limit. (Before, a Budget refusal
   was never a heap rejection: every one of these realms kept running.) */
static bool test_memory_rule_budget_refusal_as_heap_refusal(void)
{
    bool all_ok = true;
    for (int surface = 0; surface < MEMORY_SURFACE_COUNT; surface++) {
        MemoryRuleOutcome outcome;
        bool clean = memory_rule_run((MemorySurface) surface,
                                     MEMORY_ACT_HOARD, 0, 24 * MIB, &outcome);
        all_ok &= memory_rule_report(
            "budget hoard", (MemorySurface) surface, 0, clean,
            outcome.ran && outcome.stopped && outcome.layout, &outcome);
        clean = memory_rule_run((MemorySurface) surface,
                                "globalThis.big=new ArrayBuffer(15<<20)", 0,
                                24 * MIB, &outcome);
        all_ok &= memory_rule_report(
            "budget oversized", (MemorySurface) surface, 0, clean,
            outcome.ran && !outcome.stopped && outcome.layout
                && outcome.later, &outcome);
    }
    return all_ok;
}

/* A realm kept twice with under twice the stop headroom (4 MiB) left is
   stopped at the third such refusal: it is living at its limit. A 5 MiB
   heap leaves about 3 MiB after the bootstrap, short of that, when an
   oversized request is refused; an 8 MiB heap leaves about 6 MiB and keeps
   the realm through any number. (A 6 MiB heap sat within about 80 KB of
   the 4 MiB line, so the bootstrap's own size decided the case.) Each refusal is one click on a listener that asks for 64 MiB.
   (Before, a listener's refusal never stopped a realm.) */
static bool memory_guard_case(size_t heap_limit, unsigned *stopped_at)
{
    static const char html[] =
        "<!doctype html><title>Memory guard</title><body><main><h1>"
        "Survivor heading</h1><p>This paragraph stays when the realm is "
        "stopped at its third refusal near its limit.</p></main>"
        "<button id=go>Go</button><script>globalThis.clicks=0;"
        "document.getElementById('go').addEventListener('click',()=>{"
        "clicks++;globalThis.big=new ArrayBuffer(64<<20)})</script></body>";
    *stopped_at = 0;
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = lexbor_installed
        && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_enable_scripts(&navigation, heap_limit, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 64 * 1024, 32 * 1024, 1000);
        navigation_set_fixed_script_memory_limits(&navigation, true);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool ok = ready && navigation_commit_html(
        &navigation, generation, "https://memory-guard.test/", html,
        sizeof(html) - 1u, 480, NULL, NULL, true);
    for (unsigned click = 1; ok && click <= 5u && *stopped_at == 0; click++) {
        ok = navigation_dispatch_event(&navigation, "#go", "click")
            && navigation_advance_runtime(&navigation, 16, 4);
        if (ok && navigation.page.runtime == NULL) *stopped_at = click;
    }
    ok = ok && frame_oom_layout_has_text(&navigation, "Survivor")
        && (*stopped_at == 0
            || (navigation.page.script_memory_limited
                && navigation.page.script_stop.reason
                       == NAVIGATION_SCRIPT_STOP_MEMORY));
    if (ready) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_memory_rule_third_low_keep_stops(void)
{
    unsigned tight = 0, roomy = 0;
    bool tight_ok = memory_guard_case(5 * MIB, &tight);
    bool roomy_ok = memory_guard_case(8 * MIB, &roomy);
    bool ok = tight_ok && roomy_ok && tight == 3u && roomy == 0u;
    if (!ok)
        fprintf(stderr, "memory guard: 5 MiB ok=%d stopped at click %u, "
                "8 MiB ok=%d stopped at click %u\n", tight_ok, tight,
                roomy_ok, roomy);
    return ok;
}

static size_t memory_rule_count_reclaim(void *opaque, size_t needed)
{
    size_t *calls = opaque;
    if (needed != 0) (*calls)++;
    return 0;
}

/* A realm with very little space under its hard ceiling cannot be kept by
   reclaiming optional caches, even when there's plenty of page Budget. */
static bool test_memory_rule_hard_ceiling_does_not_reclaim(void)
{
    static const char html[] =
        "<!doctype html><body><p>Survivor</p><script>setTimeout(()=>{"
        "try{new ArrayBuffer(64<<20)}catch(error){}},1)</script></body>";
    Budget budget;
    budget_init(&budget, 16u * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_enable_scripts(&navigation, 3u * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 64 * 1024, 32 * 1024, 1000);
        navigation_set_fixed_script_memory_limits(&navigation, true);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool ok = ready && navigation_commit_html(
        &navigation, generation, "https://memory-ceiling.test/", html,
        sizeof(html) - 1u, 480, NULL, NULL, true)
        && navigation.page.runtime != NULL;
    size_t calls = 0;
    budget_set_reclaim_hook(&budget, memory_rule_count_reclaim, &calls);
    ok = ok && navigation_advance_runtime(&navigation, 16, 4)
        && navigation.page.runtime == NULL
        && navigation.page.script_stop.reason == NAVIGATION_SCRIPT_STOP_MEMORY
        && frame_oom_layout_has_text(&navigation, "Survivor")
        && calls == 0;
    if (!ok)
        fprintf(stderr, "memory ceiling: reclaim calls=%zu stop reason=%u\n",
                calls, (unsigned) navigation.page.script_stop.reason);
    budget_set_reclaim_hook(&budget, NULL, NULL);
    return frame_oom_session_clean(&budget, &navigation, ready, installed)
        && ok;
}

#undef MEMORY_ACT_HOARD
#undef MEMORY_ACT_OVERSIZED
#undef MEMORY_ACT_TRANSIENT

/* A script that page code inserts takes the response of a matching
   <link rel=preload as=script> instead of fetching it again (HTML "consume
   a preloaded resource"): same URL, request mode and credentials mode, and
   either no consumer integrity or the preload's own. Each entry serves one
   consumer. */
static bool offer_test_preload(NavigationSession *navigation, Budget *budget,
                               const char *url, TilefinchRequestMode mode,
                               const char *integrity, const char *source)
{
    size_t length = strlen(source);
    unsigned char *data = budget_malloc(budget, length + 1u);
    if (data == NULL) return false;
    memcpy(data, source, length + 1u);
    BrowserSharedBody *body = browser_shared_body_take(budget, data, length);
    if (body == NULL) {
        budget_free(budget, data);
        return false;
    }
    bool offered = script_runtime_offer_preloaded_script(
        navigation->page.runtime, url, mode,
        mode == TILEFINCH_REQUEST_MODE_CORS
            ? TILEFINCH_CREDENTIALS_SAME_ORIGIN
            : TILEFINCH_CREDENTIALS_INCLUDE,
        integrity, body, length, url, "text/javascript", 0);
    browser_shared_body_release(body);
    return offered;
}

static bool test_dynamic_script_consumes_preload(void)
{
    static const char html[] =
        "<!doctype html><body><p>Preload</p>"
        "<script>globalThis.ran=[];globalThis.failed=[]</script></body>";
    static const char d_integrity[] =
        "sha256-WcThaqTDY2isW1P4rD/FulAmCLxOlIP1wJfvv2NsQCw=";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = lexbor_installed && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_enable_scripts(&navigation, 3 * MIB, 1000);
        navigation_enable_document_scripts(&navigation, 16, 64 * 1024,
                                           32 * 1024, 1000);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool committed = ready && navigation_commit_html(
        &navigation, generation, "https://preload.test/", html,
        sizeof(html) - 1u, 480, NULL, NULL, true)
        && navigation.page.runtime != NULL;
    bool offered = committed
        && offer_test_preload(&navigation, &budget,
                              "https://preload.test/a.js",
                              TILEFINCH_REQUEST_MODE_CORS, NULL,
                              "ran.push('a')")
        /* One entry per key. */
        && !offer_test_preload(&navigation, &budget,
                               "https://preload.test/a.js",
                               TILEFINCH_REQUEST_MODE_CORS, NULL,
                               "ran.push('a2')")
        && offer_test_preload(&navigation, &budget,
                              "https://preload.test/b.js",
                              TILEFINCH_REQUEST_MODE_CORS, NULL,
                              "ran.push('b')")
        && offer_test_preload(&navigation, &budget,
                              "https://preload.test/c.js",
                              TILEFINCH_REQUEST_MODE_CORS, d_integrity,
                              "ran.push('c')")
        && offer_test_preload(&navigation, &budget,
                              "https://preload.test/d.js",
                              TILEFINCH_REQUEST_MODE_CORS, d_integrity,
                              "ran.push('d')");
    /* a: consumed by the CORS consumer; the second a.js consumer finds the
       entry gone. b: a no-cors consumer is another key. c: the body fails
       the preload's own integrity, so Fetch made the preload's response a
       network error (HTML "consume a preloaded resource" then hands that
       to the consumer): a consumer with other integrity leaves the entry
       and fetches for itself, and a consumer without integrity takes the
       network error and fires error, so c.js never runs. d: the same
       integrity takes it and the body passes that check. */
    ScriptResult probe = {0};
    bool inserted = offered && script_runtime_evaluate_diagnostic(
        navigation.page.runtime,
        "const add=(src,cors,integrity)=>{const s=document.createElement("
        "'script');s.src=src;if(cors)s.crossOrigin='anonymous';"
        "if(integrity)s.integrity=integrity;s.onerror=()=>failed.push(src);"
        "document.head.appendChild(s)};"
        "add('/a.js',true);add('/b.js',false);"
        "add('/c.js',true,'sha256-AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=');"
        "add('/c.js',true);"
        "add('/d.js',true,'sha256-WcThaqTDY2isW1P4rD/FulAmCLxOlIP1wJfvv2NsQCw=');"
        "add('/a.js',true);",
        "preload-test", &probe);
    bool advanced = inserted;
    for (unsigned tick = 0; advanced && tick < 4; tick++)
        advanced = navigation_advance_runtime(&navigation, 16, 4);
    ScriptResult check = {0};
    bool consumed = advanced
        && navigation.page.script_result.dynamic_scripts_preload_hits == 2u
        && navigation.page.script_result
               .dynamic_scripts_integrity_rejected == 1u
        && script_runtime_evaluate_diagnostic(
               navigation.page.runtime,
               "if(ran.slice().sort().join()!=='a,d'"
               "||!failed.includes('/c.js'))"
               "throw Error('ran '+ran.join()+' failed '+failed.join())",
               "preload-test", &check);
    if (!consumed && advanced && check.error[0] == '\0')
        (void) script_runtime_evaluate_diagnostic(
            navigation.page.runtime,
            "throw Error('ran '+ran.join()+' failed '+failed.join())",
            "preload-test", &check);
    if (!consumed)
        fprintf(stderr,
                "preload reuse: committed=%d offered=%d inserted=%d "
                "advanced=%d hits=%zu started=%zu completed=%zu quota=%zu "
                "integrity=%zu probe=\"%.120s\" check=\"%.160s\" last=\"%.160s\"\n",
                committed, offered, inserted, advanced,
                navigation.page.script_result.dynamic_scripts_preload_hits,
                navigation.page.script_result.dynamic_scripts_started,
                navigation.page.script_result.dynamic_scripts_completed,
                navigation.page.script_result.dynamic_scripts_quota_rejected,
                navigation.page.script_result
                    .dynamic_scripts_integrity_rejected,
                probe.error, check.error, navigation.last_error);
    if (ready) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0;
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return consumed && clean;
}

/* A committed page for the map-of-preloaded-resources tests below; with
   deterministic, the realm's clock moves only by navigation_advance_runtime
   elapsed time. */
static bool preload_map_page(Budget *budget, NavigationSession *navigation,
                             bool *lexbor_installed, bool deterministic)
{
    static const char html[] =
        "<!doctype html><body><p>Preload</p>"
        "<script>globalThis.ran=[];globalThis.failed=[]</script></body>";
    budget_init(budget, 16 * MIB);
    *lexbor_installed = budget_install_lexbor(budget);
    bool ready = *lexbor_installed && navigation_init(navigation, budget, 4);
    if (!ready) return false;
    navigation_enable_scripts(navigation, 3 * MIB, 1000);
    navigation_enable_document_scripts(navigation, 16, 64 * 1024,
                                       32 * 1024, 1000);
    if (deterministic) script_runtime_configure_deterministic_replay(true, 42);
    uint64_t generation = navigation_begin(navigation);
    bool committed = navigation_commit_html(
        navigation, generation, "https://preload.test/", html,
        sizeof(html) - 1u, 480, NULL, NULL, true)
        && navigation->page.runtime != NULL;
    if (deterministic) script_runtime_configure_deterministic_replay(false, 1);
    return committed;
}

static bool preload_map_page_done(Budget *budget,
                                  NavigationSession *navigation,
                                  bool lexbor_installed, bool ready)
{
    if (ready) navigation_destroy(navigation);
    bool clean = budget->current == 0
        && budget_active_allocations(budget, NULL) == 0;
    if (lexbor_installed) clean = budget_uninstall_lexbor(budget) && clean;
    return clean;
}

/* A producer can still own the offered bytes. Admission can only rely on
   the last reference, and the parser takes that reference out of the map. */
static bool test_preload_last_owner(void)
{
    NavigationSession navigation = {0};
    Budget budget;
    bool installed;
    bool ready = preload_map_page(&budget, &navigation, &installed, false);
    ScriptRuntime *runtime = navigation.page.runtime;
    const char *url = "https://preload.test/held.js";
    size_t baseline = script_runtime_admission_reclaimable(runtime, false);
    unsigned char *data = ready ? budget_calloc(&budget, 4097, 1) : NULL;
    BrowserSharedBody *body = data ? browser_shared_body_take(&budget, data, 4096) : NULL;
    if (!body) budget_free(&budget, data);
    bool offered = body && script_runtime_offer_preloaded_script(
        runtime, url, TILEFINCH_REQUEST_MODE_CORS,
        TILEFINCH_CREDENTIALS_SAME_ORIGIN, NULL, body, 4096, url,
        "text/javascript", 0);
    size_t shared = script_runtime_admission_reclaimable(runtime, false);
    browser_shared_body_release(body);
    size_t owned = script_runtime_admission_reclaimable(runtime, false);
    ScriptPreloadedResponse response = {0};
    bool taken = offered && script_runtime_consume_preloaded_script(
        runtime, url, TILEFINCH_REQUEST_MODE_CORS,
        TILEFINCH_CREDENTIALS_SAME_ORIGIN, NULL, 0, 0, &response);
    bool ok = taken && shared == baseline && owned == baseline + 4096
        && response.body == body && response.length == 4096
        && script_runtime_admission_reclaimable(runtime, false) == baseline
        && script_runtime_release_preloaded_scripts(runtime, 1) == 0;
    script_runtime_preloaded_response_release(runtime, &response);
    return preload_map_page_done(&budget, &navigation, installed, ready) && ok;
}

/* Inserts a CORS dynamic script for url, then advances until it settled. */
static bool preload_map_insert(NavigationSession *navigation, const char *url)
{
    char source[256];
    snprintf(source, sizeof(source),
             "{const s=document.createElement('script');s.src='%s';"
             "s.crossOrigin='anonymous';s.onerror=()=>failed.push('%s');"
             "document.head.appendChild(s)}", url, url);
    ScriptResult probe = {0};
    bool inserted = script_runtime_evaluate_diagnostic(
        navigation->page.runtime, source, "preload-test", &probe);
    for (unsigned tick = 0; inserted && tick < 4; tick++)
        inserted = navigation_advance_runtime(navigation, 16, 4);
    return inserted;
}

/* Memory pressure releases unconsumed entries (the realm's growth hook and
   the engine's reclaim hook both call this); a later consumer then fetches
   the URL itself. */
static bool test_preload_map_releases_under_pressure(void)
{
    Budget budget;
    bool lexbor_installed = false;
    NavigationSession navigation = {0};
    bool ready = preload_map_page(&budget, &navigation, &lexbor_installed,
                                  false);
    static const char source[] = "ran.push('a')";
    bool offered = ready
        && offer_test_preload(&navigation, &budget,
                              "https://preload.test/a.js",
                              TILEFINCH_REQUEST_MODE_CORS, NULL, source);
    size_t freed = offered ? script_runtime_release_preloaded_scripts(
        navigation.page.runtime, 1) : 0;
    const ScriptResult *result = &navigation.page.script_result;
    bool released = offered
        && freed == sizeof(source) - 1u
        && script_runtime_release_preloaded_scripts(
               navigation.page.runtime, SIZE_MAX) == 0
        && preload_map_insert(&navigation, "/a.js")
        && result->dynamic_scripts_preload_hits == 0u
        && result->preloaded_scripts_released == 1u
        && result->preloaded_scripts_released_bytes == sizeof(source) - 1u;
    if (!released)
        fprintf(stderr, "preload pressure: ready=%d offered=%d freed=%zu "
                "hits=%zu released=%zu\n", ready, offered, freed,
                result->dynamic_scripts_preload_hits,
                result->preloaded_scripts_released);
    bool clean = preload_map_page_done(&budget, &navigation,
                                       lexbor_installed, ready);
    return released && clean;
}

/* An entry no script consumed is released SCRIPT_PRELOADED_SCRIPT_UNUSED_MS
   (Chromium's kUnusedPreloadTimeout, 3 s) after the load event, and kept
   until then. */
static bool test_preload_map_releases_unused_after_load(void)
{
    Budget budget;
    bool lexbor_installed = false;
    NavigationSession navigation = {0};
    bool ready = preload_map_page(&budget, &navigation, &lexbor_installed,
                                  true);
    bool offered = ready
        && offer_test_preload(&navigation, &budget,
                              "https://preload.test/a.js",
                              TILEFINCH_REQUEST_MODE_CORS, NULL,
                              "ran.push('a')")
        && offer_test_preload(&navigation, &budget,
                              "https://preload.test/b.js",
                              TILEFINCH_REQUEST_MODE_CORS, NULL,
                              "ran.push('b')");
    const ScriptResult *result = &navigation.page.script_result;
    bool kept = offered;
    for (unsigned tick = 0; kept && tick < 29; tick++)
        kept = navigation_advance_runtime(&navigation, 100, 4);
    /* 2.9 s after load: both kept; a consumes its entry. */
    kept = kept && result->preloaded_scripts_released == 0u
        && preload_map_insert(&navigation, "/a.js")
        && result->dynamic_scripts_preload_hits == 1u;
    bool released = kept;
    for (unsigned tick = 0; released && tick < 2; tick++)
        released = navigation_advance_runtime(&navigation, 100, 4);
    released = released && result->preloaded_scripts_released == 1u
        && preload_map_insert(&navigation, "/b.js")
        && result->dynamic_scripts_preload_hits == 1u;
    if (!released)
        fprintf(stderr, "preload unused: ready=%d offered=%d kept=%d "
                "hits=%zu released=%zu dcl=%d\n", ready, offered, kept,
                result->dynamic_scripts_preload_hits,
                result->preloaded_scripts_released,
                result->dom_content_loaded_dispatched);
    bool clean = preload_map_page_done(&budget, &navigation,
                                       lexbor_installed, ready);
    return released && clean;
}

/* The map holds at most SCRIPT_PRELOADED_SCRIPT_BYTE_LIMIT bytes of
   bodies: an offer past it is refused, a small one still fits, and the
   refused size fits again once the large entry goes. */
static bool test_preload_map_byte_bound(void)
{
    Budget budget;
    bool lexbor_installed = false;
    NavigationSession navigation = {0};
    bool ready = preload_map_page(&budget, &navigation, &lexbor_installed,
                                  false);
    size_t length = SCRIPT_PRELOADED_SCRIPT_BYTE_LIMIT / 2u + 1024u;
    char *source = ready ? malloc(length + 1u) : NULL;
    if (source != NULL) {
        static const char head[] = "ran.push('big');//";
        memcpy(source, head, sizeof(head) - 1u);
        memset(source + sizeof(head) - 1u, 'x', length - sizeof(head) + 1u);
        source[length] = '\0';
    }
    const ScriptResult *result = &navigation.page.script_result;
    bool first = source != NULL
        && offer_test_preload(&navigation, &budget,
                              "https://preload.test/a.js",
                              TILEFINCH_REQUEST_MODE_CORS, NULL, source);
    bool bounded = first
        && !offer_test_preload(&navigation, &budget,
                               "https://preload.test/b.js",
                               TILEFINCH_REQUEST_MODE_CORS, NULL, source)
        && offer_test_preload(&navigation, &budget,
                              "https://preload.test/c.js",
                              TILEFINCH_REQUEST_MODE_CORS, NULL,
                              "ran.push('c')")
        /* The page's result copies the realm's counters on an advance. */
        && preload_map_insert(&navigation, "/c.js")
        && result->dynamic_scripts_preload_hits == 1u
        && result->preloaded_scripts_released == 1u
        && result->preloaded_scripts_released_bytes == length
        /* Room again once a's entry goes. */
        && script_runtime_release_preloaded_scripts(
               navigation.page.runtime, SIZE_MAX) == length
        && offer_test_preload(&navigation, &budget,
                              "https://preload.test/b.js",
                              TILEFINCH_REQUEST_MODE_CORS, NULL, source);
    if (!bounded)
        fprintf(stderr, "preload bound: ready=%d first=%d hits=%zu "
                "released=%zu bytes=%zu\n", ready, first,
                result->dynamic_scripts_preload_hits,
                result->preloaded_scripts_released,
                result->preloaded_scripts_released_bytes);
    free(source);
    bool clean = preload_map_page_done(&budget, &navigation,
                                       lexbor_installed, ready);
    return bounded && clean;
}

static bool test_frame_completion_error_event_oom_retires_realm(void)
{
    /* The frame gets no response, and the load listener the
       completion dispatches runs the top realm out of heap. The listener is
       armed only after commit: discovery already dispatched one load. */
    static const char html[] =
        "<!doctype html><title>Frame failure OOM</title><body><main>"
        "<h1>Survivor heading</h1><p>The page keeps painting although a "
        "frame load listener ran its realm out of memory.</p></main>"
        "<iframe id=victim src='https://frame-oom.test/a.html'></iframe>"
        "<script>" FRAME_OOM_EXHAUST_JS "globalThis.armed=false;"
        "document.getElementById('victim').addEventListener('load',"
        "()=>{if(globalThis.armed)exhaust()})</script></body>";
    Budget budget;
    bool lexbor_installed = false;
    NavigationSession navigation = {0};
    bool ready = frame_oom_session_init(&budget, &navigation,
                                        &lexbor_installed);
    bool committed = ready && frame_completion_oom_commit(
        &navigation, html, sizeof(html) - 1u, "globalThis.armed=true");
    bool completed = committed && navigation_test_complete_frame(
        &navigation, navigation.page.frames[0], 0,
        frame_completion_child_html,
        sizeof(frame_completion_child_html) - 1u);
    bool degraded = completed && frame_oom_page_degraded(&navigation);
    bool dropped = completed && navigation.frames_failed == 2u
        && navigation.frames_loaded == 0u
        && frame_oom_records_released(&navigation);
    bool idle = completed && navigation_advance_runtime(&navigation, 16, 4);
    bool next = degraded && dropped && idle
        && frame_oom_next_page_starts_frames(&navigation);
    bool ok = frame_oom_report("frame completion error OOM", &navigation,
                               completed, degraded, dropped, idle, next);
    bool clean = frame_oom_session_clean(&budget, &navigation, ready,
                                         lexbor_installed);
    return ok && clean;
}

/* A frame event whose relayout memory refuses. The relayout lays the page
   out again as static and retires every realm, including the parent realm
   the event was addressed to; the event wrapper then read that freed
   realm's heap-rejection counter. Error: the listener's own mutation
   requests the relayout, so the read followed the dispatch. Load: the
   journal pending when the frame's snapshot is published makes that
   publication relayout the refused one, so the wrapper got the frame's
   stale parent pointer before dispatching anything. The budget is clamped
   at the relayout's first checkpoint, as in the mutation-pressure test; no
   synthetic fault is used. Fails under the sanitize preset without the
   liveness check. */
typedef struct {
    NavigationSession *navigation;
    bool armed;
    bool clamped;
} FrameRelayoutClamp;

static bool frame_relayout_clamp_checkpoint(void *context, const char *phase,
                                            size_t work)
{
    FrameRelayoutClamp *clamp = context;
    if (clamp->armed && work == 1u
        && strcmp(phase, "page-scroll-servable") == 0) {
        clamp->navigation->budget->limit =
            clamp->navigation->budget->current;
        clamp->armed = false;
        clamp->clamped = true;
    }
    return true;
}

static size_t frame_event_relayout_html(char *html, size_t capacity)
{
    size_t length = (size_t) snprintf(html, capacity,
        "<!doctype html><title>Frame event relayout</title>"
        "<style>p{margin:0;height:24px}</style><body><main>"
        "<h1>Survivor heading</h1>");
    for (size_t i = 0; i < 400; i++) {
        int n = snprintf(html + length, capacity - length,
                         "<p>Retained frame-event row %zu</p>", i);
        if (n < 0 || (size_t) n >= capacity - length) return 0;
        length += (size_t) n;
    }
    int n = snprintf(html + length, capacity - length,
        "</main><iframe id=victim src='https://frame-oom.test/a.html'>"
        "</iframe><script>globalThis.armed=false;"
        "document.getElementById('victim').addEventListener('load',"
        "()=>{if(globalThis.armed)document.body.style.fontSize='18px'})"
        "</script></body>");
    if (n < 0 || (size_t) n >= capacity - length) return 0;
    return length + (size_t) n;
}

static bool test_frame_event_static_relayout_case(bool load_event)
{
    char html[32768];
    size_t length = frame_event_relayout_html(html, sizeof(html));
    if (length == 0) return false;
    Budget budget;
    bool lexbor_installed = false;
    NavigationSession navigation = {0};
    bool ready = frame_oom_session_init(&budget, &navigation,
                                        &lexbor_installed);
    if (ready) navigation.relayout_preview_threshold_us = UINT64_MAX;
    bool committed = ready && frame_completion_oom_commit(
        &navigation, html, length, load_event
            ? "document.body.style.fontSize='18px'"
            : "globalThis.armed=true");
    size_t original_limit = budget.limit;
    FrameRelayoutClamp clamp = { &navigation, true, false };
    TilefinchPlatformServices services = {
        .context = &clamp, .cooperate = frame_relayout_clamp_checkpoint };
    bool completed = false;
    if (committed) {
        /* Publish frame snapshots into the page's own image table, as an
           engine-owned page does (the commit above had no shell images). */
        navigation.images = &navigation.page.images;
        layout_reuse_cache_destroy(navigation.page.layout_reuse);
        navigation.page.layout_reuse = NULL;
        tilefinch_platform_set_services(&services);
        completed = navigation_test_complete_frame(
            &navigation, navigation.page.frames[0],
            load_event ? 200 : 0, frame_completion_child_html,
            sizeof(frame_completion_child_html) - 1u);
        tilefinch_platform_set_services(NULL);
    }
    budget.limit = original_limit;
    const NavigationFrame *frame = navigation.page.frames[0];
    bool degraded = completed && clamp.clamped
        && frame_oom_page_degraded(&navigation)
        && navigation.performance.mutation_layout_script_retirements == 1u
        && navigation.last_error[0] == '\0';
    bool settled = completed && (load_event
        ? navigation.frames_loaded == 1u && frame->loaded && !frame->retired
          && frame->runtime == NULL && frame->presentation != NULL
          && navigation.page.message_count == 0u
        : navigation.frames_failed == 2u && navigation.frames_loaded == 0u
          && frame_oom_records_released(&navigation));
    bool idle = completed && navigation_advance_runtime(&navigation, 16, 4);
    bool next = degraded && settled && idle
        && frame_oom_next_page_starts_frames(&navigation);
    bool ok = frame_oom_report(load_event ? "frame load static relayout"
                                          : "frame error static relayout",
                               &navigation, completed, degraded, settled,
                               idle, next);
    if (!ok) fprintf(stderr, "frame-event-relayout clamped=%d "
                     "retirements=%zu retries=%zu\n", clamp.clamped,
                     navigation.performance.mutation_layout_script_retirements,
                     navigation.performance.mutation_layout_pressure_retries);
    bool clean = frame_oom_session_clean(&budget, &navigation, ready,
                                         lexbor_installed);
    return ok && clean;
}

static bool test_frame_event_static_relayout_keeps_page(void)
{
    return test_frame_event_static_relayout_case(false)
        && test_frame_event_static_relayout_case(true);
}

/* The same refusal from the history scroll reflection at the start of a
   runtime turn: its relayout keeps the page as static with every realm
   stopped. The turn then advanced the absent realm and failed ("JavaScript
   scheduler tick failed"); it is an idle tick like any other turn of a page
   whose realm was retired. */
static bool test_scroll_reflection_static_relayout_keeps_page(void)
{
    char html[32768];
    size_t length = frame_event_relayout_html(html, sizeof(html));
    if (length == 0) return false;
    Budget budget;
    bool lexbor_installed = false;
    NavigationSession navigation = {0};
    bool ready = frame_oom_session_init(&budget, &navigation,
                                        &lexbor_installed);
    if (ready) navigation.relayout_preview_threshold_us = UINT64_MAX;
    bool committed = ready && frame_completion_oom_commit(
        &navigation, html, length, "document.body.style.fontSize='18px'")
        && navigation_current(&navigation) != NULL;
    size_t original_limit = budget.limit;
    FrameRelayoutClamp clamp = { &navigation, true, false };
    TilefinchPlatformServices services = {
        .context = &clamp, .cooperate = frame_relayout_clamp_checkpoint };
    bool advanced = false;
    if (committed) {
        layout_reuse_cache_destroy(navigation.page.layout_reuse);
        navigation.page.layout_reuse = NULL;
        navigation.committed_scroll_reflection_pending = true;
        tilefinch_platform_set_services(&services);
        advanced = navigation_advance_runtime(&navigation, 16, 4);
        tilefinch_platform_set_services(NULL);
    }
    budget.limit = original_limit;
    bool degraded = advanced && clamp.clamped
        && frame_oom_page_degraded(&navigation)
        && navigation.performance.mutation_layout_script_retirements == 1u
        && navigation.last_error[0] == '\0';
    bool idle = advanced && navigation_advance_runtime(&navigation, 16, 4);
    bool next = degraded && idle
        && frame_oom_next_page_starts_frames(&navigation);
    bool ok = frame_oom_report("scroll reflection static relayout",
                               &navigation, committed, degraded, advanced,
                               idle, next);
    if (!ok) fprintf(stderr, "scroll-reflection-relayout clamped=%d "
                     "retirements=%zu\n", clamp.clamped,
                     navigation.performance.mutation_layout_script_retirements);
    bool clean = frame_oom_session_clean(&budget, &navigation, ready,
                                         lexbor_installed);
    return ok && clean;
}

static bool test_authored_oom_text_does_not_trigger_static_recovery(void)
{
    static const char html[] =
        "<!doctype html><style>body.staged{display:none}</style><body>"
        "<main><h1>Ordinary authored state</h1><p>"
        "This page has enough text to resemble a readable shell, but an "
        "author-thrown error string is not proof that the heap allocator "
        "actually rejected work and must not retire a healthy realm."
        "</p></main><script>setTimeout(()=>{"
        "document.body.className='staged';"
        "setTimeout(()=>{throw new Error('author says out of memory')},1)"
        "},1)</script></body>";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = lexbor_installed
        && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_enable_scripts(&navigation, 3 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 64 * 1024, 32 * 1024, 1000);
        /* Exercises exhaustion itself: keep the configured heap fixed. */
        navigation_set_fixed_script_memory_limits(&navigation, true);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool committed = ready && navigation_commit_html(
        &navigation, generation, "https://authored-error.test/", html,
        sizeof(html) - 1u, 480, NULL, NULL, true);
    bool advanced = committed
        && navigation_advance_runtime(&navigation, 2, 4)
        && navigation_advance_runtime(&navigation, 2, 4);
    bool ok = advanced && navigation.page.runtime != NULL
        && !navigation.page.stylesheet.static_custom_element_fallback
        && navigation.page.layout.count == 0
        && strstr(navigation.page.script_result.error,
                  "author says out of memory") != NULL;
    if (ready) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool late_oom_static_relayout_refusal_case(bool refuse_retry)
{
    static const char html[] =
        "<!doctype html><style>body.staged{display:none}main{color:#123456}"
        "</style><body><main><h1>Transactional static fallback</h1><p>"
        "This complete server document remains owned when the first static "
        "fallback layout allocation is deliberately refused after a late "
        "JavaScript heap exhaustion and an abandoned image source mutation."
        "</p><img id=swap src='/before.png'></main><script>setTimeout(()=>{"
        "document.body.className='staged';"
        "document.getElementById('swap').src='/after.png';"
        "setTimeout(()=>{globalThis.retained=[];for(let i=0;i<64;i++)"
        "retained.push(new ArrayBuffer(128*1024))},1)},1)</script></body>";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = lexbor_installed
        && navigation_init(&navigation, &budget, 4);
    if (ready) {
        /* Leave bootstrap headroom; exhaustion must happen in the later
           author timer, not before the refusal seam is armed. */
        navigation_enable_scripts(&navigation, 3 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 64 * 1024, 32 * 1024, 1000);
        /* Exercises exhaustion itself: keep the configured heap fixed. */
        navigation_set_fixed_script_memory_limits(&navigation, true);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool committed = ready && navigation_commit_html(
        &navigation, generation, "https://late-oom-refusal.test/", html,
        sizeof(html) - 1u, 480, NULL, NULL, true);
    bool staged = committed
        && navigation_advance_runtime(&navigation, 2, 4)
        && navigation.page.layout.count == 0;
    size_t injected_before = budget.injected_failure_count;
    /* Refuse precisely at the transactional static-layout boundary. Realm
       teardown and diagnostics may legitimately change their allocation
       order without weakening the rollback invariant under test. */
    if (staged) navigation_test_refuse_next_static_fallback_layout();
    navigation.canvas_paint_damage_pending = staged;
    bool retired = staged
        && navigation_advance_runtime(&navigation, 2, 4);
    size_t injected_after = budget.injected_failure_count;
    bool retained_after_refusal = retired
        && injected_after == injected_before + 1u
        && navigation.page.loaded
        && navigation.page.runtime == NULL
        && navigation.page.stylesheet.count != 0
        && navigation.page.stylesheet.static_custom_element_fallback
        && navigation.page.layout.count == 0
        && navigation.canvas_paint_damage_pending;
    budget_clear_failure_injection(&budget);
    if (refuse_retry) navigation_test_refuse_next_static_fallback_layout();
    bool scheduled = retained_after_refusal && navigation_background_resources_pending(&navigation);
    NavigationBackgroundWorkOutcome outcome = navigation_run_background_resources(&navigation);
    bool recovered = scheduled && navigation.page.loaded && !navigation.page.static_layout_retry_pending
        && (refuse_retry
            ? outcome == NAVIGATION_BACKGROUND_WORK_SOFT_REFUSAL
                && navigation.page.layout.count == 0 && navigation.canvas_paint_damage_pending
                && budget.injected_failure_count == injected_after + 1
            : outcome == NAVIGATION_BACKGROUND_WORK_SUCCESS
                && navigation.page.layout.count != 0 && !navigation.canvas_paint_damage_pending);
    if (refuse_retry && recovered) {
        /* A transient refusal may still recover by explicit relayout, but
           a permanently cramped page must not spin on the idle worker. */
        size_t builds = navigation.incremental_relayouts;
        (void) navigation_run_background_resources(&navigation);
        recovered = navigation.incremental_relayouts == builds && navigation.page.layout.count == 0
            && navigation_relayout(&navigation) && navigation.page.layout.count != 0;
    }
    if (!(committed && staged && retired && retained_after_refusal
          && recovered)) {
        fprintf(stderr,
                "late OOM refusal committed=%d staged=%d retired=%d "
                "retained=%d recovered=%d injected=%zu/%zu loaded=%d "
                "runtime=%p rules=%zu commands=%zu error=\"%s\"\n",
                committed, staged, retired, retained_after_refusal, recovered,
                injected_before, injected_after, navigation.page.loaded,
                (void *) navigation.page.runtime,
                navigation.page.stylesheet.count,
                navigation.page.layout.count, navigation.last_error);
    }
    if (ready) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return committed && staged && retired && retained_after_refusal
        && recovered && clean;
}

static bool test_late_oom_static_relayout_refusal_is_transactional(void)
{
    return late_oom_static_relayout_refusal_case(false)
        && late_oom_static_relayout_refusal_case(true);
}

static bool test_candidate_cancel_preserves_late_incumbent_dom(void)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    budget_install_lexbor(&budget);
    NavigationSession navigation;
    bool ready = navigation_init(&navigation, &budget, 4)
        && prior_page(&navigation) && replay_begin();
    if (!ready) return false;
    navigation_set_stream_delivery(
        &navigation, 0, UINT64_C(0x31415926), 17, 0, 0, 0);
    size_t history_before = navigation.history_count;
    uint64_t generation = navigation_begin(&navigation);
    NavigationLoad *load = navigation_load_begin_url(
        &navigation, generation, "https://stream.test/document", 4096,
        1000, 480, NULL, NULL, true);
    NavigationLoadQuota quota = {
        .fetch = {1, 17, 100000},
        .maximum_finalize_work_units = 100000,
        .maximum_finalize_time_us = 1000000
    };
    bool ok = load != NULL && mutate_incumbent_dom(&navigation);
    NavigationLoadMetrics metrics = {0};
    for (size_t i = 0; ok && i < 64; i++) {
        (void) navigation_load_pump(load, &quota);
        if (navigation_load_metrics(load, &metrics)
            && metrics.stream.bytes_received != 0) break;
    }
    ok = ok && metrics.stream.bytes_received != 0;
    navigation_load_cancel(load, "candidate owner isolation probe");
    const char *body_text = document_body_text(&navigation.page.document);
    ok = ok
        && navigation_load_status(load) == NAVIGATION_LOAD_CANCELLED
        && navigation.page.loaded
        && strcmp(navigation.page.document.title, "Prior") == 0
        && body_text != NULL
        && strstr(body_text, "incumbent mutation survives") != NULL
        && navigation.history_count == history_before
        && incumbent_is_renderable(&navigation);
    navigation_load_destroy(load);
    fetch_trace_end();

    static const char failing_candidate[] =
        "<!doctype html><title>failing candidate</title><body>discard me";
    DocumentParser parser;
    PocDocument unexpectedly_finished = {0};
    bool parser_began = document_parser_begin(&parser, &budget)
        && document_parser_feed(&parser, failing_candidate,
                                sizeof(failing_candidate) - 1)
        && mutate_incumbent_dom(&navigation);
    budget_inject_failure_after(&budget, 0);
    bool parser_failed = parser_began
        && !document_parser_finish(&parser, &unexpectedly_finished);
    budget_clear_failure_injection(&budget);
    document_parser_abort(&parser);
    document_destroy(&unexpectedly_finished);
    body_text = document_body_text(&navigation.page.document);
    ok = ok && parser_failed && body_text != NULL
        && strstr(body_text, "incumbent mutation survives") != NULL
        && incumbent_is_renderable(&navigation);
    navigation_destroy(&navigation);
    return ok && budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget.active_allocation_owner == BUDGET_ALLOCATION_OWNER_NONE
        && budget_categories_reconcile(&budget);
}

typedef struct {
    size_t freeze_calls;
    size_t outcome_calls;
    size_t success_calls;
    size_t failure_calls;
    bool return_frozen;
    bool saw_failure_overlay;
} LowMemoryReplacementProbe;

static bool low_memory_freeze(
    void *opaque, const NavigationSession *incumbent)
{
    LowMemoryReplacementProbe *probe = opaque;
    probe->freeze_calls++;
    return incumbent != NULL && incumbent->page.loaded
        && probe->return_frozen;
}

static void low_memory_outcome(
    void *opaque, const NavigationSession *navigation, bool success)
{
    LowMemoryReplacementProbe *probe = opaque;
    probe->outcome_calls++;
    if (success) probe->success_calls++;
    else probe->failure_calls++;
    probe->saw_failure_overlay = !success && navigation != NULL
        && navigation->replacement_failure_overlay_active;
}

static bool low_memory_reject_candidate(
    void *opaque, NavigationSession *candidate)
{
    (void) opaque;
    return candidate != NULL && candidate->page.loaded && false;
}

static void low_memory_finalize_candidate(void *opaque)
{
    size_t *calls = opaque;
    if (calls != NULL) (*calls)++;
}

static bool pump_until_ready(
    NavigationLoad *load, const NavigationLoadQuota *quota)
{
    for (size_t i = 0; load != NULL && i < 256
         && navigation_load_status(load) == NAVIGATION_LOAD_PENDING; i++) {
        (void) navigation_load_pump(load, quota);
    }
    return load != NULL
        && navigation_load_status(load) == NAVIGATION_LOAD_READY_TO_FINISH;
}

static bool test_streaming_dynamic_stylesheets_are_not_adopted(void)
{
    static const unsigned char one_css[] = "#probe{color:#123456}";
    static const unsigned char two_css[] = "#probe{display:flex}";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    BrowserSession browser = {0};
    NavigationSession navigation = {0};
    bool browser_ready = lexbor_installed
        && browser_session_init(&browser, &budget, 64 * 1024);
    bool navigation_ready = browser_ready
        && put_stylesheet_cache(
            &browser, "https://style-stream.test/document",
            "https://style-stream.test/one.css",
            one_css, sizeof(one_css) - 1)
        && put_stylesheet_cache(
            &browser, "https://style-stream.test/document",
            "https://style-stream.test/two.css",
            two_css, sizeof(two_css) - 1)
        && navigation_init(&navigation, &budget, 4);
    if (navigation_ready) {
        navigation_attach_browser_session(&navigation, &browser);
        /* This fixture combines the full standards bootstrap, a mutating
           inline script, and two stylesheet event checkpoints.  Preserve a
           small test-only reserve so it remains a stylesheet-ordering test. */
        navigation_enable_scripts(
            &navigation, 2 * MIB + 192u * 1024u, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 32 * 1024, 16 * 1024, 1000);
        navigation_enable_external_resources(
            &navigation, 4, 64 * 1024, 16 * 1024,
            1, 16 * 1024, 16 * 1024, 64 * 1024, 1000);
    }
    bool replay_ready = navigation_ready
        && dynamic_style_stream_replay_begin();
    uint64_t generation = replay_ready ? navigation_begin(&navigation) : 0;
    NavigationLoad *load = replay_ready ? navigation_load_begin_url(
        &navigation, generation, "https://style-stream.test/document",
        4096, 1000, 480, NULL, NULL, true) : NULL;
    NavigationLoadQuota quota = {
        .fetch = {1, 23, 100000},
        .maximum_parser_body_bytes = 11,
        .maximum_parser_time_us = 100000,
        .maximum_finalize_work_units = 100000,
        .maximum_finalize_time_us = 1000000
    };
    bool ok = replay_ready && pump_until_ready(load, &quota)
        && finish_bounded(load, &quota)
        && navigation_load_status(load) == NAVIGATION_LOAD_SUCCEEDED
        && strcmp(navigation.page.script_result.summary,
                  "stream-style:ready") == 0
        && navigation.page.external_stylesheets.loaded == 2
        && navigation.page.external_stylesheets.cache_hits == 2
        && navigation.page.stylesheet_event_count == 2
        && navigation.page.script_result.events_dispatched >= 4;
    if (!ok) {
        fprintf(stderr,
                "dynamic style stream replay=%d load=%p status=%d "
                "summary=\"%s\" css=%zu/%zu records=%zu dispatched=%zu "
                "error=\"%s\" script=\"%s\"\n",
                replay_ready, (void *) load,
                load == NULL ? -1 : (int) navigation_load_status(load),
                navigation.page.script_result.summary,
                navigation.page.external_stylesheets.loaded,
                navigation.page.external_stylesheets.cache_hits,
                navigation.page.stylesheet_event_count,
                navigation.page.script_result.events_dispatched,
                navigation.last_error,
                navigation.page.script_result.error);
    }
    navigation_load_destroy(load);
    if (replay_ready) fetch_trace_end();
    if (navigation_ready) navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static uint32_t append_order_text_color(const LayoutDocument *layout,
                                        const char *text)
{
    size_t length = strlen(text);
    for (size_t i = 0; layout != NULL && i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (command->type == DRAW_TEXT && command->text_length == length
            && memcmp(command->text, text, length) == 0) return command->color;
    }
    return UINT32_MAX;
}

static uint64_t append_order_layout_digest(const LayoutDocument *layout)
{
    uint64_t hash = UINT64_C(1469598103934665603);
    for (size_t i = 0; layout != NULL && i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        int64_t fields[] = {
            command->type, command->x, command->y, command->width,
            command->height, (int64_t) command->color
        };
        const unsigned char *bytes = (const unsigned char *) fields;
        for (size_t b = 0; b < sizeof(fields); b++)
            hash = (hash ^ bytes[b]) * UINT64_C(1099511628211);
    }
    return hash;
}

static bool append_order_mutate(NavigationSession *navigation,
                                const char *script, const char *label)
{
    ScriptResult result = {0};
    bool ok = script_runtime_evaluate_diagnostic(
            navigation->page.runtime, script, label, &result)
        && script_runtime_consume_relayout(navigation->page.runtime)
        && navigation_relayout(navigation);
    for (size_t i = 0; ok && i < 4; i++)
        ok = navigation_advance_runtime(navigation, 16, 8);
    if (!ok) fprintf(stderr, "%s: error=%s nav=%s\n", label, result.error,
                     navigation->last_error);
    return ok;
}

/* A forced whole-sheet rebuild of the same DOM must draw exactly what the
   in-place insertion drew. */
static bool append_order_matches_rebuild(NavigationSession *navigation,
                                         const char *label)
{
    uint64_t appended = append_order_layout_digest(&navigation->page.layout);
    size_t full = navigation->performance.full_relayouts;
    navigation->style_rebuild_required = true;
    bool ok = navigation_relayout(navigation)
        && navigation->performance.full_relayouts == full + 1
        && append_order_layout_digest(&navigation->page.layout) == appended;
    if (!ok) fprintf(stderr, "%s: rebuild differs from in-place insertion\n",
                     label);
    return ok;
}

typedef struct {
    Budget *budget;
    void *optional;
    unsigned calls;
} RelayoutReclaimProbe;

static void relayout_reclaim_probe(void *opaque, bool for_navigation)
{
    if (for_navigation) return;
    RelayoutReclaimProbe *probe=opaque;
    probe->calls++;
    budget_free(probe->budget,probe->optional);
    probe->optional=NULL;
}

static bool test_full_relayout_reclaims_owner_caches(void)
{
    static const char html[]="<!doctype html><style>body{margin:0}"
        "p{height:1000px}</style><a href=/next>Keep</a><p>Readable</p>";
    Budget budget;
    budget_init(&budget,16*MIB);
    bool installed=budget_install_lexbor(&budget);
    NavigationSession navigation={0};
    bool ready=installed && navigation_init(&navigation,&budget,4);
    bool ok=ready && navigation_commit_html(&navigation,navigation_begin(&navigation),
        "https://relayout-cache.test/",html,sizeof(html)-1,480,NULL,NULL,true);
    RelayoutReclaimProbe probe={.budget=&budget};
    uint64_t before=ok?append_order_layout_digest(&navigation.page.layout):0;
    size_t limit=budget.limit;
    if(ok) {
        navigation.reclaim_optional=relayout_reclaim_probe;
        navigation.reclaim_optional_opaque=&probe;
        navigation_set_scroll(&navigation,100);
        /* A roomy rebuild must preserve warm accelerators. */
        navigation.style_rebuild_required=true;
        ok=navigation_relayout(&navigation) && probe.calls==0;
        probe.optional=budget_malloc(&budget,MIB);
        ok=ok && probe.optional!=NULL;
        budget.limit=budget.current+64u*1024u;
        navigation.style_rebuild_required=true;
        ok=ok && navigation_relayout(&navigation) && probe.calls==1
            && probe.optional==NULL && navigation.page.loaded
            && navigation_current(&navigation)->scroll_y==100
            && append_order_layout_digest(&navigation.page.layout)==before;
    }
    budget.limit=limit;
    budget_free(&budget,probe.optional);
    navigation_destroy(&navigation);
    if(!ok) fprintf(stderr,"owner cache reclaim calls=%u failed\n",probe.calls);
    return ok && budget.current==0;
}

static bool test_overflow_preserves_admitted_stylesheet(void)
{
    char html[32768];
    int used = snprintf(html, sizeof(html), "<!doctype html><style>"
        "p{color:#112233}</style><p>Outside</p><div id=ha></div><div id=hb></div>");
    for (unsigned i = 0; i < SCRIPT_MUTATION_JOURNAL_LIMIT + 32; i++)
        used += snprintf(html + used, sizeof(html) - (size_t) used,
                         "<div class=row>Row%u</div>", i);
    used += snprintf(html + used, sizeof(html) - (size_t) used,
        "<script>globalThis.a=new CSSStyleSheet();"
        "a.replaceSync('.sample{color:#446688}');"
        "globalThis.ra=document.getElementById('ha').attachShadow({mode:'open'});"
        "globalThis.rb=document.getElementById('hb').attachShadow({mode:'open'});"
        "ra.innerHTML='<span class=sample>InsideA</span>';"
        "rb.innerHTML='<span class=sample>InsideB</span>';"
        "ra.adoptedStyleSheets=[a];</script>");
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_enable_scripts(&navigation, 4 * MIB, 1000);
        navigation_enable_document_scripts(&navigation, 4, 32 * 1024, 16 * 1024, 1000);
        navigation_enable_external_resources(&navigation,
            16, 64 * 1024, 16 * 1024, 16, 64 * 1024, 64 * 1024, 256 * 1024, 1000);
    }
    bool ok = ready && used > 0 && (size_t) used < sizeof(html)
        && navigation_commit_html(&navigation, navigation_begin(&navigation),
            "https://retained-scope.test/", html, (size_t) used, 480, NULL, NULL, true);
    size_t full = navigation.performance.full_relayouts;
    ScriptResult result = {0};
    ok = ok && script_runtime_evaluate_diagnostic(navigation.page.runtime,
        "document.querySelectorAll('.row').forEach((p,i)=>p.setAttribute('data-n',String(i)));"
        "ra.adoptedStyleSheets=[];rb.adoptedStyleSheets=[a]",
        "<overflow-scope-transfer>", &result)
        && script_runtime_consume_relayout(navigation.page.runtime);
    size_t limit = budget.limit;
    /* Enough for the required small layout, less than the independent
       stylesheet reparse reserve. Keeping CSS must not depend on a reparse. */
    budget.limit = budget.current + 1536u * 1024u;
    ok = ok && navigation_relayout(&navigation)
        && navigation.performance.mutation_journal_overflows != 0
        && navigation.performance.full_relayouts == full
        && navigation.page.external_stylesheets.skipped_pressure == 0
        && append_order_text_color(&navigation.page.layout, "Outside") == 0x112233
        && append_order_text_color(&navigation.page.layout, "InsideB") == 0x446688
        && append_order_text_color(&navigation.page.layout, "InsideA") != 0x446688;
    budget.limit = limit;
    ok = ok && append_order_matches_rebuild(&navigation, "overflow scope transfer");
    full = navigation.performance.full_relayouts;
    ok = ok && append_order_mutate(&navigation,
        "document.querySelectorAll('.row').forEach((p,i)=>p.setAttribute('data-x',String(i)));"
        "a.replaceSync('.sample{color:#778899}')", "<overflow-source-edit>")
        && navigation.performance.full_relayouts == full + 1
        && append_order_text_color(&navigation.page.layout, "InsideB") == 0x778899;
    full = navigation.performance.full_relayouts;
    ok = ok && append_order_mutate(&navigation,
        "document.querySelectorAll('.row').forEach((p,i)=>p.setAttribute('data-y',String(i)));"
        "document.querySelector('style').setAttribute('nonce','changed')",
        "<overflow-policy-edit>")
        && navigation.performance.full_relayouts == full + 1;
    if (!ok) fprintf(stderr, "overflow preserved sheet: full=%zu/%zu skipped=%zu %s\n",
        navigation.performance.full_relayouts, full,
        navigation.page.external_stylesheets.skipped_pressure, navigation.last_error);
    if (ready) navigation_destroy(&navigation);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_adopted_sources_insert_between_existing(void)
{
    static const char html[] =
        "<!doctype html><p id=probe>Ordered</p><script>"
        "globalThis.a=new CSSStyleSheet();a.replaceSync('#probe{color:#112233}');"
        "globalThis.c=new CSSStyleSheet();c.replaceSync('#probe{color:#334455}');"
        "document.adoptedStyleSheets=[a,c];</script>";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_enable_scripts(&navigation, 4 * MIB, 1000);
        navigation_enable_document_scripts(&navigation, 4, 32 * 1024,
                                            16 * 1024, 1000);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool ok = ready && navigation_commit_html(&navigation, generation,
        "https://adoption-order.test/", html, sizeof(html) - 1,
        480, NULL, NULL, true);
    size_t full = navigation.performance.full_relayouts;
    size_t appends = navigation.performance.mutation_style_appends;
    ok = ok && append_order_mutate(&navigation,
        "globalThis.b=new CSSStyleSheet();b.replaceSync('#probe{color:#223344}');"
        "document.adoptedStyleSheets=[a,b,c]", "<interleaved-adoption>")
        && navigation.performance.full_relayouts == full
        && navigation.performance.mutation_style_appends == appends + 1
        && append_order_text_color(&navigation.page.layout, "Ordered") == 0x334455;
    /* A second insertion must accept the signature in final source order,
       not the order in which each new source happened to be parsed. */
    full = navigation.performance.full_relayouts;
    appends = navigation.performance.mutation_style_appends;
    ok = ok && append_order_mutate(&navigation,
        "globalThis.d=new CSSStyleSheet();d.replaceSync('#probe{color:#445566}');"
        "document.adoptedStyleSheets=[a,b,d,c]", "<second-interleaved-adoption>")
        && navigation.performance.full_relayouts == full
        && navigation.performance.mutation_style_appends == appends + 1
        && append_order_text_color(&navigation.page.layout, "Ordered") == 0x334455
        && append_order_matches_rebuild(&navigation, "second interleaved adoption");
    if (!ok) fprintf(stderr, "interleaved adopted append failed: %s\n",
                     navigation.last_error);
    navigation_destroy(&navigation);
    return ok && budget.current == 0;
}

/* A constructed sheet parsed twice keeps its compiled selector fragment;
   a later in-place insertion replays it. The fragment's seeds are keyed by
   the rules' cascade orders at the tail of the sheet, before the insertion
   moves those rules to their document position and the later rules up:
   a stale key handed #b's compiled program to #c1's rule. */
static bool test_adopted_reinsertion_keeps_selector_programs(void)
{
    static const char html[] =
        "<!doctype html><p id=pa>Alpha</p><p id=pb>Bravo</p>"
        "<p id=pc1>Charlie</p><script>"
        "globalThis.a=new CSSStyleSheet();a.replaceSync('#pa{color:#111111}');"
        "globalThis.b=new CSSStyleSheet();b.replaceSync('#pb{color:#222222}');"
        "globalThis.c=new CSSStyleSheet();"
        "c.replaceSync('#pz{color:#999999}#pc1{color:#333333}');"
        "document.adoptedStyleSheets=[a,b,c];</script>";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_enable_scripts(&navigation, 4 * MIB, 1000);
        navigation_enable_document_scripts(&navigation, 4, 32 * 1024,
                                            16 * 1024, 1000);
    }
    bool ok = ready && navigation_commit_html(&navigation,
        navigation_begin(&navigation), "https://fragment-seeds.test/",
        html, sizeof(html) - 1, 480, NULL, NULL, true);
    /* A second parse of every sheet keeps its parsed form. */
    if (ok) navigation.style_rebuild_required = true;
    ok = ok && navigation_relayout(&navigation)
        && append_order_mutate(&navigation,
               "document.adoptedStyleSheets=[a,c]", "<drop-middle>")
        && append_order_text_color(&navigation.page.layout, "Bravo")
               != 0x222222;
    size_t appends = navigation.performance.mutation_style_appends;
    ok = ok && append_order_mutate(&navigation,
               "document.adoptedStyleSheets=[a,b,c]", "<reinsert-middle>")
        && navigation.performance.mutation_style_appends == appends + 1;
    uint32_t alpha = append_order_text_color(&navigation.page.layout, "Alpha");
    uint32_t bravo = append_order_text_color(&navigation.page.layout, "Bravo");
    uint32_t charlie =
        append_order_text_color(&navigation.page.layout, "Charlie");
    ok = ok && alpha == 0x111111 && bravo == 0x222222 && charlie == 0x333333
        && append_order_matches_rebuild(&navigation, "fragment reinsertion");
    if (!ok) fprintf(stderr, "fragment seeds: appends=%zu/%zu colors=%06x "
        "%06x %06x error=%s\n", appends,
        navigation.performance.mutation_style_appends, alpha, bravo, charlie,
        navigation.last_error);
    if (ready) navigation_destroy(&navigation);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

/* A scripted session over `html` for the in-place style-change tests. */
static bool append_order_open(NavigationSession *navigation, Budget *budget,
                              bool *installed, const char *url,
                              const char *html, size_t length)
{
    budget_init(budget, 16 * MIB);
    *installed = budget_install_lexbor(budget);
    if (!*installed || !navigation_init(navigation, budget, 4)) return false;
    navigation_enable_scripts(navigation, 4 * MIB, 1000);
    navigation_enable_document_scripts(navigation, 4, 32 * 1024, 16 * 1024,
                                        1000);
    return navigation_commit_html(navigation, navigation_begin(navigation),
                                  url, html, length, 480, NULL, NULL, true);
}

/* One script step that must change the sheet in place (no full rebuild,
   one more style append) and leave it equal to a rebuild of the DOM. */
static bool append_order_in_place(NavigationSession *navigation,
                                  const char *script, const char *label)
{
    size_t full = navigation->performance.full_relayouts;
    size_t appends = navigation->performance.mutation_style_appends;
    bool ok = append_order_mutate(navigation, script, label);
    bool in_place = ok && navigation->performance.full_relayouts == full
        && navigation->performance.mutation_style_appends == appends + 1;
    if (ok && !in_place)
        fprintf(stderr, "%s: full=%zu->%zu appends=%zu->%zu\n", label, full,
                navigation->performance.full_relayouts, appends,
                navigation->performance.mutation_style_appends);
    return in_place && append_order_matches_rebuild(navigation, label);
}

/* An in-place insertion interns its calc() programs after the ones the
   sheet already holds, where a rebuild interns them in source order, so
   the same program index names different programs on the two sides. A
   packed word whose value falls in the program-tag range by coincidence
   (column-gap alone sets bit 30 of grid_columns: "program 0") must not be
   read as a program by the style-append verifier: the gate runs this case
   and requires styles=same. */
static bool test_in_place_programs_beside_packed_words(void)
{
    static const char html[] =
        "<!doctype html><div id=gap style='column-gap:4px'>Gap</div>"
        "<p id=pb>Bravo</p><p id=pa>Alpha</p>"
        "<style id=late>#pa{--w:1px;width:calc(50% + var(--w))}</style>";
    Budget budget;
    bool installed = false;
    NavigationSession navigation = {0};
    bool ok = append_order_open(&navigation, &budget, &installed,
                                "https://packed-words.test/", html,
                                sizeof(html) - 1);
    ok = ok && append_order_in_place(&navigation,
        "const s=document.createElement('style');"
        "s.textContent='#pb{--w:2px;width:calc(25% + var(--w))}';"
        "document.body.insertBefore(s,document.getElementById('late'))",
        "<packed-words-insert>");
    if (!ok) fprintf(stderr, "packed words: error=%s\n",
                     navigation.last_error);
    navigation_destroy(&navigation);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

/* An adoption list that reorders or drops sheets the page sheet already
   holds is applied in place: the sheets it dropped, and the fewest of the
   reordered ones, leave the sheet with their rules, and the reordered
   ones are inserted again at their new position (archive.org's search
   page did this four times per load, each a full rebuild). Document and
   shadow-root lists both. */
static bool test_adopted_reorder_and_retire_in_place(void)
{
    static const char html[] =
        "<!doctype html><p id=pa>Alpha</p><p id=pb>Bravo</p>"
        "<div id=host></div><script>"
        "globalThis.a=new CSSStyleSheet();a.replaceSync('#pa{color:#111111}');"
        "globalThis.b=new CSSStyleSheet();"
        "b.replaceSync('#pa{color:#222222}#pb{color:#222222}');"
        "globalThis.c=new CSSStyleSheet();c.replaceSync('#pb{color:#333333}');"
        "document.adoptedStyleSheets=[a,b,c];"
        "globalThis.x=new CSSStyleSheet();x.replaceSync('p{color:#444444}');"
        "globalThis.y=new CSSStyleSheet();y.replaceSync('p{color:#555555}');"
        "globalThis.root=document.getElementById('host')"
        ".attachShadow({mode:'open'});"
        "root.innerHTML='<p>Shadow</p>';root.adoptedStyleSheets=[x,y];"
        "</script>";
    Budget budget;
    bool installed = false;
    NavigationSession navigation = {0};
    bool ok = append_order_open(&navigation, &budget, &installed,
                                "https://adopted-reorder.test/", html,
                                sizeof(html) - 1);
    uint32_t alpha[4] = {0}, bravo[4] = {0}, shadow = 0;
    ok = ok && append_order_in_place(&navigation,
               "document.adoptedStyleSheets=[c,a,b]", "<reorder>");
    alpha[0] = append_order_text_color(&navigation.page.layout, "Alpha");
    bravo[0] = append_order_text_color(&navigation.page.layout, "Bravo");
    ok = ok && append_order_in_place(&navigation,
               "document.adoptedStyleSheets=[b,a,c]", "<reorder-again>");
    alpha[1] = append_order_text_color(&navigation.page.layout, "Alpha");
    bravo[1] = append_order_text_color(&navigation.page.layout, "Bravo");
    ok = ok && append_order_in_place(&navigation,
               "document.adoptedStyleSheets=[b,c]", "<retire-middle>");
    alpha[2] = append_order_text_color(&navigation.page.layout, "Alpha");
    bravo[2] = append_order_text_color(&navigation.page.layout, "Bravo");
    ok = ok && append_order_in_place(&navigation,
               "document.adoptedStyleSheets=[c,a]", "<retire-and-readopt>");
    alpha[3] = append_order_text_color(&navigation.page.layout, "Alpha");
    bravo[3] = append_order_text_color(&navigation.page.layout, "Bravo");
    ok = ok && append_order_in_place(&navigation,
               "root.adoptedStyleSheets=[y,x]", "<shadow-reorder>");
    shadow = append_order_text_color(&navigation.page.layout, "Shadow");
    ok = ok && alpha[0] == 0x222222 && bravo[0] == 0x222222
        && alpha[1] == 0x111111 && bravo[1] == 0x333333
        && alpha[2] == 0x222222 && bravo[2] == 0x333333
        && alpha[3] == 0x111111 && bravo[3] == 0x333333
        && shadow == 0x444444;
    if (!ok) fprintf(stderr, "adopted reorder: alpha=%06x %06x %06x %06x "
        "bravo=%06x %06x %06x %06x shadow=%06x error=%s\n", alpha[0],
        alpha[1], alpha[2], alpha[3], bravo[0], bravo[1], bravo[2], bravo[3],
        shadow, navigation.last_error);
    navigation_destroy(&navigation);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

/* Retiring the one sheet with @keyframes clears the sheet's keyframes
   summary, as a rebuild without it would; a document <style> keyframes
   rule keeps it set. */
static bool test_adopted_retirement_recomputes_keyframes(void)
{
    static const char html[] =
        "<!doctype html><p id=pa>Alpha</p><p id=pb>Bravo</p><script>"
        "globalThis.k=new CSSStyleSheet();"
        "k.replaceSync('@keyframes spin{from{opacity:0}to{opacity:1}}"
        "#pa{color:#111111}');"
        "globalThis.b=new CSSStyleSheet();b.replaceSync('#pb{color:#222222}');"
        "document.adoptedStyleSheets=[k,b];</script>";
    Budget budget;
    bool installed = false;
    NavigationSession navigation = {0};
    bool ok = append_order_open(&navigation, &budget, &installed,
                                "https://adopted-keyframes.test/", html,
                                sizeof(html) - 1);
    bool held = ok && navigation.page.stylesheet.has_motion_keyframes;
    ok = ok && append_order_in_place(&navigation,
               "document.adoptedStyleSheets=[b]", "<retire-keyframes>");
    bool retired = navigation.page.stylesheet.has_motion_keyframes;
    ok = ok && append_order_in_place(&navigation,
               "document.adoptedStyleSheets=[b,k]", "<readopt-keyframes>");
    bool readopted = navigation.page.stylesheet.has_motion_keyframes;
    ok = ok && append_order_mutate(&navigation,
               "const s=document.createElement('style');"
               "s.textContent='@keyframes fade{to{opacity:0}}';"
               "document.head.appendChild(s)", "<document-keyframes>")
        && append_order_in_place(&navigation,
               "document.adoptedStyleSheets=[b]", "<retire-beside-document>");
    bool kept = navigation.page.stylesheet.has_motion_keyframes;
    /* append_order_matches_rebuild rebuilt each step: the summary above is
       the in-place one; a rebuild's is checked here. */
    navigation.style_rebuild_required = true;
    ok = ok && navigation_relayout(&navigation);
    bool rebuilt = navigation.page.stylesheet.has_motion_keyframes;
    ok = ok && held && !retired && readopted && kept && rebuilt;
    if (!ok) fprintf(stderr, "adopted keyframes: held=%d retired=%d "
        "readopted=%d kept=%d rebuilt=%d error=%s\n", held, retired,
        readopted, kept, rebuilt, navigation.last_error);
    navigation_destroy(&navigation);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

/* What a constructed sheet contributes beyond its own rules cannot be
   taken out again: a sheet with :root variables (the sheet-wide variable
   table) or @layer (sheet-wide layer order) that must leave or move still
   rebuilds the sheet. (A plain sheet moving past one is still moved in
   place: only the sheet that leaves its position must be plain.) */
static bool test_adopted_sheet_wide_state_still_rebuilds(void)
{
    static const char html[] =
        "<!doctype html><p id=pa>Alpha</p><p id=pb>Bravo</p><script>"
        "globalThis.v=new CSSStyleSheet();"
        "v.replaceSync(':root{--tone:#111111}#pa{color:var(--tone)}');"
        "globalThis.l=new CSSStyleSheet();"
        "l.replaceSync('@layer base{#pb{color:#222222}}');"
        "globalThis.b=new CSSStyleSheet();b.replaceSync('#pb{color:#333333}');"
        "globalThis.c=new CSSStyleSheet();c.replaceSync('#pb{color:#444444}');"
        "document.adoptedStyleSheets=[v,l,b,c];</script>";
    Budget budget;
    bool installed = false;
    NavigationSession navigation = {0};
    bool ok = append_order_open(&navigation, &budget, &installed,
                                "https://adopted-guard.test/", html,
                                sizeof(html) - 1);
    size_t full = navigation.performance.full_relayouts;
    ok = ok && append_order_mutate(&navigation,
               "document.adoptedStyleSheets=[l,b,c]", "<retire-root-sheet>")
        && navigation.performance.full_relayouts == full + 1;
    uint32_t alpha = append_order_text_color(&navigation.page.layout, "Alpha");
    full = navigation.performance.full_relayouts;
    ok = ok && append_order_mutate(&navigation,
               "document.adoptedStyleSheets=[b,c,l]", "<move-layer-sheet>")
        && navigation.performance.full_relayouts == full + 1;
    uint32_t bravo = append_order_text_color(&navigation.page.layout, "Bravo");
    ok = ok && alpha != 0x111111 && bravo == 0x444444;
    if (!ok) fprintf(stderr, "adopted guard: alpha=%06x bravo=%06x full=%zu "
        "error=%s\n", alpha, bravo, navigation.performance.full_relayouts,
        navigation.last_error);
    navigation_destroy(&navigation);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

/* A component framework inserts a whole rendered tree at once, and adopts
   a dozen new constructed sheets in one task: neither alone is a reason
   to rebuild the sheet (the subtree walk shares the document walk's
   bound; the candidate table holds the whole adopted tier). The tree's
   first <style> is what the journal's own bounded walk sees; the one past
   its bound is found by the navigation walk. */
static bool test_large_insertions_append_in_place(void)
{
    static const char html[] =
        "<!doctype html><p id=pa>Alpha</p><p id=pb>Bravo</p>"
        "<style>#pa{color:#010101}</style>";
    Budget budget;
    bool installed = false;
    NavigationSession navigation = {0};
    bool ok = append_order_open(&navigation, &budget, &installed,
                                "https://large-insertion.test/", html,
                                sizeof(html) - 1);
    ok = ok && append_order_in_place(&navigation,
               "const d=document.createElement('div');"
               "const s=document.createElement('style');"
               "s.textContent='#pa{color:#555555}';d.appendChild(s);"
               "for(let i=0;i<300;i++){const p=document.createElement('span');"
               "p.textContent='x';d.appendChild(p);}"
               "const t=document.createElement('style');"
               "t.textContent='#pb{color:#666666}';d.appendChild(t);"
               "document.body.appendChild(d)", "<large-subtree>");
    uint32_t late = append_order_text_color(&navigation.page.layout, "Bravo");
    uint32_t alpha = append_order_text_color(&navigation.page.layout, "Alpha");
    ok = ok && append_order_in_place(&navigation,
               "const list=[];for(let i=0;i<12;i++){"
               "const s=new CSSStyleSheet();"
               "s.replaceSync('#pb{color:#'+(0x100000+i).toString(16)+'}');"
               "list.push(s);}document.adoptedStyleSheets=list",
               "<many-adoptions>");
    uint32_t bravo = append_order_text_color(&navigation.page.layout, "Bravo");
    ok = ok && alpha == 0x555555 && late == 0x666666 && bravo == 0x10000b;
    if (!ok) fprintf(stderr, "large insertions: alpha=%06x late=%06x "
        "bravo=%06x error=%s\n", alpha, late, bravo, navigation.last_error);
    navigation_destroy(&navigation);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

/* A constructed sheet adopted by shadow roots alone reaches only those
   hosts' subtrees: an in-place change of it re-resolves the styles there
   and keeps every other element's. A sheet that also moves sheet-wide
   state (here :root variables), or names keyframes, still re-resolves
   them all. Each step is checked against a rebuild. */
static bool test_shadow_only_adoption_keeps_outside_styles(void)
{
    static char html[16384];
    size_t length = (size_t) snprintf(html, sizeof(html),
        "<!doctype html><div id=host></div>");
    for (unsigned i = 0; i < 300 && length < sizeof(html) - 64u; i++)
        length += (size_t) snprintf(html + length, sizeof(html) - length,
                                    "<p class=o>Outside %u</p>", i);
    length += (size_t) snprintf(html + length, sizeof(html) - length,
        "<script>globalThis.root=document.getElementById('host')"
        ".attachShadow({mode:'open'});root.innerHTML='<p>Inside</p>';"
        "globalThis.x=new CSSStyleSheet();x.replaceSync('p{color:#111111}');"
        "root.adoptedStyleSheets=[x];</script>");
    Budget budget;
    bool installed = false;
    NavigationSession navigation = {0};
    bool ok = length < sizeof(html)
        && append_order_open(&navigation, &budget, &installed,
                             "https://shadow-scope.test/", html, length);
    size_t misses[3] = {0};
    uint32_t inside[3] = {0};
    static const char *const steps[3] = {
        "globalThis.y=new CSSStyleSheet();y.replaceSync('p{color:#222222}');"
        "root.adoptedStyleSheets=[x,y]",
        "globalThis.v=new CSSStyleSheet();"
        "v.replaceSync(':root{--t:#333333}p{color:var(--t,#333333)}');"
        "root.adoptedStyleSheets=[x,y,v]",
        "globalThis.k=new CSSStyleSheet();"
        "k.replaceSync('@keyframes spin{to{opacity:0}}p{color:#444444}');"
        "root.adoptedStyleSheets=[x,y,v,k]"
    };
    for (size_t i = 0; ok && i < 3; i++) {
        LayoutReuseStats before = {0}, after = {0};
        layout_reuse_cache_stats(navigation.page.layout_reuse, &before);
        size_t full = navigation.performance.full_relayouts;
        size_t appends = navigation.performance.mutation_style_appends;
        ok = append_order_mutate(&navigation, steps[i], "<shadow-step>")
            && navigation.performance.full_relayouts == full
            && navigation.performance.mutation_style_appends == appends + 1;
        layout_reuse_cache_stats(navigation.page.layout_reuse, &after);
        misses[i] = after.style_misses - before.style_misses;
        inside[i] = append_order_text_color(&navigation.page.layout, "Inside");
        ok = ok && append_order_text_color(&navigation.page.layout,
                                           "Outside") == 0
            && append_order_matches_rebuild(&navigation, "shadow step");
    }
    /* The scoped step re-resolves the host, its shadow tree and the
       elements the relayout itself touches; the others, all 300. */
    ok = ok && misses[0] < 50 && misses[1] >= 300 && misses[2] >= 300
        && inside[0] == 0x222222 && inside[1] == 0x333333
        && inside[2] == 0x444444;
    if (!ok) fprintf(stderr, "shadow scope: misses=%zu %zu %zu inside=%06x "
        "%06x %06x error=%s\n", misses[0], misses[1], misses[2], inside[0],
        inside[1], inside[2], navigation.last_error);
    navigation_destroy(&navigation);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

/* A <style> element's text can change through its child list: a text
   node inserted into it or removed from it (archive.org's theme writes
   its :root variables into head <style> elements that way). Each such
   change must reach the sheet; the journal used to classify it by the
   text node's own subtree, which holds no stylesheet, so the page kept
   the old cascade until some unrelated rebuild. */
static bool test_style_text_child_changes_reach_sheet(void)
{
    static const char html[] =
        "<!doctype html><style id=empty></style>"
        "<style id=full>#pb{color:#222222}</style>"
        "<p id=pa>Alpha</p><p id=pb>Bravo</p>"
        "<script>globalThis.later=document.createElement('style');"
        "document.head.appendChild(later);</script>";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_enable_scripts(&navigation, 4 * MIB, 1000);
        navigation_enable_document_scripts(&navigation, 4, 32 * 1024,
                                            16 * 1024, 1000);
    }
    bool ok = ready && navigation_commit_html(&navigation,
        navigation_begin(&navigation), "https://style-text-child.test/",
        html, sizeof(html) - 1, 480, NULL, NULL, true);
    uint32_t inserted = 0, removed = 0, replaced = 0, appended = 0;
    ok = ok && append_order_mutate(&navigation,
               "document.getElementById('empty').appendChild("
               "document.createTextNode('#pa{color:#111111}'))",
               "<insert-text>");
    inserted = append_order_text_color(&navigation.page.layout, "Alpha");
    ok = ok && inserted == 0x111111
        && append_order_matches_rebuild(&navigation, "inserted text")
        && append_order_mutate(&navigation,
               "document.getElementById('full').firstChild.remove()",
               "<remove-text>");
    removed = append_order_text_color(&navigation.page.layout, "Bravo");
    ok = ok && removed != 0x222222
        && append_order_matches_rebuild(&navigation, "removed text")
        && append_order_mutate(&navigation,
               "const e=document.getElementById('empty');"
               "e.firstChild.remove();"
               "e.appendChild(document.createTextNode('#pa{color:#333333}'))",
               "<replace-text>");
    replaced = append_order_text_color(&navigation.page.layout, "Alpha");
    ok = ok && replaced == 0x333333
        && append_order_matches_rebuild(&navigation, "replaced text")
        && append_order_mutate(&navigation,
               "later.appendChild(document.createTextNode("
               "'#pb{color:#444444}'))", "<later-text>");
    appended = append_order_text_color(&navigation.page.layout, "Bravo");
    ok = ok && appended == 0x444444
        && append_order_matches_rebuild(&navigation, "later text");
    if (!ok) fprintf(stderr, "style text child: inserted=%06x removed=%06x "
        "replaced=%06x appended=%06x error=%s\n", inserted, removed,
        replaced, appended, navigation.last_error);
    if (ready) navigation_destroy(&navigation);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_confined_style_append_keeps_selector_cache(void)
{
    static const char html[] =
        "<!doctype html><p class=sample>Outside</p><div id=ha></div>"
        "<div id=hc></div><script>"
        "let style=document.createElement('style');let css='.sample{color:#010203}';"
        "for(let i=0;i<80;i++)css+='.unused'+i+'{color:red}';"
        "style.textContent=css;document.head.appendChild(style);"
        "for(let i=0;i<140;i++){let p=document.createElement('p');"
        "p.textContent='Filler';document.body.appendChild(p);}"
        "globalThis.a=new CSSStyleSheet();a.replaceSync('.sample{color:#112233}');"
        "globalThis.c=new CSSStyleSheet();c.replaceSync('.sample{color:#334455}');"
        "globalThis.ra=document.getElementById('ha').attachShadow({mode:'open'});"
        "globalThis.rc=document.getElementById('hc').attachShadow({mode:'open'});"
        "ra.innerHTML='<span class=sample>InsideA</span>';"
        "rc.innerHTML='<span class=sample>InsideC</span>';"
        "ra.adoptedStyleSheets=[a];rc.adoptedStyleSheets=[c];</script>";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_enable_scripts(&navigation, 4 * MIB, 1000);
        navigation_enable_document_scripts(&navigation, 4, 32 * 1024,
                                            16 * 1024, 1000);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool ok = ready && navigation_commit_html(&navigation, generation,
        "https://confined-append.test/", html, sizeof(html) - 1,
        480, NULL, NULL, true);
    LayoutReuseStats before = {0}, after = {0};
    layout_reuse_cache_stats(navigation.page.layout_reuse, &before);
    size_t appends = navigation.performance.mutation_style_appends;
    /* b is inserted before c in the source tier. c's bit moves, but its
       scope and selector answers do not. b must never restyle Outside. */
    ok = ok && navigation.page.layout_reuse != NULL && append_order_mutate(&navigation,
        "globalThis.b=new CSSStyleSheet();b.replaceSync('.sample{color:#223344}'"
        "+':host::before{content:\"Host\";color:#556677}');"
        "ra.adoptedStyleSheets=[a,b]", "<confined-middle-append>");
    layout_reuse_cache_stats(navigation.page.layout_reuse, &after);
    ok = ok && navigation.performance.mutation_style_appends == appends + 1
        && before.full_resets == after.full_resets
        && append_order_text_color(&navigation.page.layout, "Outside") == 0x010203
        && append_order_text_color(&navigation.page.layout, "InsideA") == 0x223344
        && append_order_text_color(&navigation.page.layout, "InsideC") == 0x334455
        && append_order_text_color(&navigation.page.layout, "Host") == 0x556677;
    /* hc's tree inherits another style now, so its boxes are resolved again.
       hc has a new attribute and b's rule could select InsideC: those two
       match afresh. The box between them, which b cannot reach, must still
       have the selector answer from before the append. */
    before = after;
    ok = ok && append_order_mutate(&navigation,
        "document.getElementById('hc').style.fontStyle='italic'",
        "<confined-append-inherit>");
    layout_reuse_cache_stats(navigation.page.layout_reuse, &after);
    ok = ok && before.full_resets == after.full_resets
        && after.matched_hits > before.matched_hits
        && after.matched_misses - before.matched_misses <= 2
        && append_order_text_color(&navigation.page.layout, "InsideC") == 0x334455
        && append_order_matches_rebuild(&navigation, "confined middle append");
    /* A real scope transfer still invalidates both roots, even though no
       source is new and the confined-source mask itself is unchanged. */
    ok = ok && append_order_mutate(&navigation,
        "ra.adoptedStyleSheets=[a];rc.adoptedStyleSheets=[b,c]",
        "<confined-scope-transfer>")
        && append_order_text_color(&navigation.page.layout, "Outside") == 0x010203
        && append_order_text_color(&navigation.page.layout, "InsideA") == 0x112233
        && append_order_text_color(&navigation.page.layout, "InsideC") == 0x334455
        && append_order_matches_rebuild(&navigation, "confined scope transfer");
    /* Gaining document scope really can restyle the whole document. */
    ok = ok && append_order_mutate(&navigation,
        "document.adoptedStyleSheets=[b]", "<adopted-document-promotion>")
        && append_order_text_color(&navigation.page.layout, "Outside") == 0x223344
        && append_order_matches_rebuild(&navigation, "document promotion");
    if (!ok) fprintf(stderr, "confined append failed: resets=%zu/%zu "
        "matches=%zu/%zu error=%s\n", before.full_resets, after.full_resets,
        before.matched_hits, after.matched_hits, navigation.last_error);
    if (ready) navigation_destroy(&navigation);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

/* The style-source table bounds the sources whose adopted rules can be
   confined. An in-place append that fills it past the bound must not lose
   the confinement of a component sheet already held: past the bound no
   source bit is known, which would apply every shadow-only rule to the
   whole document. */
static bool test_style_append_past_source_bound_keeps_confinement(void)
{
    /* Fill the source table: the first <style>, LIMIT - 2 more and the
       shadow-only constructed sheet. */
    char html[1024];
    int html_length = snprintf(html, sizeof(html),
        "<!doctype html><style>.sample{color:#010203}</style>"
        "<p class=sample>Outside</p><div id=ha></div><script>"
        "for(let i=0;i<%u;i++){let s=document.createElement('style');"
        "s.textContent='.unused'+i+'{color:red}';document.head.appendChild(s);}"
        "globalThis.a=new CSSStyleSheet();a.replaceSync('.sample{color:#112233}');"
        "globalThis.ra=document.getElementById('ha').attachShadow({mode:'open'});"
        "ra.innerHTML='<span class=sample>InsideA</span>';"
        "ra.adoptedStyleSheets=[a];</script>",
        (unsigned) (STYLE_SOURCE_NODE_LIMIT - 2u));
    if (html_length < 0 || (size_t) html_length >= sizeof(html)) return false;
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_enable_scripts(&navigation, 4 * MIB, 1000);
        navigation_enable_document_scripts(&navigation, 4, 32 * 1024,
                                            16 * 1024, 1000);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool ok = ready && navigation_commit_html(&navigation, generation,
        "https://source-bound.test/", html, (size_t) html_length,
        480, NULL, NULL, true);
    const Stylesheet *sheet = &navigation.page.stylesheet;
    /* LIMIT - 1 document sources and the shadow-only constructed sheet. */
    ok = ok && sheet->style_source_count == STYLE_SOURCE_NODE_LIMIT
        && !sheet->style_sources_bounded_out
        && sheet->scopes.adopted_source_count == 1
        && sheet->scopes.adopted_shadow_only_mask == 1
        && append_order_text_color(&navigation.page.layout, "Outside") == 0x010203
        && append_order_text_color(&navigation.page.layout, "InsideA") == 0x112233;
    ok = ok && append_order_mutate(&navigation,
        "let s=document.createElement('style');s.textContent='.extra{color:red}';"
        "document.head.appendChild(s)", "<source-bound-append>")
        && append_order_text_color(&navigation.page.layout, "Outside") == 0x010203
        && append_order_matches_rebuild(&navigation, "source bound append");
    if (!ok) fprintf(stderr, "source bound append failed: sources=%zu "
        "bounded=%d adopted=%zu mask=%llx outside=%06x error=%s\n",
        (size_t) sheet->style_source_count,
        (int) sheet->style_sources_bounded_out,
        (size_t) sheet->scopes.adopted_source_count,
        (unsigned long long) sheet->scopes.adopted_shadow_only_mask,
        (unsigned) append_order_text_color(&navigation.page.layout, "Outside"),
        navigation.last_error);
    if (ready) navigation_destroy(&navigation);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

/* A freed style source bounds the sheet's sources out until the next
   rebuild (navigation_retire_subtree: the page runtime reclaimed a recorded
   <style>, or a constructed sheet's backing node, while the sheet still
   held its address). In that window the sheet no longer vouches for its
   sources or the carriers its adopted scopes came from, so a shadow-only
   adopted sheet must not reach the document: neither through a
   getComputedStyle read in the same task nor through the next relayout,
   which rebuilds instead of reusing the unvouched sheet. The rule index
   keeps shadow-scoped rules from outside elements' candidates; without
   it (refused under memory pressure, or disabled here) the plain rule
   scan depends on admission alone. */
static bool retired_style_source_case(bool indexed)
{
    static const char html[] =
        "<!doctype html><style>.sample{color:#010203}</style>"
        "<p class=sample id=out>Outside</p><div id=ha></div><script>"
        "globalThis.a=new CSSStyleSheet();a.replaceSync('.sample{color:#112233}');"
        "globalThis.ra=document.getElementById('ha').attachShadow({mode:'open'});"
        "ra.innerHTML='<style>.sample{background:red}</style><span class=sample>InsideA</span>';"
        "ra.adoptedStyleSheets=[a];</script>";
    if (!indexed) (void) setenv("TILEFINCH_DISABLE_STYLE_INDEX", "1", 1);
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_enable_scripts(&navigation, 4 * MIB, 1000);
        navigation_enable_document_scripts(&navigation, 4, 32 * 1024,
                                            16 * 1024, 1000);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool ok = ready && navigation_commit_html(&navigation, generation,
        "https://retired-source.test/", html, sizeof(html) - 1,
        480, NULL, NULL, true);
    Stylesheet *sheet = &navigation.page.stylesheet;
    ok = ok && !sheet->style_sources_bounded_out
        && sheet->scopes.adopted_source_count == 1
        && sheet->scopes.adopted_shadow_only_mask == 1
        && append_order_text_color(&navigation.page.layout, "Outside") == 0x010203
        && append_order_text_color(&navigation.page.layout, "InsideA") == 0x112233;
    /* Exercise the registered observer while the backing DOM is still
       live, just as the bridge does immediately before freeing a tree.
       Losing the adopted boundary must not hide a later retirement. */
    ok = ok && sheet->style_source_count >= 2 && navigation.page.runtime;
    if (ok) {
        DomBridge *bridge = &navigation.page.runtime->bridge;
        size_t last = sheet->style_source_count - 1u;
        const lxb_dom_node_t *adopted = sheet->style_source_nodes[last];
        const lxb_dom_node_t *ordinary = sheet->style_source_nodes[0];
        ok = bridge->node_retirement != NULL && ordinary && adopted;
        if (ok) {
            lxb_dom_node_t *host = test_find_id(lxb_dom_interface_node(
                navigation.page.document.html), "ha");
            lxb_dom_node_t *carrier = document_shadow_carrier_of_host(host);
            ok = carrier && sheet->scopes.adopted_scope_root_count
                && sheet->scopes.shadow_scope_count;
            if (ok) bridge->node_retirement(bridge->node_retirement_opaque, host);
            for (size_t i = 0; i < sheet->scopes.adopted_scope_root_count; i++)
                ok &= sheet->scopes.adopted_scope_roots[i].root != carrier;
            for (size_t i = 0; i < sheet->scopes.shadow_scope_count; i++)
                ok &= sheet->scopes.shadow_scopes[i].carrier != carrier
                    && sheet->scopes.shadow_scopes[i].carrier != NULL;
            for (size_t i = 0; i < sheet->shadow_carrier_count; i++)
                ok &= sheet->shadow_carriers[i] != carrier;
        }
        if (ok) {
            bridge->node_retirement(bridge->node_retirement_opaque, adopted);
            bridge->node_retirement(bridge->node_retirement_opaque, ordinary);
            ok = sheet->style_sources_bounded_out
                && !stylesheet_style_source_known(sheet, adopted)
                && !stylesheet_style_source_known(sheet, ordinary);
        }
    }
    ScriptResult result = {0};
    ok = ok && script_runtime_evaluate_diagnostic(navigation.page.runtime,
        "pocSummary=getComputedStyle(document.getElementById('out')).color",
        "<retired-source-read>", &result)
        && strcmp(result.summary, "rgb(1, 2, 3)") == 0;
    size_t full = navigation.performance.full_relayouts;
    ok = ok && navigation_relayout(&navigation)
        && navigation.performance.full_relayouts == full + 1
        && !sheet->style_sources_bounded_out
        && append_order_text_color(&navigation.page.layout, "Outside") == 0x010203
        && append_order_text_color(&navigation.page.layout, "InsideA") == 0x112233;
    if (!indexed) (void) unsetenv("TILEFINCH_DISABLE_STYLE_INDEX");
    if (!ok) fprintf(stderr, "retired source confinement failed: indexed=%d "
        "read=%s full=%zu/%zu bounded=%d outside=%06x inside=%06x "
        "error=%s/%s\n", (int) indexed, result.summary, full,
        navigation.performance.full_relayouts,
        (int) sheet->style_sources_bounded_out,
        (unsigned) append_order_text_color(&navigation.page.layout, "Outside"),
        (unsigned) append_order_text_color(&navigation.page.layout, "InsideA"),
        result.error, navigation.last_error);
    if (ready) navigation_destroy(&navigation);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_retired_style_source_keeps_adopted_confinement(void)
{
    return retired_style_source_case(false)
        && retired_style_source_case(true);
}

static bool test_revisited_history_owner(void)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    NavigationSession nav = {0};
    bool installed = budget_install_lexbor(&budget);
    bool ready = installed && navigation_init(&nav, &budget, 4);
    if (ready) navigation_enable_scripts(&nav, 4 * MIB, 1000);
    const char *url = "https://stream.test/document";
    bool ok = ready && navigation_commit_html(&nav, navigation_begin(&nav),
        url, "<p>first", 8, 480, NULL, NULL, true);
    for (int i = 0; ok && i < 2; i++) {
        nav.next_visit = i ? SCRIPT_VISIT_TRAVERSE : SCRIPT_VISIT_RELOAD;
        if (!replay_begin()) { ok = false; break; }
        ok = navigation_load_url(&nav, navigation_begin(&nav), url,
            4096, 1000, 480, NULL, NULL, false);
        fetch_trace_end();
        DomBridge *bridge = nav.page.runtime ? &nav.page.runtime->bridge : NULL;
        ok = ok && bridge && bridge->history_lookup && bridge->history_opaque == &nav;
        if (!ok) fprintf(stderr, "restored history: visit=%d runtime=%d lookup=%d owner=%d\n",
            nav.visit, !!bridge, bridge && !!bridge->history_lookup,
            bridge && bridge->history_opaque == &nav);
    }
    if (ready) navigation_destroy(&nav);
    if (installed) ok = budget_uninstall_lexbor(&budget) && ok;
    return ok && !budget.current;
}

/* The rebuild a bounded-out confining sheet requires is not skipped by a
   semantic-only (aria-*) or paint-only focus relayout: skipping it left
   the flag set, so every such relayout paused (requeued) the
   detached-image preload job again without ever rebuilding. */
static bool required_style_rebuild_case(bool focus_first)
{
    static const char html[] =
        "<!doctype html><style>.sample{color:#010203}</style>"
        "<p class=sample id=out>Outside</p><a id=link href=/x>Link</a>"
        "<div id=ha></div><script>"
        "globalThis.a=new CSSStyleSheet();a.replaceSync('.sample{color:#112233}');"
        "globalThis.ra=document.getElementById('ha').attachShadow({mode:'open'});"
        "ra.innerHTML='<span class=sample>InsideA</span>';"
        "ra.adoptedStyleSheets=[a];</script>";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_enable_scripts(&navigation, 4 * MIB, 1000);
        navigation_enable_document_scripts(&navigation, 4, 32 * 1024,
                                            16 * 1024, 1000);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool ok = ready && navigation_commit_html(&navigation, generation,
        "https://retired-semantic.test/", html, sizeof(html) - 1,
        480, NULL, NULL, true);
    Stylesheet *sheet = &navigation.page.stylesheet;
    ok = ok && sheet->scopes.adopted_shadow_only_mask == 1;
    /* What the retirement observer does when a recorded source dies. */
    if (ok) sheet->style_sources_bounded_out = true;
    ScriptResult result = {0};
    size_t full = navigation.performance.full_relayouts;
    size_t semantic = navigation.performance.semantic_relayout_skips;
    size_t focus = navigation.performance.focus_outline_relayout_skips
        + navigation.performance.focus_paint_relayout_skips;
    /* A D-pad focus move (the native focus marker) or an aria-* write. */
    ok = ok && script_runtime_evaluate_diagnostic(navigation.page.runtime,
        focus_first
            ? "document.getElementById('link')"
              ".setAttribute('data-tilefinch-focus','')"
            : "document.getElementById('out').setAttribute('aria-label','one')",
        "<retired-semantic-first>", &result)
        && script_runtime_consume_relayout(navigation.page.runtime)
        && navigation_relayout(&navigation);
    bool rebuilt = navigation.performance.full_relayouts == full + 1
        && navigation.performance.semantic_relayout_skips == semantic
        && navigation.performance.focus_outline_relayout_skips
             + navigation.performance.focus_paint_relayout_skips == focus
        && !navigation.style_rebuild_required
        && !sheet->style_sources_bounded_out
        && append_order_text_color(&navigation.page.layout, "InsideA")
               == 0x112233;
    /* With the sheet rebuilt, the next semantic write skips as before. */
    ok = ok && rebuilt
        && script_runtime_evaluate_diagnostic(navigation.page.runtime,
            "document.getElementById('out').setAttribute('aria-label','two')",
            "<retired-semantic-second>", &result)
        && script_runtime_consume_relayout(navigation.page.runtime)
        && navigation_relayout(&navigation)
        && navigation.performance.full_relayouts == full + 1
        && navigation.performance.semantic_relayout_skips == semantic + 1;
    if (!ok) fprintf(stderr, "required rebuild vs skip: focus-first=%d "
        "full=%zu/%zu semantic=%zu/%zu focus=%zu/%zu required=%d bounded=%d "
        "error=%s/%s\n", (int) focus_first, full,
        navigation.performance.full_relayouts, semantic,
        navigation.performance.semantic_relayout_skips, focus,
        navigation.performance.focus_outline_relayout_skips
            + navigation.performance.focus_paint_relayout_skips,
        (int) navigation.style_rebuild_required,
        (int) sheet->style_sources_bounded_out, result.error,
        navigation.last_error);
    if (ready) navigation_destroy(&navigation);
    bool clean = budget.current == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_required_style_rebuild_outranks_semantic_skip(void)
{
    return required_style_rebuild_case(false)
        && required_style_rebuild_case(true);
}

static bool test_stylesheet_completion_waits_for_checkpoint(void)
{
    static const char html[] =
        "<!doctype html><style>#probe{color:#010203}</style>"
        "<p id=probe>Before</p><script>"
        "globalThis.jobs=0;globalThis.loads=0;globalThis.atLoad=0;</script>";
    static const unsigned char css[] = "#probe{color:#123456}";
    static const char url[] = "https://completion-order.test/";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    budget_install_lexbor(&budget);
    BrowserSession browser = {0};
    NavigationSession navigation = {0};
    bool browser_ready = browser_session_init(&browser, &budget, 64 * 1024);
    bool ready = browser_ready && put_stylesheet_cache(&browser, url,
        "https://completion-order.test/late.css", css, sizeof(css) - 1)
        && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_attach_browser_session(&navigation, &browser);
        navigation_enable_scripts(&navigation, 4 * MIB, 1000);
        navigation_enable_document_scripts(&navigation, 4, 32 * 1024,
                                            16 * 1024, 1000);
        navigation_enable_external_resources(&navigation, 16, 64 * 1024,
            16 * 1024, 1, 16 * 1024, 16 * 1024, 64 * 1024, 1000);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool ok = ready && navigation_commit_html(&navigation, generation,
        url, html, sizeof(html) - 1, 480, NULL, NULL, true);
    ScriptResult result = {0};
    ok = ok && script_runtime_evaluate_diagnostic(navigation.page.runtime,
        "const link=document.createElement('link');link.rel='stylesheet';"
        "link.href='/late.css';link.onload=()=>{loads++;atLoad=jobs;"
        "document.getElementById('probe').textContent='After';};"
        "document.head.appendChild(link);"
        "function more(){if(++jobs<192)queueMicrotask(more);}queueMicrotask(more);",
        "<pending-completion-checkpoint>", &result)
        && !script_runtime_message_dispatch_ready(navigation.page.runtime)
        && script_runtime_consume_relayout(navigation.page.runtime)
        && navigation_relayout(&navigation)
        && navigation.performance.stylesheet_event_dispatches == 0;
    /* The remaining checkpoint has no DOM writes. Completion must still be
       retried, and its destructive text replacement settled before paint. */
    for (size_t i = 0; ok && i < 8; i++)
        ok = navigation_advance_runtime(&navigation, 16, 8);
    ok = ok && script_runtime_evaluate_diagnostic(navigation.page.runtime,
        "pocSummary=loads+':'+atLoad+':'+jobs", "<completion-result>", &result)
        && strcmp(result.summary, "1:192:192") == 0
        && navigation.performance.stylesheet_event_dispatches == 1
        && append_order_text_color(&navigation.page.layout, "After") == 0x123456;
    if (!ok) fprintf(stderr, "completion checkpoint failed: %s / %s "
                     "ready=%d loaded=%d events=%zu full=%zu appends=%zu\n",
                     result.summary, result.error, (int) ready,
                     (int) navigation.page.loaded,
                     navigation.performance.stylesheet_event_dispatches,
                     navigation.performance.full_relayouts,
                     navigation.performance.mutation_style_appends);
    navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    return ok && budget.current == 0;
}

static bool test_stylesheet_sources_insert_in_document_order(void)
{
    static const char html[] =
        "<!doctype html><title>Source order</title>"
        "<link id=pre rel=preload as=style href='/three.css'>"
        "<style>#a,#b,#c,#d{color:#000001}</style>"
        "<link id=one rel=stylesheet href='/one.css'>"
        "<style id=tail>#c{color:#0000c0}</style>"
        "<body><p id=a>Alpha</p><p id=b>Beta</p><p id=c>Gamma</p>"
        "<p id=d>Delta</p><script>globalThis.preLoads=0;"
        "document.getElementById('pre').addEventListener('load',"
        "()=>preLoads++);</script></body>";
    static const unsigned char one_css[] = "#a{color:#0000a1}#b{color:#0000b1}";
    static const unsigned char two_css[] =
        "#a{color:#0000a2}#b{color:#0000b2}#c{color:#0000c2}";
    static const unsigned char three_css[] =
        "#b{color:#0000b3}#d{color:#0000d3}";
    static const char document_url[] = "https://source-order.test/document";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    BrowserSession browser = {0};
    NavigationSession navigation = {0};
    bool browser_ready = installed
        && browser_session_init(&browser, &budget, 64 * 1024);
    bool ready = browser_ready
        && put_stylesheet_cache(&browser, document_url,
            "https://source-order.test/one.css", one_css, sizeof(one_css) - 1)
        && put_stylesheet_cache(&browser, document_url,
            "https://source-order.test/two.css", two_css, sizeof(two_css) - 1)
        && put_stylesheet_cache(&browser, document_url,
            "https://source-order.test/three.css", three_css,
            sizeof(three_css) - 1)
        && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_attach_browser_session(&navigation, &browser);
        navigation_enable_scripts(&navigation, 4 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 32 * 1024, 16 * 1024, 1000);
        navigation_enable_external_resources(
            &navigation, 16, 64 * 1024, 16 * 1024,
            1, 16 * 1024, 16 * 1024, 64 * 1024, 1000);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool ok = ready && navigation_commit_html(
        &navigation, generation, document_url, html, sizeof(html) - 1, 480,
        NULL, NULL, true);
    ok = ok && append_order_text_color(&navigation.page.layout, "Alpha")
                   == 0x0000a1
        && append_order_text_color(&navigation.page.layout, "Gamma")
               == 0x0000c0;
    size_t full = navigation.performance.full_relayouts;
    size_t appends = navigation.performance.mutation_style_appends;
    /* A sheet linked between two ingested sources cascades between them:
       one.css and the later <style> still win. */
    ok = ok && append_order_mutate(&navigation,
        "const two=document.createElement('link');two.rel='stylesheet';"
        "two.href='/two.css';"
        "document.head.insertBefore(two,document.getElementById('one'))",
        "<middle-link>");
    ok = ok && navigation.performance.full_relayouts == full
        && navigation.performance.mutation_style_appends == appends + 1
        && append_order_text_color(&navigation.page.layout, "Alpha")
               == 0x0000a1
        && append_order_text_color(&navigation.page.layout, "Beta")
               == 0x0000b1
        && append_order_text_color(&navigation.page.layout, "Gamma")
               == 0x0000c0;
    if (!ok) fprintf(stderr, "middle link: full=%zu appends=%zu a=%06x "
                     "b=%06x c=%06x\n", navigation.performance.full_relayouts,
                     navigation.performance.mutation_style_appends,
                     append_order_text_color(&navigation.page.layout, "Alpha"),
                     append_order_text_color(&navigation.page.layout, "Beta"),
                     append_order_text_color(&navigation.page.layout, "Gamma"));
    ok = ok && append_order_matches_rebuild(&navigation, "middle link");
    full = navigation.performance.full_relayouts;
    appends = navigation.performance.mutation_style_appends;
    /* The preload-then-stylesheet pattern: the preload element is moved to
       the end of <head> and switched to a stylesheet. It completes with a
       load event (the parser's preload completed with one too). */
    ok = ok && append_order_mutate(&navigation,
        "const pre=document.getElementById('pre');pre.remove();"
        "pre.rel='stylesheet';document.head.appendChild(pre)",
        "<preload-switch>");
    ScriptResult result = {0};
    ok = ok && script_runtime_evaluate_diagnostic(navigation.page.runtime,
            "pocSummary=String(preLoads)", "<preload-loads>", &result)
        && strcmp(result.summary, "2") == 0;
    ok = ok && navigation.performance.full_relayouts == full
        && navigation.performance.mutation_style_appends == appends + 1
        && append_order_text_color(&navigation.page.layout, "Beta")
               == 0x0000b3
        && append_order_text_color(&navigation.page.layout, "Delta")
               == 0x0000d3
        && append_order_text_color(&navigation.page.layout, "Gamma")
               == 0x0000c0;
    if (!ok) fprintf(stderr, "preload switch: loads=%s full=%zu appends=%zu "
                     "b=%06x d=%06x\n", result.summary,
                     navigation.performance.full_relayouts,
                     navigation.performance.mutation_style_appends,
                     append_order_text_color(&navigation.page.layout, "Beta"),
                     append_order_text_color(&navigation.page.layout, "Delta"));
    ok = ok && append_order_matches_rebuild(&navigation, "preload switch");
    full = navigation.performance.full_relayouts;
    appends = navigation.performance.mutation_style_appends;
    /* A module-sized block: its rules' fast keys (class, id, tag) decide
       which retained lists go, through the hashed key set. */
    ok = ok && append_order_mutate(&navigation,
        "const big=document.createElement('style');let css='';"
        "for(let i=0;i<24;i++)css+='.pad'+i+'{margin:0}';"
        "css+='#a{color:#0000a9}p{letter-spacing:1px}.row9{color:#000999}';"
        "big.textContent=css;document.head.appendChild(big)",
        "<module-block>")
        && navigation.performance.full_relayouts == full
        && navigation.performance.mutation_style_appends == appends + 1
        && append_order_text_color(&navigation.page.layout, "Alpha")
               == 0x0000a9
        && append_order_text_color(&navigation.page.layout, "Beta")
               == 0x0000b3;
    if (!ok) fprintf(stderr, "module block: full=%zu appends=%zu a=%06x\n",
                     navigation.performance.full_relayouts,
                     navigation.performance.mutation_style_appends,
                     append_order_text_color(&navigation.page.layout, "Alpha"));
    ok = ok && append_order_matches_rebuild(&navigation, "module block");
    full = navigation.performance.full_relayouts;
    appends = navigation.performance.mutation_style_appends;
    /* A second reference to an applied sheet is a duplicate the ordered
       loader skips, and removing an applied sheet takes its rules away:
       both rebuild. Once the first reference is gone, the duplicate at the
       end of <head> applies there and wins again. */
    ok = ok && append_order_mutate(&navigation,
        "const again=document.createElement('link');again.rel='stylesheet';"
        "again.href='/one.css';document.head.appendChild(again)",
        "<duplicate-link>")
        && navigation.performance.full_relayouts == full + 1
        && navigation.performance.mutation_style_appends == appends
        && append_order_text_color(&navigation.page.layout, "Alpha")
               == 0x0000a9;
    ok = ok && append_order_mutate(&navigation,
        "document.getElementById('one').remove()", "<removed-link>")
        && navigation.performance.full_relayouts == full + 2
        && navigation.performance.mutation_style_appends == appends
        && append_order_text_color(&navigation.page.layout, "Alpha")
               == 0x0000a1;
    if (!ok) fprintf(stderr, "applied links: full=%zu appends=%zu a=%06x\n",
                     navigation.performance.full_relayouts,
                     navigation.performance.mutation_style_appends,
                     append_order_text_color(&navigation.page.layout, "Alpha"));
    if (ready) navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool svg_use_first_pixel(const LayoutDocument *layout,
                                unsigned char rgba[4])
{
    for (size_t i = 0; layout != NULL && i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (command->type != DRAW_IMAGE || command->image == NULL
            || command->image->pixels == NULL
            || command->image->width <= 0 || command->image->height <= 0)
            continue;
        const ImageResource *image = command->image;
        size_t at = ((size_t) (image->height / 2) * (size_t) image->width
                     + (size_t) (image->width / 2)) * 4u;
        memcpy(rgba, image->pixels + at, 4);
        return true;
    }
    return false;
}

/* Swapping an inline SVG icon (<use href>) re-rasterizes that SVG through
   the refresh lane; the stylesheet and every other image stay. */
static bool test_svg_use_swap_refreshes_without_rebuild(void)
{
    static const char html[] =
        "<!doctype html><title>Icon swap</title><body>"
        "<svg width=16 height=16 viewBox='0 0 16 16'><defs>"
        "<symbol id=red viewBox='0 0 16 16'><rect width=16 height=16 "
        "fill='#ff0000'/></symbol>"
        "<symbol id=green viewBox='0 0 16 16'><rect width=16 height=16 "
        "fill='#00ff00'/></symbol></defs>"
        "<use id=icon href='#red'/></svg><p>Icon</p></body>";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    BrowserSession browser = {0};
    NavigationSession navigation = {0};
    bool browser_ready = installed
        && browser_session_init(&browser, &budget, 64 * 1024);
    bool ready = browser_ready && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_attach_browser_session(&navigation, &browser);
        navigation_enable_scripts(&navigation, 4 * MIB, 1000);
        navigation_enable_external_resources(
            &navigation, 16, 64 * 1024, 16 * 1024,
            16, 64 * 1024, 64 * 1024, 256 * 1024, 1000);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool ok = ready && navigation_commit_html(
        &navigation, generation, "https://icon-swap.test/document", html,
        sizeof(html) - 1, 480, NULL, NULL, true);
    unsigned char before[4] = {0}, after[4] = {0};
    ok = ok && svg_use_first_pixel(&navigation.page.layout, before)
        && before[0] > 200 && before[1] < 50;
    size_t full = navigation.performance.full_relayouts;
    size_t rebuilds = navigation.performance.mutation_resource_rebuilds;
    ok = ok && append_order_mutate(&navigation,
        "document.getElementById('icon').setAttribute('href','#green')",
        "<icon-swap>");
    ok = ok && navigation.performance.full_relayouts == full
        && navigation.performance.mutation_resource_rebuilds == rebuilds
        && svg_use_first_pixel(&navigation.page.layout, after)
        && after[0] < 50 && after[1] > 200;
    if (!ok) fprintf(stderr, "icon swap: full=%zu rebuilds=%zu before=%u,%u "
                     "after=%u,%u\n", navigation.performance.full_relayouts,
                     navigation.performance.mutation_resource_rebuilds,
                     before[0], before[1], after[0], after[1]);
    if (ready) navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

/* An SVG drawn without what a <use> names is drawn again once the page adds
   an element with that id, and not for other content. */
static bool test_svg_use_draws_when_its_target_arrives(void)
{
    static const char html[] =
        "<!doctype html><title>Late sprite</title><body>"
        "<svg width=16 height=16 viewBox='0 0 16 16'>"
        "<rect width=16 height=16 fill='#ff0000'/>"
        "<use href='#late'/></svg><p id=p>Icon</p></body>";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    BrowserSession browser = {0};
    NavigationSession navigation = {0};
    bool browser_ready = installed
        && browser_session_init(&browser, &budget, 64 * 1024);
    bool ready = browser_ready && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_attach_browser_session(&navigation, &browser);
        navigation_enable_scripts(&navigation, 4 * MIB, 1000);
        navigation_enable_external_resources(
            &navigation, 16, 64 * 1024, 16 * 1024,
            16, 64 * 1024, 64 * 1024, 256 * 1024, 1000);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool ok = ready && navigation_commit_html(
        &navigation, generation, "https://late-sprite.test/document", html,
        sizeof(html) - 1, 480, NULL, NULL, true);
    unsigned char before[4] = {0}, after[4] = {0};
    ok = ok && svg_use_first_pixel(&navigation.page.layout, before)
        && before[0] > 200 && before[1] < 50;
    size_t full = navigation.performance.full_relayouts;
    size_t rebuilds = navigation.performance.mutation_resource_rebuilds;
    ok = ok && append_order_mutate(&navigation,
        "document.getElementById('p').innerHTML='<b id=late2>x</b>'",
        "<late-sprite>")
        && svg_use_first_pixel(&navigation.page.layout, before)
        && before[0] > 200 && before[1] < 50
        && append_order_mutate(&navigation,
        "var d=document.createElement('div');d.innerHTML='<svg width=0 "
        "height=0><symbol id=late><rect width=16 height=16 fill=\\'#0f0\\'/>"
        "</symbol></svg>';document.body.appendChild(d)",
        "<late-sprite>");
    ok = ok && navigation.performance.full_relayouts == full
        && navigation.performance.mutation_resource_rebuilds == rebuilds
        && svg_use_first_pixel(&navigation.page.layout, after)
        && after[0] < 50 && after[1] > 200;
    if (!ok) fprintf(stderr, "late sprite: full=%zu rebuilds=%zu before=%u,%u "
                     "after=%u,%u\n", navigation.performance.full_relayouts,
                     navigation.performance.mutation_resource_rebuilds,
                     before[0], before[1], after[0], after[1]);
    if (ready) navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

/* An inline SVG in a box of another size: without a viewBox it keeps its
   scale and is cut, shows more, or shows what overflows it; with one it
   keeps its ratio. Lengths in percent are of the box layout gave it. */
static bool test_inline_svg_meets_its_box(void)
{
#define BARS "<rect width=8 height=8 fill='#0f0'/>" \
             "<rect x=30 width=10 height=8 fill='#00f'/>"
    static const struct {
        const char *svg;
        int x, width, height;
        /* A place in the painted picture, and the color there. */
        int at_x, at_y;
        uint8_t color[4];
    } cases[] = {
        {"width=80 height=8>" BARS, 0, 80, 8, 35, 4, {0, 0, 255, 255}},
        {"width=80 height=8 style='max-width:100%'>" BARS, 0, 40, 8, 35, 4,
         {0, 0, 255, 255}},
        {"width='100%' height=8>" BARS, 0, 40, 8, 35, 4, {0, 0, 255, 255}},
        {"width='100%' height=8><rect x='50%' width='50%' height=8 "
         "fill='#0f0'/>", 0, 40, 8, 25, 4, {0, 255, 0, 255}},
        {"width=20>" BARS, 0, 20, 150, 4, 4, {0, 255, 0, 255}},
        /* The 8x8 picture itself, in the middle of the box. */
        {"viewBox='0 0 8 8' style='width:100%;height:8px'>" BARS,
         0, 40, 8, 4, 4, {0, 255, 0, 255}},
        {"viewBox='0 0 8 8' width='100%' height=8 "
         "preserveAspectRatio='xMinYMid'>" BARS, 0, 40, 8, 4, 4,
         {0, 255, 0, 255}},
        {"width=8 height=8 style='overflow:visible'><rect x=-4 width=20 "
         "height=8 fill='#00f'/>", -4, 20, 8, 18, 4, {0, 0, 255, 255}},
    };
#undef BARS
    char html[4096];
    size_t used = (size_t) snprintf(html, sizeof(html),
        "<!doctype html><meta name=viewport content='width=device-width'>"
        "<title>Boxes</title><style>div{margin-left:50px;"
        "width:40px;line-height:0}.z{width:0;height:0}</style><body>"
        "<svg width=0 height=0><rect width=9 height=9 /></svg>"
        "<svg class=z><symbol id=q><path d='M0 0h1'/></symbol></svg>"
        "<svg width=0 height=0 viewBox='0 0 9 9'><rect width=9 height=9 />"
        "</svg>");
    size_t count = sizeof(cases) / sizeof(cases[0]);
    for (size_t i = 0; i < count; i++)
        used += (size_t) snprintf(html + used, sizeof(html) - used,
                                  "<div><svg id=s%zu %s</svg></div>", i,
                                  cases[i].svg);
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    BrowserSession browser = {0};
    NavigationSession navigation = {0};
    bool browser_ready = installed
        && browser_session_init(&browser, &budget, 64 * 1024);
    bool ready = browser_ready && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_attach_browser_session(&navigation, &browser);
        navigation_enable_external_resources(
            &navigation, 16, 64 * 1024, 16 * 1024,
            16, 64 * 1024, 64 * 1024, 256 * 1024, 1000);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool ok = ready && navigation_commit_html(
        &navigation, generation, "https://svg-boxes.test/document", html,
        used, 480, NULL, NULL, false);
    const LayoutDocument *layout = &navigation.page.layout;
    /* Where symbols are kept takes no room and shows nothing. */
    for (size_t c = 0; ok && c < layout->count; c++) {
        size_t length = 0;
        const DrawCommand *command = &layout->commands[c];
        ok = command->type != DRAW_IMAGE || command->image == NULL
            || document_attribute(command->image->node, "id", &length) != NULL;
        if (!ok) fprintf(stderr, "svg boxes: an empty one is drawn\n");
    }
    ok = ok && layout->height < 400;
    for (size_t i = 0; ok && i < count; i++) {
        char id[8];
        snprintf(id, sizeof(id), "s%zu", i);
        const DrawCommand *command = NULL;
        for (size_t c = 0; c < layout->count && command == NULL; c++) {
            if (layout->commands[c].type != DRAW_IMAGE
                || layout->commands[c].image == NULL) continue;
            size_t length = 0;
            const char *name = document_attribute(
                layout->commands[c].image->node, "id", &length);
            if (name != NULL && length == strlen(id)
                && memcmp(name, id, length) == 0)
                command = &layout->commands[c];
        }
        const ImageResource *image = command == NULL ? NULL : command->image;
        bool own = image != NULL
            && command->image_fit != LAYOUT_IMAGE_FIT_STRETCH;
        bool fits = image != NULL && image->pixels != NULL
            && command->x == 58 + cases[i].x
            && command->width == cases[i].width
            && command->height == cases[i].height
            && (own || (image->width == command->width
                        && image->height == command->height));
        const uint8_t *pixel = !fits ? NULL : image->pixels
            + ((size_t) cases[i].at_y * (size_t) image->width
               + (size_t) cases[i].at_x) * 4u;
        if (pixel == NULL || memcmp(pixel, cases[i].color, 4) != 0) {
            fprintf(stderr, "svg box %zu: %d %dx%d fit=%u raster=%dx%d "
                    "pixel=%u,%u,%u,%u\n", i, command ? command->x : -1,
                    command ? command->width : 0,
                    command ? command->height : 0,
                    command ? command->image_fit : 0u,
                    image ? image->width : 0, image ? image->height : 0,
                    pixel ? pixel[0] : 0u, pixel ? pixel[1] : 0u,
                    pixel ? pixel[2] : 0u, pixel ? pixel[3] : 0u);
            ok = false;
        }
    }
    if (ready) navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static int image_tier_image_width(const LayoutDocument *layout)
{
    for (size_t i = 0; layout != NULL && i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (command->type == DRAW_IMAGE && command->image != NULL)
            return command->image->width;
    }
    return -1;
}

/* Image-only resource changes re-derive the image table alone: the sheet,
   its external CSS and stylesheet events stay. A journal that overflowed
   takes the same lane when the stylesheet part of the resource fingerprint
   is unchanged, and the full rebuild when it is not. */
static bool test_image_only_changes_rebuild_images_alone(void)
{
#define IMAGE_TIER_ONE "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAAB" \
    "CAYAAAAfFcSJAAAADUlEQVR4nGP4z8DwHwAFAAH/iZk9HQAAAABJRU5ErkJggg=="
#define IMAGE_TIER_TWO "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAIAAAAC" \
    "CAYAAABytg0kAAAAEUlEQVR4nGP4z8DwH4QZYAwAR8oH+WdZbrcAAAAASUVORK5CYII="
    char html[32768];
    int used = snprintf(html, sizeof(html),
        "<!doctype html><title>Image tier</title>"
        "<style>p{color:#102030}.hot{color:#405060}</style><body>"
        "<div id=box><span>Kept</span><img id=gone src='" IMAGE_TIER_ONE
        "'></div><img id=pic src='" IMAGE_TIER_ONE "'>"
        "<svg width=8 height=8><rect width=8 height=8 fill='#00ff00'/></svg>"
        "<p id=last>Last</p>");
    /* More rows than the journal holds, so one turn can overflow it. */
    for (int i = 0; used > 0
                    && i < (int) SCRIPT_MUTATION_JOURNAL_LIMIT + 60; i++) {
        used += snprintf(html + used, sizeof(html) - (size_t) used,
                         "<p class=row>Row%d</p>", i);
    }
    Budget budget;
    budget_init(&budget, 24 * MIB);
    bool installed = budget_install_lexbor(&budget);
    BrowserSession browser = {0};
    NavigationSession navigation = {0};
    bool browser_ready = installed
        && browser_session_init(&browser, &budget, 64 * 1024);
    bool ready = browser_ready && used > 0 && (size_t) used < sizeof(html)
        && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_attach_browser_session(&navigation, &browser);
        navigation_enable_scripts(&navigation, 4 * MIB, 1000);
        navigation_enable_external_resources(
            &navigation, 16, 64 * 1024, 16 * 1024,
            16, 64 * 1024, 64 * 1024, 256 * 1024, 1000);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool ok = ready && navigation_commit_html(
        &navigation, generation, "https://image-tier.test/document", html,
        (size_t) used, 480, NULL, NULL, true);
    ok = ok && navigation.page.images.count == 3;
    size_t full = navigation.performance.full_relayouts;
    size_t tiers = navigation.performance.mutation_image_rebuilds;
    /* Removing an image-bearing subtree. The unchanged SVG keeps its
       raster: the rebuilt table takes it over instead of rasterizing. So
       does the picture that stays, which is not requested again. */
    lxb_dom_node_t *pic = !ok ? NULL : test_find_id(
        lxb_dom_interface_node(navigation.page.document.html), "pic");
    const ImageResource *picture = pic == NULL ? NULL
        : images_find_node(&navigation.page.images, pic);
    const unsigned char *pixels = picture == NULL ? NULL : picture->pixels;
    ok = ok && pixels != NULL && append_order_mutate(&navigation,
        "document.getElementById('box').remove()", "<image-removal>")
        && navigation.performance.full_relayouts == full
        && navigation.performance.mutation_image_rebuilds == tiers + 1
        && navigation.page.images.count == 2
        && navigation.page.images.stats.inline_svg_refresh_reused == 1
        && navigation.page.images.stats.inline_svg_rasterized == 0
        && (picture = images_find_node(&navigation.page.images, pic)) != NULL
        && picture->pixels == pixels;
    if (!ok) fprintf(stderr, "image removal: full=%zu tiers=%zu images=%zu "
                     "svg=%zu/%zu\n",
                     navigation.performance.full_relayouts,
                     navigation.performance.mutation_image_rebuilds,
                     navigation.page.images.count,
                     navigation.page.images.stats.inline_svg_refresh_reused,
                     navigation.page.images.stats.inline_svg_rasterized);
    ok = ok && append_order_matches_rebuild(&navigation, "image removal");
    /* 600 distinct changes in one turn (a component page's batch of promise
       jobs commits about that many) still fit the journal: no overflow, no
       image rebuild. */
    size_t overflows = navigation.performance.mutation_journal_overflows;
    tiers = navigation.performance.mutation_image_rebuilds;
    ok = ok && append_order_mutate(&navigation,
        "document.querySelectorAll('.row').forEach((p,i)=>"
        "{if(i<600)p.setAttribute('data-k',String(i));})", "<journal-600>")
        && navigation.performance.mutation_journal_overflows == overflows
        && navigation.performance.mutation_image_rebuilds == tiers;
    if (!ok) fprintf(stderr, "journal 600: overflows=%zu tiers=%zu\n",
                     navigation.performance.mutation_journal_overflows,
                     navigation.performance.mutation_image_rebuilds);
    full = navigation.performance.full_relayouts;
    tiers = navigation.performance.mutation_image_rebuilds;
    /* More distinct changes than the journal holds, one of them an image
       source: the refresh lane cannot name every node, the image table is
       re-derived. */
    ok = ok && append_order_mutate(&navigation,
        "document.querySelectorAll('.row').forEach((p,i)=>"
        "p.setAttribute('data-n',String(i)));"
        "document.getElementById('pic').src='" IMAGE_TIER_TWO "'",
        "<overflow-image>")
        && navigation.performance.mutation_journal_overflows != 0
        && navigation.performance.full_relayouts == full
        && navigation.performance.mutation_image_rebuilds == tiers + 1
        && image_tier_image_width(&navigation.page.layout) == 2;
    if (!ok) fprintf(stderr, "overflow image: overflows=%zu full=%zu "
                     "tiers=%zu width=%d\n",
                     navigation.performance.mutation_journal_overflows,
                     navigation.performance.full_relayouts,
                     navigation.performance.mutation_image_rebuilds,
                     image_tier_image_width(&navigation.page.layout));
    ok = ok && append_order_matches_rebuild(&navigation, "overflow image");
    full = navigation.performance.full_relayouts;
    tiers = navigation.performance.mutation_image_rebuilds;
    /* An overflowed turn of plain class changes stays a fast relayout, and
       restyles the subtree its unrecorded changes fell in rather than
       resetting the reuse cache. */
    size_t resets = navigation.performance.layout_reuse_full_resets;
    ok = ok && append_order_mutate(&navigation,
        "document.querySelectorAll('.row').forEach(p=>p.classList.add('hot'))",
        "<overflow-classes>")
        && navigation.performance.full_relayouts == full
        && navigation.performance.mutation_image_rebuilds == tiers
        && navigation.performance.layout_reuse_full_resets == resets
        && append_order_text_color(&navigation.page.layout, "Row170")
               == 0x405060
        && append_order_text_color(&navigation.page.layout, "Row300")
               == 0x405060;
    if (!ok) fprintf(stderr, "overflow classes: full=%zu resets=%zu/%zu\n",
                     navigation.performance.full_relayouts,
                     navigation.performance.layout_reuse_full_resets, resets);
    ok = ok && append_order_matches_rebuild(&navigation, "overflow classes");
    full = navigation.performance.full_relayouts;
    /* An overflowed turn that also edits a <style> rebuilds the sheet. */
    ok = ok && append_order_mutate(&navigation,
        "document.querySelectorAll('.row').forEach(p=>p.classList.remove('hot'));"
        "document.querySelector('style').textContent='p{color:#708090}'",
        "<overflow-style>")
        && navigation.performance.full_relayouts == full + 1
        && append_order_text_color(&navigation.page.layout, "Last")
               == 0x708090;
    if (!ok) fprintf(stderr, "overflow tail: full=%zu tiers=%zu last=%06x\n",
                     navigation.performance.full_relayouts,
                     navigation.performance.mutation_image_rebuilds,
                     append_order_text_color(&navigation.page.layout, "Last"));
    if (ready) navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
#undef IMAGE_TIER_ONE
#undef IMAGE_TIER_TWO
}

/* Re-applying an identical inline style, data-* or aria-* value is observed
   by MutationObserver but needs no relayout; a CSSOM-authorized style block
   rewritten through setAttribute is a real change (authorization moves). */
static bool test_identical_attribute_writes_need_no_relayout(void)
{
    static const char html[] =
        "<!doctype html><title>Same writes</title><body>"
        "<p id=t style='color:#111111' data-x=1 aria-label=a>Same</p>"
        "<p id=u>Other</p></body>";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 4);
    if (ready) navigation_enable_scripts(&navigation, 4 * MIB, 1000);
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool ok = ready && navigation_commit_html(
        &navigation, generation, "https://same-writes.test/document", html,
        sizeof(html) - 1, 480, NULL, NULL, true);
    ScriptResult result = {0};
    ok = ok && script_runtime_evaluate_diagnostic(navigation.page.runtime,
            "(()=>{const n=document.getElementById('t');"
            "const o=new MutationObserver(()=>{});"
            "o.observe(n,{attributes:true});"
            "for(let i=0;i<5;i++){n.setAttribute('style','color:#111111');"
            "n.setAttribute('data-x','1');n.setAttribute('aria-label','a');}"
            "pocSummary=String(o.takeRecords().length);o.disconnect();})()",
            "<identical-writes>", &result)
        && strcmp(result.summary, "15") == 0
        && !script_runtime_consume_relayout(navigation.page.runtime);
    if (!ok) fprintf(stderr, "identical writes: summary=%s error=%s\n",
                     result.summary, result.error);
    /* CSSOM authorizes the block; the same text through setAttribute
       revokes that, which a restrictive CSP could observe. */
    ok = ok && script_runtime_evaluate_diagnostic(navigation.page.runtime,
            "document.getElementById('u').style.color='#222222'",
            "<cssom-write>", &result)
        && script_runtime_consume_relayout(navigation.page.runtime)
        && navigation_relayout(&navigation)
        && script_runtime_evaluate_diagnostic(navigation.page.runtime,
            "(()=>{const u=document.getElementById('u');"
            "u.setAttribute('style',u.getAttribute('style'))})()",
            "<revoking-write>", &result)
        && script_runtime_consume_relayout(navigation.page.runtime)
        && navigation_relayout(&navigation);
    /* A different value is a change. */
    ok = ok && script_runtime_evaluate_diagnostic(navigation.page.runtime,
            "document.getElementById('t').setAttribute('style',"
            "'color:#333333')", "<changed-write>", &result)
        && script_runtime_consume_relayout(navigation.page.runtime)
        && navigation_relayout(&navigation)
        && append_order_text_color(&navigation.page.layout, "Same")
               == 0x333333;
    if (!ok) fprintf(stderr, "attribute writes: error=%s nav=%s\n",
                     result.error, navigation.last_error);
    if (ready) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_style_preload_event_promotion(void)
{
    static const char html[] =
        "<!doctype html><title>Preload promotion</title>"
        "<style>#probe{color:#010203}</style>"
        "<link id=pre rel=preload as=style href='/deferred.css'>"
        "<body><p id=probe>Visible answer</p><script>"
        "globalThis.preloadLoads=0;globalThis.preloadErrors=0;"
        "globalThis.pocSummary='preload:waiting';"
        "const pre=document.getElementById('pre');"
        "pre.addEventListener('error',()=>preloadErrors++);"
        "pre.addEventListener('load',()=>{preloadLoads++;"
        "const c=getComputedStyle(document.getElementById('probe')).color;"
        "if(pre.rel==='preload'){"
        "if(c==='rgb(18, 52, 86)')throw Error('preload applied early');"
        "pre.rel='stylesheet';pocSummary='preload:promoted';}"
        "else pocSummary=c==='rgb(18, 52, 86)'&&preloadLoads===2"
        "?'preload:ready':'preload:bad-second:'+c;});</script></body>";
    static const unsigned char css[] = "#probe{color:#123456}";
    static const unsigned char late_css[] = "#late{color:#654321}";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    BrowserSession browser = {0};
    NavigationSession navigation = {0};
    bool browser_ready = installed
        && browser_session_init(&browser, &budget, 64 * 1024);
    bool ready = browser_ready && put_stylesheet_cache(
        &browser, "https://style-preload.test/document",
        "https://style-preload.test/deferred.css", css, sizeof(css) - 1)
        && put_stylesheet_cache(
            &browser, "https://style-preload.test/document",
            "https://style-preload.test/late.css", late_css,
            sizeof(late_css) - 1)
        && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_attach_browser_session(&navigation, &browser);
        navigation_enable_scripts(&navigation, 4 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 32 * 1024, 16 * 1024, 1000);
        navigation_enable_external_resources(
            &navigation, 16, 64 * 1024, 16 * 1024,
            1, 16 * 1024, 16 * 1024, 64 * 1024, 1000);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool ok = ready && navigation_commit_html(
        &navigation, generation, "https://style-preload.test/document",
        html, sizeof(html) - 1, 480, NULL, NULL, true);
    for (size_t i = 0; ok && i < 8; i++)
        ok = navigation_advance_runtime(&navigation, 16, 8);
    ScriptResult result = {0};
    ok = ok && script_runtime_evaluate_diagnostic(navigation.page.runtime,
        "pocSummary=pocSummary+':'+preloadLoads+':'+preloadErrors",
        "<preload-promotion-result>", &result)
        && strcmp(result.summary, "preload:ready:2:0") == 0
        && navigation.page.stylesheet_event_count == 1;
    if (!ok) fprintf(stderr, "preload promotion summary=%s error=%s nav=%s\n",
                    result.summary, result.error, navigation.last_error);
    static const char dynamic[] =
        "globalThis.dynamicLoads=0;globalThis.dynamicErrors=0;"
        "globalThis.dynamicUnexpected=0;globalThis.dynamicApplied=false;"
        "const late=document.createElement('p');late.id='late';"
        "late.textContent='Late';document.body.appendChild(late);"
        "function preload(id,href){const l=document.createElement('link');"
        "l.id=id;l.rel='preload';l.as='style';l.href=href;return l;}"
        "const a=preload('a','/late.css');"
        "a.addEventListener('load',()=>{dynamicLoads++;"
        "if(getComputedStyle(late).color==='rgb(101, 67, 33)')"
        "dynamicUnexpected++;"
        "const b=document.createElement('link');b.rel='stylesheet';"
        "b.href='/late.css';b.addEventListener('load',()=>{dynamicLoads++;"
        "dynamicApplied=getComputedStyle(late).color==='rgb(101, 67, 33)';});"
        "document.head.appendChild(b);});document.head.appendChild(a);"
        "const bad=preload('bad','/late.css');"
        "bad.setAttribute('integrity',"
        "'sha256-AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=');"
        "bad.addEventListener('error',()=>dynamicErrors++);"
        "bad.addEventListener('load',()=>dynamicUnexpected++);"
        "document.head.appendChild(bad);"
        "const hidden=preload('hidden','/late.css');"
        "hidden.setAttribute('media','not all');"
        "hidden.addEventListener('load',()=>dynamicUnexpected++);"
        "hidden.addEventListener('error',()=>dynamicUnexpected++);"
        "document.head.appendChild(hidden);"
        "const invalid=preload('invalid','http://[bad');"
        "invalid.addEventListener('error',()=>dynamicErrors++);"
        "invalid.addEventListener('load',()=>dynamicUnexpected++);"
        "document.head.appendChild(invalid);";
    ok = ok && script_runtime_evaluate_diagnostic(navigation.page.runtime,
        dynamic, "<dynamic-style-preloads>", &result);
    for (size_t i = 0; ok && i < 10; i++)
        ok = navigation_advance_runtime(&navigation, 16, 8);
    memset(&result, 0, sizeof(result));
    ok = ok && script_runtime_evaluate_diagnostic(navigation.page.runtime,
        "pocSummary='dynamic:'+dynamicLoads+':'+dynamicErrors+':'"
        "+dynamicUnexpected+':'+dynamicApplied",
        "<dynamic-preload-result>", &result)
        && strcmp(result.summary, "dynamic:2:2:0:true") == 0;
    if (!ok) fprintf(stderr, "dynamic preload summary=%s error=%s nav=%s\n",
                    result.summary, result.error, navigation.last_error);
    /* One actual response slot is enough for compatible preload+stylesheet
       links. A preload must not consume the quota and suppress active CSS. */
    navigation_enable_external_resources(
        &navigation, 1, 64 * 1024, 16 * 1024,
        1, 16 * 1024, 16 * 1024, 64 * 1024, 1000);
    static const char promoted_html[] =
        "<!doctype html><link rel=preload as=style href='/deferred.css'>"
        "<link rel=stylesheet href='/deferred.css'>"
        "<body><p id=probe>Shared response</p></body>";
    generation = navigation_begin(&navigation);
    ok = ok && navigation_commit_html(&navigation, generation,
        "https://style-preload.test/document", promoted_html,
        sizeof(promoted_html) - 1, 480, NULL, NULL, true);
    memset(&result, 0, sizeof(result));
    ok = ok && script_runtime_evaluate_diagnostic(navigation.page.runtime,
        "pocSummary=getComputedStyle(document.getElementById('probe')).color",
        "<preload-single-slot>", &result)
        && strcmp(result.summary, "rgb(18, 52, 86)") == 0
        && navigation.page.external_stylesheets.attempted == 1;
    if (!ok) fprintf(stderr, "preload single-slot summary=%s attempts=%zu\n",
                    result.summary,
                    navigation.page.external_stylesheets.attempted);
    if (ready) navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

/* The common deferred-stylesheet idiom: a parser-inserted sheet with a
   non-matching media list whose onload attribute switches it to "all". The
   sheet is fetched although its media does not match, so its load event
   must fire and the swapped media must apply its rules. Here the deferred
   sheet is what makes a late-appended click-through overlay fixed; without
   it the overlay's button was laid out after the whole (tall) document. The
   print sheet uses the bare `if(media!='all')media='all'` form, which
   resolves `media` through the handler's element scope. */
static bool test_deferred_media_stylesheet_onload_swap(void)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0}#feed{height:4000px}</style>"
        "<link id=late rel=stylesheet href='/deferred.css' media=none "
        "onload=\"loads++;this.media='all'\">"
        "<link id=prn rel=stylesheet href='/print.css' media=print "
        "onload=\"loads++;if(media!='all')media='all'\">"
        "<script>globalThis.loads=0;</script>"
        "<body><a href='/first'>First</a><div id=feed>Feed</div>"
        "<p id=other>Other</p>"
        "<div id=gate><div class=card><p>Notice</p>"
        "<button id=enter>Continue</button></div></div></body>";
    static const unsigned char css[] =
        "#gate{position:fixed;top:0;left:0;width:100%;height:100%;"
        "overflow-y:auto;color:#123456}";
    static const unsigned char print_css[] = "#other{color:#654321}";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    BrowserSession browser = {0};
    NavigationSession navigation = {0};
    bool browser_ready = installed
        && browser_session_init(&browser, &budget, 64 * 1024);
    bool ready = browser_ready && put_stylesheet_cache(
        &browser, "https://deferred-style.test/document",
        "https://deferred-style.test/deferred.css", css, sizeof(css) - 1)
        && put_stylesheet_cache(
            &browser, "https://deferred-style.test/document",
            "https://deferred-style.test/print.css", print_css,
            sizeof(print_css) - 1)
        && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_attach_browser_session(&navigation, &browser);
        navigation_enable_scripts(&navigation, 4 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 32 * 1024, 16 * 1024, 1000);
        navigation_enable_external_resources(
            &navigation, 16, 64 * 1024, 16 * 1024,
            1, 16 * 1024, 16 * 1024, 64 * 1024, 1000);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool ok = ready && navigation_commit_html(
        &navigation, generation, "https://deferred-style.test/document",
        html, sizeof(html) - 1, 480, NULL, NULL, true);
    for (size_t i = 0; ok && i < 8; i++)
        ok = navigation_advance_runtime(&navigation, 16, 8);
    ScriptResult result = {0};
    ok = ok && script_runtime_evaluate_diagnostic(navigation.page.runtime,
        "const gate=document.getElementById('gate');"
        "const enter=document.getElementById('enter').getBoundingClientRect();"
        "pocSummary=loads+':'+document.getElementById('late').media+':'"
        "+getComputedStyle(gate).position+':'+getComputedStyle(gate).color+':'"
        "+getComputedStyle(document.getElementById('other')).color+':'"
        "+(enter.top>=0&&enter.bottom<=innerHeight)",
        "<deferred-media-result>", &result);
    bool expected = ok && strcmp(result.summary,
        "2:all:fixed:rgb(18, 52, 86):rgb(101, 67, 33):true") == 0;
    if (!expected) fprintf(stderr,
        "deferred media summary=%s error=%s nav=%s events=%zu\n",
        result.summary, result.error, navigation.last_error,
        navigation.performance.stylesheet_event_dispatches);
    if (ready) navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return expected && clean;
}

/* One committed page under the given stylesheet admission limits. Every
   response is served from the HTTP cache, so nothing reaches the network. */
static bool style_preload_lane_case(
    const char *label, const char *html, size_t count, size_t total,
    size_t single, const char *probe, const char *other,
    ExternalStylesheetStats *stats, size_t *retained_hits)
{
    static const char *const urls[] = {
        "https://style-preload.test/p1.css",
        "https://style-preload.test/p2.css",
        "https://style-preload.test/p3.css",
        "https://style-preload.test/real.css",
        "https://style-preload.test/deferred.css"
    };
    /* p1 is 45 bytes and real is 60, so neither alone reaches a 100-byte
       aggregate while both together exceed it. */
    static const char *const bodies[] = {
        "#p1{color:#000001}/* preload-only padding */",
        "#p2{color:#000002}",
        "#other{color:#0a0b0c}",
        "#probe{color:#123456}/* the page's active stylesheet body */",
        "#probe{color:#123456}"
    };
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    BrowserSession browser = {0};
    NavigationSession navigation = {0};
    bool browser_ready = installed
        && browser_session_init(&browser, &budget, 64 * 1024);
    bool ready = browser_ready;
    for (size_t i = 0; ready && i < sizeof(urls) / sizeof(urls[0]); i++)
        ready = put_stylesheet_cache(
            &browser, "https://style-preload.test/document", urls[i],
            (const unsigned char *) bodies[i], strlen(bodies[i]));
    ready = ready && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_attach_browser_session(&navigation, &browser);
        navigation_enable_scripts(&navigation, 4 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 32 * 1024, 16 * 1024, 1000);
        navigation_enable_external_resources(
            &navigation, count, total, single,
            1, 16 * 1024, 16 * 1024, 64 * 1024, 1000);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool ok = ready && navigation_commit_html(
        &navigation, generation, "https://style-preload.test/document",
        html, strlen(html), 480, NULL, NULL, true);
    ScriptResult result = {0};
    ok = ok && script_runtime_evaluate_diagnostic(navigation.page.runtime,
        "pocSummary=getComputedStyle(document.getElementById('probe')).color"
        "+'|'+getComputedStyle(document.getElementById('other')).color",
        "<style-preload-lane>", &result);
    char expected[96];
    snprintf(expected, sizeof(expected), "%s|%s", probe, other);
    bool matched = ok && strcmp(result.summary, expected) == 0;
    if (ok) {
        *stats = navigation.page.external_stylesheets;
        *retained_hits = navigation.page.stylesheet_resources
            .retained_body_hits;
    }
    if (!matched)
        fprintf(stderr, "style preload lane %s: summary=%s want=%s "
                "attempted=%zu bytes=%zu preloads=%zu/%zu skipped=%zu "
                "error=%s nav=%s\n", label, result.summary, expected,
                navigation.page.external_stylesheets.attempted,
                navigation.page.external_stylesheets.bytes,
                navigation.page.external_stylesheets.preload_attempted,
                navigation.page.external_stylesheets.preload_bytes,
                navigation.page.external_stylesheets.skipped_limit,
                result.error, navigation.last_error);
    if (ready) navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return matched && clean;
}

/* Style preloads are optional hints. They must never cost an active
   stylesheet its admission, and a matching active link consumes the
   preloaded response instead of fetching and charging it again. */
static bool test_style_preloads_never_crowd_out_stylesheets(void)
{
    ExternalStylesheetStats stats;
    size_t retained = 0;
    /* Count: two slots, three earlier preloads. A preload refused by its own
       allowance must not mark its URL failed for the active link either. */
    bool ok = style_preload_lane_case("count",
        "<!doctype html>"
        "<link rel=preload as=style href='/p1.css'>"
        "<link rel=preload as=style href='/p2.css'>"
        "<link rel=preload as=style href='/p3.css'>"
        "<link rel=stylesheet href='/p3.css'>"
        "<link rel=stylesheet href='/real.css'>"
        "<body><p id=probe>A</p><p id=other>B</p></body>",
        2, 64 * 1024, 16 * 1024, "rgb(18, 52, 86)", "rgb(10, 11, 12)",
        &stats, &retained);
    /* Bytes: the preload (45) and the active sheet (60) each fit a 100-byte
       aggregate; only a shared lane refuses the active sheet. */
    ok = style_preload_lane_case("bytes",
        "<!doctype html>"
        "<link rel=preload as=style href='/p1.css'>"
        "<link rel=stylesheet href='/real.css'>"
        "<body><p id=probe>A</p><p id=other>B</p></body>",
        16, 100, 100, "rgb(18, 52, 86)", "rgb(0, 0, 0)",
        &stats, &retained) && ok;
    ok = ok && stats.bytes == 60;
    /* Reuse after the preload settled in an earlier batch: one slot is
       enough, the retained body is replayed, and the response is charged
       once, to the active lane. */
    ok = style_preload_lane_case("reuse",
        "<!doctype html>"
        "<link rel=preload as=style href='/deferred.css'>"
        "<style>#other{color:#0a0b0c}</style>"
        "<link rel=stylesheet href='/deferred.css'>"
        "<body><p id=probe>A</p><p id=other>B</p></body>",
        1, 64 * 1024, 16 * 1024, "rgb(18, 52, 86)", "rgb(10, 11, 12)",
        &stats, &retained) && ok;
    ok = ok && stats.attempted == 1 && stats.bytes == 21
        && stats.preload_attempted == 0 && stats.preload_bytes == 0
        && retained >= 1;
    if (!ok)
        fprintf(stderr, "style preload reuse attempted=%zu bytes=%zu "
                "preloads=%zu/%zu retained=%zu\n", stats.attempted,
                stats.bytes, stats.preload_attempted, stats.preload_bytes,
                retained);
    /* Queued promotion: the same accounting when both links share a batch. */
    bool queued = style_preload_lane_case("queued",
        "<!doctype html>"
        "<link rel=preload as=style href='/deferred.css'>"
        "<link rel=stylesheet href='/deferred.css'>"
        "<body><p id=probe>A</p><p id=other>B</p></body>",
        1, 64 * 1024, 16 * 1024, "rgb(18, 52, 86)", "rgb(0, 0, 0)",
        &stats, &retained)
        && stats.attempted == 1 && stats.bytes == 21
        && stats.preload_attempted == 0 && stats.preload_bytes == 0;
    if (!queued)
        fprintf(stderr, "style preload queued attempted=%zu bytes=%zu "
                "preloads=%zu/%zu\n", stats.attempted, stats.bytes,
                stats.preload_attempted, stats.preload_bytes);
    return ok && queued;
}

/* A sheet that joins the page's in place reports in a later task. */
static bool relayout_with_sheet_events(NavigationSession *navigation)
{
    return navigation_relayout(navigation)
        && navigation_advance_runtime(navigation, 2, 4)
        && navigation_advance_runtime(navigation, 2, 4);
}

static bool test_dynamic_stylesheet_event_rescan_is_reentrant_safe(void)
{
    static const char html[] =
        "<!doctype html><title>Style event rescan</title><body>READY</body>";
    static const unsigned char one_css[] = "body{color:#123456}";
    static const unsigned char two_css[] = "body{display:flex}";
    static const char install[] =
        "globalThis.pocSummary='style-rescan:pending';"
        "const second=document.createElement('link');"
        "second.rel='stylesheet';second.href='/two.css';"
        "second.addEventListener('load',()=>pocSummary='style-rescan:stale');"
        "const first=document.createElement('link');"
        "first.rel='stylesheet';first.href='/one.css';"
        "first.addEventListener('load',()=>{pocSummary='style-rescan:ok';"
        "document.head.innerHTML=''}) ;document.head.append(first,second)";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    BrowserSession browser = {0};
    NavigationSession navigation = {0};
    bool browser_ready = lexbor_installed
        && browser_session_init(&browser, &budget, 64 * 1024);
    bool navigation_ready = browser_ready
        && put_stylesheet_cache(
            &browser, "https://style-event.test/document",
            "https://style-event.test/one.css",
            one_css, sizeof(one_css) - 1)
        && put_stylesheet_cache(
            &browser, "https://style-event.test/document",
            "https://style-event.test/two.css",
            two_css, sizeof(two_css) - 1)
        && navigation_init(&navigation, &budget, 4);
    if (navigation_ready) {
        navigation_attach_browser_session(&navigation, &browser);
        navigation_enable_scripts(
            &navigation, 2 * MIB + 192u * 1024u, 1000);
        navigation_enable_external_resources(
            &navigation, 4, 64 * 1024, 16 * 1024,
            1, 16 * 1024, 16 * 1024, 64 * 1024, 1000);
    }
    uint64_t generation = navigation_ready ? navigation_begin(&navigation) : 0;
    bool committed = navigation_ready && navigation_commit_html(
        &navigation, generation, "https://style-event.test/document",
        html, sizeof(html) - 1, 480, NULL, NULL, true);
    ScriptResult diagnostic = {0};
    size_t events_before = navigation.page.script_result.events_dispatched;
    bool ok = committed
        && script_runtime_evaluate_diagnostic(
            navigation.page.runtime, install, "<style-event-rescan>",
            &diagnostic)
        && relayout_with_sheet_events(&navigation)
        /* Emptying the head took both sheets away again. */
        && strcmp(navigation.page.script_result.summary,
                  "style-rescan:ok") == 0
        && navigation.page.external_stylesheets.loaded == 0
        && navigation.page.script_result.events_dispatched
               == events_before + 1;
    if (navigation_ready) navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_stylesheet_event_microtask_exception_is_nonfatal(void)
{
    static const char html[] =
        "<!doctype html><title>Style event exception</title><body>READY</body>";
    static const unsigned char css[] = "body{color:#123456}";
    static const char install[] =
        "globalThis.pocSummary='style-job:pending';"
        "const link=document.createElement('link');"
        "link.rel='stylesheet';link.href='/author.css';"
        "link.addEventListener('load',()=>{"
        "pocSummary='style-job:handled';"
        "queueMicrotask(()=>{throw new Error('author style microtask')})});"
        "document.head.append(link)";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    BrowserSession browser = {0};
    NavigationSession navigation = {0};
    bool browser_ready = lexbor_installed
        && browser_session_init(&browser, &budget, 64 * 1024);
    bool navigation_ready = browser_ready
        && put_stylesheet_cache(
            &browser, "https://style-job.test/document",
            "https://style-job.test/author.css",
            css, sizeof(css) - 1)
        && navigation_init(&navigation, &budget, 4);
    if (navigation_ready) {
        navigation_attach_browser_session(&navigation, &browser);
        navigation_enable_scripts(
            &navigation, 2 * MIB + 192u * 1024u, 1000);
        navigation_enable_external_resources(
            &navigation, 4, 64 * 1024, 16 * 1024,
            1, 16 * 1024, 16 * 1024, 64 * 1024, 1000);
    }
    uint64_t generation = navigation_ready ? navigation_begin(&navigation) : 0;
    bool committed = navigation_ready && navigation_commit_html(
        &navigation, generation, "https://style-job.test/document",
        html, sizeof(html) - 1, 480, NULL, NULL, true);
    ScriptResult diagnostic = {0};
    bool ok = committed
        && script_runtime_evaluate_diagnostic(
            navigation.page.runtime, install, "<style-job-install>",
            &diagnostic)
        && relayout_with_sheet_events(&navigation)
        && navigation.page.loaded
        && strcmp(navigation.page.script_result.summary,
                  "style-job:handled") == 0
        && navigation.page.external_stylesheets.loaded == 1
        && navigation.page.external_stylesheets.cache_hits == 1
        && strstr(navigation.page.script_result.error,
                  "author style microtask") != NULL;
    if (navigation_ready) navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_dynamic_stylesheet_href_base_and_reinsert_lifecycle(void)
{
    static const char html[] =
        "<!doctype html><base href='https://assets.style-event.test/nested/'>"
        "<title>Style lifecycle</title><body>READY</body>";
    static const unsigned char one_css[] = "body{color:#123456}";
    static const unsigned char two_css[] = "body{display:flex}";
    static const char install[] =
        "globalThis.pocSummary='style-lifecycle:pending';"
        "globalThis.styleLifecycleLoads=0;"
        "globalThis.styleLifecycleLink=document.createElement('link');"
        "styleLifecycleLink.rel='stylesheet';styleLifecycleLink.href='one.css';"
        "styleLifecycleLink.addEventListener('load',()=>{"
        "styleLifecycleLoads++;"
        "if(styleLifecycleLoads===1){styleLifecycleLink.href='two.css';"
        "pocSummary='style-lifecycle:mutated'}"
        "else if(styleLifecycleLoads===2)pocSummary='style-lifecycle:second';"
        "else if(styleLifecycleLoads===3)pocSummary='style-lifecycle:ok'});"
        "document.head.append(styleLifecycleLink)";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    BrowserSession browser = {0};
    NavigationSession navigation = {0};
    bool browser_ready = lexbor_installed
        && browser_session_init(&browser, &budget, 64 * 1024);
    bool navigation_ready = browser_ready
        && put_stylesheet_cache(
            &browser, "https://style-event.test/document",
            "https://assets.style-event.test/nested/one.css",
            one_css, sizeof(one_css) - 1)
        && put_stylesheet_cache(
            &browser, "https://style-event.test/document",
            "https://assets.style-event.test/nested/two.css",
            two_css, sizeof(two_css) - 1)
        && navigation_init(&navigation, &budget, 4);
    if (navigation_ready) {
        navigation_attach_browser_session(&navigation, &browser);
        navigation_enable_scripts(
            &navigation, 2 * MIB + 192u * 1024u, 1000);
        navigation_enable_external_resources(
            &navigation, 4, 64 * 1024, 16 * 1024,
            1, 16 * 1024, 16 * 1024, 64 * 1024, 1000);
    }
    uint64_t generation = navigation_ready ? navigation_begin(&navigation) : 0;
    bool committed = navigation_ready && navigation_commit_html(
        &navigation, generation, "https://style-event.test/document",
        html, sizeof(html) - 1, 480, NULL, NULL, true);
    ScriptResult diagnostic = {0};
    size_t events_before = navigation.page.script_result.events_dispatched;
    bool ok = committed
        && script_runtime_evaluate_diagnostic(
            navigation.page.runtime, install, "<style-lifecycle>",
            &diagnostic)
        && relayout_with_sheet_events(&navigation)
        && strcmp(navigation.page.script_result.summary,
                  "style-lifecycle:second") == 0
        && navigation.page.external_stylesheets.loaded == 1
        && navigation.page.external_stylesheets.cache_hits == 1
        && navigation.page.stylesheet_event_count == 1
        && navigation.page.script_result.events_dispatched
               == events_before + 2;
    static const char remove_link[] =
        "styleLifecycleLink.remove();pocSummary='style-lifecycle:removed'";
    static const char reinsert_link[] =
        "document.head.append(styleLifecycleLink)";
    ok = ok
        && script_runtime_evaluate_diagnostic(
            navigation.page.runtime, remove_link, "<style-remove>",
            &diagnostic)
        && relayout_with_sheet_events(&navigation)
        && navigation.page.stylesheet_event_count == 0
        && script_runtime_evaluate_diagnostic(
            navigation.page.runtime, reinsert_link, "<style-reinsert>",
            &diagnostic)
        && relayout_with_sheet_events(&navigation)
        && strcmp(navigation.page.script_result.summary,
                  "style-lifecycle:ok") == 0
        && navigation.page.external_stylesheets.loaded == 1
        && navigation.page.external_stylesheets.cache_hits == 1
        && navigation.page.stylesheet_event_count == 1
        && navigation.page.script_result.events_dispatched
               == events_before + 3;
    if (!ok) {
        fprintf(stderr,
                "style lifecycle committed=%d summary=\"%s\" css=%zu/%zu "
                "records=%zu events=%zu(before=%zu) error=\"%s\" "
                "script=\"%s\"\n",
                committed, navigation.page.script_result.summary,
                navigation.page.external_stylesheets.loaded,
                navigation.page.external_stylesheets.cache_hits,
                navigation.page.stylesheet_event_count,
                navigation.page.script_result.events_dispatched,
                events_before, navigation.last_error,
                navigation.page.script_result.error);
    }
    if (navigation_ready) navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

/* Loaders wait for every style sheet they add: each link reports, however
   many a page has, and a lost connection is an error at once. The retry that
   loads the sheet after all reports that too. */
static bool test_many_and_lost_stylesheet_links_report(void)
{
    static const char html[] =
        "<!doctype html><title>Style links</title><body>READY</body>";
    static const unsigned char css[] = "body{color:#123456}";
    static const char many[] =
        "globalThis.many=0;globalThis.lost='';for(let i=0;i<40;i++){"
        "const l=document.createElement('link');l.rel='stylesheet';"
        "l.href='/many-'+i+'.css';l.onload=()=>{many++;pocSummary='m'+many};"
        "document.head.append(l)}";
    static const char lost[] =
        "{const l=document.createElement('link');l.rel='stylesheet';"
        "l.href='/lost.css';l.onload=l.onerror=e=>{lost+=e.type+';';"
        "pocSummary=lost};document.head.append(l)}";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    BrowserSession browser = {0};
    NavigationSession navigation = {0};
    ScriptResult diagnostic = {0};
    bool browser_ready = lexbor_installed
        && browser_session_init(&browser, &budget, 256 * 1024);
    bool ok = browser_ready;
    for (unsigned i = 0; ok && i < 40u; i++) {
        char url[64];
        snprintf(url, sizeof(url), "https://links.test/many-%u.css", i);
        ok = put_stylesheet_cache(&browser, "https://links.test/page", url,
                                  css, sizeof(css) - 1);
    }
    bool navigation_ready = ok && navigation_init(&navigation, &budget, 4);
    ok = navigation_ready;
    if (ok) {
        navigation_attach_browser_session(&navigation, &browser);
        navigation_enable_scripts(
            &navigation, 2 * MIB + 192u * 1024u, 1000);
        navigation_enable_external_resources(
            &navigation, 64, 64 * 1024, 16 * 1024,
            1, 16 * 1024, 16 * 1024, 64 * 1024, 1000);
        ok = navigation_commit_html(
                &navigation, navigation_begin(&navigation),
                "https://links.test/page", html, sizeof(html) - 1, 480,
                NULL, NULL, true)
            && script_runtime_evaluate_diagnostic(
                navigation.page.runtime, many, "<many-links>", &diagnostic);
    }
    for (unsigned pass = 0; ok && pass < 8u
         && strcmp(navigation.page.script_result.summary, "m40") != 0; pass++)
        ok = relayout_with_sheet_events(&navigation);
    bool all = ok
        && strcmp(navigation.page.script_result.summary, "m40") == 0;
    ok = all && script_runtime_evaluate_diagnostic(
        navigation.page.runtime, lost, "<lost-link>", &diagnostic);
    if (ok) {
        fetch_inject_failure_once(FETCH_INJECT_TLS);
        ok = navigation_relayout(&navigation)
            && navigation_advance_runtime(&navigation, 16, 4)
            && navigation_advance_runtime(&navigation, 16, 4);
    }
    bool failed = ok
        && strcmp(navigation.page.script_result.summary, "error;") == 0;
    ok = failed && put_stylesheet_cache(
            &browser, "https://links.test/page",
            "https://links.test/lost.css", css, sizeof(css) - 1)
        /* The user's sheet rebuilds the page's, which tries again. */
        && navigation_set_user_css(&navigation, "p{color:red}", 12)
        && navigation_relayout(&navigation)
        && navigation_advance_runtime(&navigation, 16, 4)
        && navigation_advance_runtime(&navigation, 16, 4);
    ok = ok && strcmp(navigation.page.script_result.summary,
                      "error;load;") == 0;
    if (!ok)
        fprintf(stderr, "stylesheet links all=%d failed=%d summary=\"%s\" "
                "error=\"%s\" css=%zu/%zu/%zu\n", all, failed,
                navigation.page.script_result.summary, navigation.last_error,
                navigation.page.external_stylesheets.attempted,
                navigation.page.external_stylesheets.failed,
                navigation.page.external_stylesheets.transient_failures);
    if (navigation_ready) navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0;
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

/* The staged body of a low-memory replacement (every embed hop) holds the
   whole document while the page being left is still resident. A 1.14 MiB
   player page staged past 1 MiB used to double its buffer, asking the page
   budget for an extra MiB; with less room than that left the request failed
   and the hop ended as "stream consumer rejected response body". */
static bool test_staged_body_growth_is_bounded(void)
{
    bool ok = navigation_staging_capacity(0, 1, 8u * MIB) == 4096u
        && navigation_staging_capacity(4096u, 4097u, 8u * MIB) == 8192u
        && navigation_staging_capacity(8192u, 100u, 8u * MIB) == 8192u
        && navigation_staging_capacity(128u * 1024u, 200u * 1024u, 8u * MIB)
               == 256u * 1024u
        /* Past 256 KiB: a quarter at a time, never a doubling. */
        && navigation_staging_capacity(MIB, MIB + 1u, 8u * MIB)
               == MIB + MIB / 4u
        && navigation_staging_capacity(MIB, 1191575u, 8u * MIB)
               == MIB + MIB / 4u
        /* The cap is exact and a request beyond it is refused. */
        && navigation_staging_capacity(7u * MIB, 7u * MIB + 1u, 8u * MIB)
               == 8u * MIB
        && navigation_staging_capacity(MIB, 1191575u, 1191575u) == 1191575u
        && navigation_staging_capacity(MIB, 8u * MIB + 1u, 8u * MIB) == 0;
    /* Every step is a valid capacity, so staging N bytes by 16 KiB
       deliveries never holds more than N + N/4 + 4 KiB. */
    size_t capacity = 0, peak_step = 0;
    for (size_t staged = 16u * 1024u; ok && staged <= 1191575u + 16u * 1024u;
         staged += 16u * 1024u) {
        size_t next = navigation_staging_capacity(capacity, staged, 8u * MIB);
        ok = next >= staged && next >= capacity;
        if (next - capacity > peak_step) peak_step = next - capacity;
        capacity = next;
    }
    ok = ok && peak_step <= 512u * 1024u
        && capacity <= 1208000u + 1208000u / 4u + 4096u;
    /* Under a page budget with 512 KiB to spare beyond a 1 MiB staged
       body, the bounded growth fits where a doubling did not. */
    Budget budget;
    budget_init(&budget, MIB + 512u * 1024u + 4096u);
    unsigned char *staged = budget_malloc(&budget, MIB);
    size_t grown_to = navigation_staging_capacity(MIB, 1191575u, 8u * MIB);
    unsigned char *grown = staged == NULL ? NULL
        : budget_realloc(&budget, staged, grown_to);
    ok = ok && grown != NULL
        && budget_realloc(&budget, grown, 2u * MIB) == NULL;
    budget_free(&budget, grown != NULL ? grown : staged);
    return ok && budget.current == 0;
}

static bool test_low_memory_replacement_success(void)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    LowMemoryReplacementProbe probe = {.return_frozen = true};
    bool ready = lexbor_installed
        && navigation_init(&navigation, &budget, 4)
        && prior_page(&navigation)
        && navigation_set_scroll(&navigation, 37)
        && navigation_set_replacement_mode(
               &navigation, NAVIGATION_REPLACEMENT_LOW_MEMORY)
        && navigation_set_replacement_hooks(
               &navigation, low_memory_freeze, low_memory_outcome, &probe)
        && replay_begin();
    /* A small external/dynamic script state is safe to retire without page
       overlap; this is the progressively-enhanced document boundary. */
    navigation.script_loaded = ready ? 1 : 0;
    navigation.script_bytes = ready ? 64u * 1024u : 0;
    navigation.page.script_result.dynamic_scripts_completed = ready ? 1 : 0;
    navigation.page.script_result.dynamic_script_bytes = ready ? 4096 : 0;
    NavigationLoadQuota quota = {
        .fetch = {1, 23, 100000},
        .maximum_parser_body_bytes = 7,
        .maximum_parser_time_us = 100000,
        .maximum_finalize_work_units = 100000,
        .maximum_finalize_time_us = 1000000
    };
    lxb_html_document_t *incumbent = navigation.page.document.html;
    size_t history_before = navigation.history_count;
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    NavigationLoad *load = ready ? navigation_load_begin_url(
        &navigation, generation, "https://stream.test/document", 4096,
        1000, 480, NULL, NULL, true) : NULL;
    bool ok = ready && pump_until_ready(load, &quota);
    NavigationLoadMetrics metrics = {0};
    ok = ok && navigation_load_metrics(load, &metrics)
        && metrics.staged_body_bytes == metrics.stream.bytes_received
        && metrics.maximum_staged_body_bytes == metrics.stream.bytes_received
        && metrics.parser_pump_us == 0
        && navigation.page.document.html == incumbent
        && navigation.page.loaded
        && probe.freeze_calls == 0
        && navigation.performance.low_memory_replacements_started == 0;

    bool first = ok && navigation_load_finish(load, &quota);
    const NavigationEntry *current = navigation_current(&navigation);
    ok = ok && !first
        && navigation_load_status(load) == NAVIGATION_LOAD_FINALIZING
        && !navigation.page.loaded && navigation.page.document.html == NULL
        && current != NULL
        && strcmp(current->url, "https://prior.test/#old") == 0
        && current->scroll_y == 37
        && navigation.history_count == history_before
        && probe.freeze_calls == 1
        && navigation.performance.low_memory_replacements_started == 1
        && !navigation.performance.low_memory_last_rollback_available
        && navigation.performance.low_memory_last_frozen_frame
        && navigation.performance.low_memory_last_released_bytes != 0;
    bool second = ok && navigation_load_finish(load, &quota);
    ok = ok && !second
        && navigation_load_status(load) == NAVIGATION_LOAD_FINALIZING
        && !navigation.page.loaded;
    bool third = ok && navigation_load_finish(load, &quota);
    ok = ok && third
        && navigation_load_status(load) == NAVIGATION_LOAD_SUCCEEDED
        && navigation.page.loaded
        && strcmp(navigation.page.document.title, "Stream & split") == 0
        && navigation.history_count == history_before + 1
        && probe.outcome_calls == 1 && probe.success_calls == 1
        && probe.failure_calls == 0
        && navigation.performance.low_memory_replacements_succeeded == 1
        && navigation.performance.low_memory_replacements_failed == 0
        && !navigation.replacement_failure_overlay_active;
    navigation_load_destroy(load);
    if (ready) fetch_trace_end();
    if (lexbor_installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_low_memory_external_script_incumbent_falls_back(void)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    LowMemoryReplacementProbe probe = {.return_frozen = true};
    bool navigation_ready = lexbor_installed
        && navigation_init(&navigation, &budget, 4);
    if (navigation_ready) {
        navigation_enable_scripts(&navigation, 3 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 8, 2 * MIB, 512 * 1024, 1000);
    }
    bool replay_ready = navigation_ready
        && prior_page(&navigation)
        && navigation_set_replacement_mode(
               &navigation, NAVIGATION_REPLACEMENT_LOW_MEMORY)
        && navigation_set_replacement_hooks(
               &navigation, low_memory_freeze, low_memory_outcome, &probe)
        && replay_begin();
    /* Model the externally evaluated incumbent state which is the guarded
       boundary. These counters are the same page-local telemetry populated by
       the normal document script pipeline. */
    navigation.script_loaded = replay_ready ? 3 : 0;
    navigation.script_bytes = replay_ready ? 128u * 1024u + 1u : 0;
    NavigationLoadQuota quota = {
        .fetch = {1, 23, 100000},
        .maximum_parser_body_bytes = 7,
        .maximum_parser_time_us = 100000,
        .maximum_finalize_work_units = 100000,
        .maximum_finalize_time_us = 1000000
    };
    lxb_html_document_t *incumbent = navigation.page.document.html;
    uint64_t generation = replay_ready ? navigation_begin(&navigation) : 0;
    NavigationLoad *load = replay_ready ? navigation_load_begin_url(
        &navigation, generation, "https://stream.test/document", 4096,
        1000, 480, NULL, NULL, true) : NULL;
    bool ok = replay_ready && pump_until_ready(load, &quota);
    NavigationLoadMetrics metrics = {0};
    ok = ok && navigation_load_metrics(load, &metrics)
        && metrics.maximum_staged_body_bytes < metrics.stream.bytes_received
        && navigation.page.document.html == incumbent
        && navigation.performance.low_memory_transactional_fallbacks == 1
        && navigation.performance.low_memory_replacements_started == 0
        && navigation.performance.low_memory_last_rollback_available
        && probe.freeze_calls == 0 && probe.outcome_calls == 0;
    navigation_load_cancel(load, "external-script fallback regression");
    ok = ok
        && navigation.page.loaded
        && navigation.page.document.html == incumbent
        && navigation.performance.low_memory_replacements_started == 0
        && probe.freeze_calls == 0 && probe.outcome_calls == 0;
    navigation_load_destroy(load);
    if (replay_ready) fetch_trace_end();
    if (lexbor_installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_low_memory_replacement_failure_boundaries(void)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    LowMemoryReplacementProbe probe = {.return_frozen = true};
    bool ready = lexbor_installed
        && navigation_init(&navigation, &budget, 4)
        && prior_page(&navigation)
        && navigation_set_scroll(&navigation, 51)
        && navigation_set_replacement_mode(
               &navigation, NAVIGATION_REPLACEMENT_LOW_MEMORY)
        && navigation_set_replacement_hooks(
               &navigation, low_memory_freeze, low_memory_outcome, &probe)
        && replay_begin();
    NavigationLoadQuota quota = {
        .fetch = {1, 19, 100000},
        .maximum_finalize_work_units = 100000,
        .maximum_finalize_time_us = 1000000
    };
    lxb_html_document_t *incumbent = navigation.page.document.html;
    size_t history_before = navigation.history_count;
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    NavigationLoad *load = ready ? navigation_load_begin_url(
        &navigation, generation, "https://stream.test/document", 4096,
        1000, 480, NULL, NULL, true) : NULL;
    bool ok = ready && load != NULL;
    for (size_t i = 0; ok && i < 4; i++) {
        (void) navigation_load_pump(load, &quota);
    }
    navigation_load_cancel(load, "pre-retirement cancellation");
    ok = ok
        && navigation_load_status(load) == NAVIGATION_LOAD_CANCELLED
        && navigation.page.loaded
        && navigation.page.document.html == incumbent
        && navigation.history_count == history_before
        && navigation_current(&navigation)->scroll_y == 51
        && probe.freeze_calls == 0 && probe.outcome_calls == 0
        && navigation.performance.low_memory_replacements_started == 0
        && navigation.performance.low_memory_last_rollback_available
        && !navigation.replacement_failure_overlay_active;
    navigation_load_destroy(load);
    if (ready) fetch_trace_end();

    size_t candidate_abort_calls = 0;
    bool replay_ready = ok && replay_begin();
    ok = ok && replay_ready
        && navigation_set_candidate_commit_hooks(
               &navigation, low_memory_reject_candidate,
               low_memory_finalize_candidate,
               low_memory_finalize_candidate, &candidate_abort_calls);
    generation = ok ? navigation_begin(&navigation) : 0;
    load = ok ? navigation_load_begin_url(
        &navigation, generation, "https://stream.test/document", 4096,
        1000, 480, NULL, NULL, true) : NULL;
    ok = ok && pump_until_ready(load, &quota);
    while (ok && (navigation_load_status(load)
                      == NAVIGATION_LOAD_READY_TO_FINISH
                  || navigation_load_status(load)
                      == NAVIGATION_LOAD_FINALIZING)) {
        if (navigation_load_finish(load, &quota)) break;
    }
    const NavigationEntry *current = navigation_current(&navigation);
    ok = ok
        && navigation_load_status(load) == NAVIGATION_LOAD_FAILED
        && !navigation.page.loaded && navigation.page.document.html == NULL
        && navigation.history_count == history_before
        && current != NULL
        && strcmp(current->url, "https://prior.test/#old") == 0
        && current->scroll_y == 51
        && candidate_abort_calls == 1
        && probe.freeze_calls == 1
        && probe.failure_calls == 1 && probe.success_calls == 0
        && probe.saw_failure_overlay
        && navigation.performance.low_memory_replacements_started == 1
        && navigation.performance.low_memory_replacements_failed == 1
        && !navigation.performance.low_memory_last_rollback_available
        && navigation.performance.low_memory_last_released_bytes != 0
        && navigation.replacement_failure_overlay_active
        && strstr(navigation.replacement_failure_message,
                  "candidate commit preparation") != NULL;
    navigation_load_destroy(load);
    if (replay_ready) fetch_trace_end();
    (void) navigation_set_candidate_commit_hooks(
        &navigation, NULL, NULL, NULL, NULL);
    if (lexbor_installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_pump_and_cancel(void)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    budget_install_lexbor(&budget);
    NavigationSession navigation;
    bool ready = navigation_init(&navigation, &budget, 4)
        && prior_page(&navigation) && replay_begin();
    if (!ready) return false;
    navigation_set_stream_delivery(
        &navigation, 0, UINT64_C(0x5eed1234), 37, 2, 0, 0);
    size_t history_before = navigation.history_count;
    uint64_t generation = navigation_begin(&navigation);
    NavigationLoad *load = navigation_load_begin_url(
        &navigation, generation,
        "HTTPS://STREAM.TEST:443/document#retained", 4096, 1000, 480,
        NULL, NULL, true);
    NavigationLoadQuota quota = {
        .fetch = {1, 11, 100000},
        .maximum_parser_body_bytes = 5,
        .maximum_parser_time_us = 100000,
        .maximum_finalize_work_units = 100000,
        .maximum_finalize_time_us = 1000000
    };
    bool ok = load != NULL;
    if (ok) {
        NavigationLoadStatus first = navigation_load_pump(load, &quota);
        ok = first == NAVIGATION_LOAD_PENDING
            && navigation.page.loaded
            && strcmp(navigation.page.document.title, "Prior") == 0
            && navigation.history_count == history_before;
    }
    for (size_t i = 0; ok && i < 128
         && navigation_load_status(load) == NAVIGATION_LOAD_PENDING; i++) {
        (void) navigation_load_pump(load, &quota);
        ok = navigation.page.loaded
            && strcmp(navigation.page.document.title, "Prior") == 0
            && navigation.history_count == history_before;
    }
    NavigationLoadMetrics metrics = {0};
    ok = ok
        && navigation_load_status(load) == NAVIGATION_LOAD_READY_TO_FINISH
        && navigation_load_metrics(load, &metrics)
        && metrics.pump_calls > 1 && metrics.quota_yields > 0
        && metrics.parser_quota_yields > 0
        && metrics.maximum_staged_body_bytes <= 11
        && metrics.staged_body_bytes == 383
        && navigation.performance.staged_body_slides_avoided > 0
        && navigation.performance.staged_body_slide_bytes_avoided > 0
        && !metrics.parser_time_quota_exceeded
        && metrics.stream.bytes_received == 383
        && metrics.stream.maximum_pump_bytes <= 11
        && finish_bounded(load, &quota)
        && navigation_load_status(load) == NAVIGATION_LOAD_SUCCEEDED
        && strcmp(navigation.page.document.title, "Stream & split") == 0
        && navigation.history_count == history_before + 1
        && strstr(navigation_current(&navigation)->url, "#retained") != NULL;
    ok = ok && navigation_load_metrics(load, &metrics)
        && metrics.finalize_slices == 3
        && metrics.finalize_yields == 2
        && metrics.finalize_phase == 3
        && !metrics.finalize_quota_exceeded;
    navigation_load_destroy(load);
    fetch_trace_end();

    if (ok) ok = replay_begin();
    history_before = navigation.history_count;
    generation = navigation_begin(&navigation);
    load = ok ? navigation_load_begin_url(
        &navigation, generation, "https://stream.test/document", 4096,
        1000, 480, NULL, NULL, true) : NULL;
    if (load != NULL) {
        (void) navigation_load_pump(load, &quota);
        navigation_load_cancel(load, "test cancellation");
        ok = ok
            && navigation_load_status(load) == NAVIGATION_LOAD_CANCELLED
            && navigation.page.loaded
            && strcmp(navigation.page.document.title, "Stream & split") == 0
            && navigation.history_count == history_before;
    } else {
        ok = false;
    }
    navigation_load_destroy(load);
    fetch_trace_end();
    navigation_destroy(&navigation);
    return ok && budget.current == 0;
}

static bool cancel_during_finalize_phase(size_t finish_steps)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    budget_install_lexbor(&budget);
    NavigationSession navigation;
    bool ready = navigation_init(&navigation, &budget, 4)
        && prior_page(&navigation) && replay_begin();
    if (!ready) return false;
    ScriptRuntime *incumbent_runtime = navigation.page.runtime;
    lxb_html_document_t *incumbent_document = navigation.page.document.html;
    size_t history_before = navigation.history_count;
    uint64_t generation = navigation_begin(&navigation);
    NavigationLoad *load = navigation_load_begin_url(
        &navigation, generation, "https://stream.test/document", 4096,
        1000, 480, NULL, NULL, true);
    NavigationLoadQuota quota = {
        .fetch = {1, 13, 100000},
        .maximum_parser_body_bytes = 7,
        .maximum_parser_time_us = 100000,
        .maximum_finalize_work_units = 100000,
        .maximum_finalize_time_us = 1000000
    };
    for (size_t i = 0; load != NULL && i < 256
         && navigation_load_status(load) == NAVIGATION_LOAD_PENDING; i++) {
        (void) navigation_load_pump(load, &quota);
    }
    bool ok = load != NULL
        && navigation_load_status(load) == NAVIGATION_LOAD_READY_TO_FINISH;
    for (size_t i = 0; ok && i < finish_steps; i++) {
        ok = !navigation_load_finish(load, &quota)
            && navigation_load_status(load) == NAVIGATION_LOAD_FINALIZING
            && navigation.page.runtime == incumbent_runtime
            && navigation.page.document.html == incumbent_document
            && navigation.history_count == history_before;
    }
    navigation_load_cancel(load, "finalization cancellation probe");
    ok = ok
        && navigation_load_status(load) == NAVIGATION_LOAD_CANCELLED
        && navigation.page.runtime == incumbent_runtime
        && navigation.page.document.html == incumbent_document
        && navigation.page.loaded
        && strcmp(navigation.page.document.title, "Prior") == 0
        && navigation.history_count == history_before
        && incumbent_is_renderable(&navigation);
    navigation_load_destroy(load);
    fetch_trace_end();
    navigation_destroy(&navigation);
    return ok && budget.current == 0;
}

static bool test_finalize_cancellation_is_transactional(void)
{
    return cancel_during_finalize_phase(1)
        && cancel_during_finalize_phase(2);
}

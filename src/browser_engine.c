#include "browser_engine/browser_engine_internal.h"
#include "browser_engine/browser_engine_probes.h"

/* A context's surviving view becomes its allocator anchor. */
#ifndef TILEFINCH_HOST_VIEWS
static BrowserEngine *active_engine;
#else
#include "host_scope.h"
#define active_engine (tilefinch_host_scope->engine)
#endif

#ifdef TILEFINCH_TEST_FAULTS
static uint64_t browser_engine_test_recovery_time_us;

void browser_engine_test_refuse_next_render_shell_init(void)
{
    tilefinch_test_faults()->refuse_next_render_shell_init = true;
}

void browser_engine_test_set_recovery_time_us(uint64_t now_us)
{
    browser_engine_test_recovery_time_us = now_us;
}

bool browser_engine_test_consume_render_shell_refusal(void)
{
    if (!tilefinch_test_faults()->refuse_next_render_shell_init) return false;
    tilefinch_test_faults()->refuse_next_render_shell_init = false;
    return true;
}
#else
bool browser_engine_test_consume_render_shell_refusal(void)
{
    return false;
}
#endif

uint64_t browser_engine_recovery_now_us(void)
{
#ifdef TILEFINCH_TEST_FAULTS
    if (browser_engine_test_recovery_time_us != 0u)
        return browser_engine_test_recovery_time_us;
#endif
    return tilefinch_platform_monotonic_time_us();
}

static void copy_error(char *output, size_t capacity, const char *message)
{
    if (output == NULL || capacity == 0) return;
    snprintf(output, capacity, "%s", message == NULL ? "" : message);
}

bool browser_engine_emit_diagnostic(BrowserEngine *engine,
                            TilefinchDiagnosticSeverity severity,
                            TilefinchDiagnosticSubsystem subsystem,
                            TilefinchDiagnosticCode code,
                            const char *name, const char *detail,
                            uint64_t value, uint64_t auxiliary)
{
    if (engine == NULL) return false;
    engine->last_diagnostic_subsystem = subsystem;
    engine->last_diagnostic_code = code;
    return tilefinch_diagnostics_emit(
        &engine->diagnostics, severity, subsystem, code, name, detail,
        value, auxiliary);
}

bool browser_engine_set_error_code(BrowserEngine *engine,
                           TilefinchDiagnosticSubsystem subsystem,
                           TilefinchDiagnosticCode code,
                           const char *name, const char *message)
{
    if (engine != NULL) {
        snprintf(engine->last_error, sizeof(engine->last_error), "%s",
                 message == NULL ? "browser engine error" : message);
        (void) browser_engine_emit_diagnostic(
            engine, TILEFINCH_DIAGNOSTIC_ERROR, subsystem, code, name,
            engine->last_error, 0, 0);
    }
    return false;
}

void browser_engine_clear_error(BrowserEngine *engine)
{
    if (engine == NULL) return;
    engine->last_error[0] = '\0';
}

static size_t browser_engine_reclaim_accelerators(void *opaque,
                                                 size_t needed_bytes)
{
    BrowserEngine *engine = opaque;
    /* First a paint pass's held decode, which would otherwise have been
       freed after the command that decoded it. */
    TileCache *caches[] = {
        &engine->render, &engine->candidate_render,
        &engine->provisional_renders[0], &engine->provisional_renders[1]
    };
    size_t reclaimed = 0;
    for (size_t i = 0; i < sizeof(caches) / sizeof(caches[0])
                       && reclaimed < needed_bytes; i++)
        reclaimed += tile_cache_reclaim_held_image(caches[i]);
    if (reclaimed < needed_bytes)
        reclaimed += browser_session_script_bytecode_reclaim(
            ENGINE_SESSION(engine), needed_bytes - reclaimed);
    if (reclaimed < needed_bytes)
        reclaimed += browser_session_decoded_image_reclaim(
            ENGINE_SESSION(engine), needed_bytes - reclaimed);
    /* Then the run measurements. A page that still needs room after the
       session caches (its script heap reaching the page reserve) will need
       it again: they stay off for the page rather than being re-admitted
       and freed at every growth step. */
    if (reclaimed < needed_bytes)
        reclaimed += navigation_yield_layout_text_measures(
            &engine->navigation, engine->navigation_work.load);
    /* And the style-attribute scan memos, under the same rule. */
    if (reclaimed < needed_bytes)
        reclaimed += navigation_yield_style_memos(
            &engine->navigation, engine->navigation_work.load);
    /* And the page's remembered JSON responses (media discovery). */
    if (reclaimed < needed_bytes)
        reclaimed += media_json_responses_release(
            &engine->navigation.page.document);
    /* And preloaded script responses no script has consumed yet, the
       page's and those a load holds for its realm. */
    if (reclaimed < needed_bytes)
        reclaimed += script_runtime_release_preloaded_scripts(
            engine->navigation.page.runtime, needed_bytes - reclaimed);
    if (reclaimed < needed_bytes)
        reclaimed += navigation_yield_preloaded_scripts(
            engine->navigation_work.load, needed_bytes - reclaimed);
    /* Between builds, last, retained raw CSS bodies, the page's layout reuse
       cache, optional render tiles, and rebuildable decoded rasters: they
       refill or decompress on demand without losing page state. */
    if (reclaimed < needed_bytes && ENGINE_MEMORY(engine)->reclaim_between_builds
        && engine->navigation_ready)
        reclaimed += stylesheet_document_resources_compress_bodies(
            &engine->navigation.page.stylesheet_resources);
    if (reclaimed < needed_bytes && ENGINE_MEMORY(engine)->reclaim_between_builds
        && engine->navigation_ready)
        reclaimed += script_runtime_reclaim_source_store(
            engine->navigation.page.runtime, needed_bytes - reclaimed);
    if (reclaimed < needed_bytes && ENGINE_MEMORY(engine)->reclaim_between_builds)
        reclaimed += navigation_yield_layout_reuse(
            &engine->navigation, needed_bytes - reclaimed);
    if (reclaimed < needed_bytes && ENGINE_MEMORY(engine)->reclaim_between_builds
        && engine->render_ready && !engine->render.frame_work.pending)
        reclaimed += tile_cache_reclaim_optional(&engine->render);
    if (reclaimed < needed_bytes && ENGINE_MEMORY(engine)->reclaim_between_builds
        && engine->navigation_ready
        && (!engine->render_ready || !engine->render.frame_work.pending)) {
        size_t dropped_rasters = images_reclaim_rebuildable_rasters(
            &engine->navigation.page.images, ENGINE_SESSION(engine),
            needed_bytes - reclaimed, SIZE_MAX);
        if (dropped_rasters != 0)
            engine->navigation.page.image_retarget.settled = false;
        reclaimed += dropped_rasters;
    }
    return reclaimed;
}

#ifdef TILEFINCH_HOST_VIEWS
static size_t reclaim_views(void *opaque, size_t needed)
{
    BrowserEngine *engine = opaque;
    size_t reclaimed = browser_engine_reclaim_accelerators(engine, needed);
    if (engine->peer && reclaimed < needed)
        reclaimed += browser_engine_reclaim_accelerators(engine->peer, needed - reclaimed);
    return reclaimed;
}
#endif

static void browser_engine_reclaim_for_admission(void *opaque, bool for_navigation)
{
    BrowserEngine *engine = opaque;
    if (for_navigation) {
        (void)browser_engine_reclaim_optional_memory(engine, NULL);
        return;
    }
    /* The required rebuild will replace these accelerators anyway. This is
       an owner boundary, not an allocation hook: cache metadata may be
       retired here without invalidating a loader's borrowed response. */
    if (engine->render_ready) (void)tile_cache_reclaim_optional(&engine->render);
    if (engine->session_ready)
        (void)browser_session_cache_reclaim(ENGINE_SESSION(engine), SIZE_MAX);
}

static bool browser_engine_load_font_faces(
    BrowserEngine *engine, FontSetFaceMask faces)
{
    if (engine == NULL || !engine->config.fonts.enabled) return false;
    const BrowserFontConfig *fonts = &engine->config.fonts;
    return font_set_load_selected(
        &engine->fonts, ENGINE_MEMORY(engine), fonts->sans_path,
        fonts->serif_path, fonts->sans_italic_path,
        fonts->sans_bold_path, fonts->serif_bold_path,
        fonts->metric_sans_path, fonts->metric_sans_bold_path,
        fonts->maximum_total_bytes, faces);
}

static void browser_engine_discard_staged_fonts(BrowserEngine *engine)
{
    font_face_load_destroy(engine->font_load);
    engine->font_load = NULL;
    engine->font_loading_face = 0;
    font_set_destroy(&engine->staged_fonts);
}

#define BROWSER_BASELINE_FONT_FACES ((FontSetFaceMask) (                 \
    FONT_SET_FACE_SANS | FONT_SET_FACE_METRIC_SANS))

/* Built-in provider documents are authored by Tilefinch and have a stable
   typography contract. Load the one page face they use before admitting the
   navigation, so the committed document is never first shown with synthetic
   bold metrics and then laid out again when idle work reaches the font. */
#define BROWSER_PROVIDER_FONT_FACES ((FontSetFaceMask) (                 \
    FONT_SET_FACE_SANS_BOLD | FONT_SET_FACE_METRIC_SANS_BOLD))

bool browser_engine_prepare_native_home_font(BrowserEngine *engine)
{
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE)
        return false;
    if (!engine->config.fonts.enabled || engine->fonts.sans.loaded)
        return true;
    if ((engine->font_failed_faces & FONT_SET_FACE_SANS) != 0)
        return false;
    if (!browser_engine_load_font_faces(engine, FONT_SET_FACE_SANS)) {
        /* Keep the fallback stable for this process if the one required file
           is unavailable; the later baseline pump must not make HOME change
           typography after the failure. */
        engine->font_failed_faces |= FONT_SET_FACE_SANS;
        return false;
    }
    return true;
}

const FontFace *browser_engine_native_home_font(const BrowserEngine *engine)
{
    return engine != NULL && engine->state == BROWSER_ENGINE_ACTIVE
            && engine->fonts.sans.loaded
        ? &engine->fonts.sans : NULL;
}

bool browser_engine_baseline_fonts_ready(const BrowserEngine *engine)
{
    return engine != NULL
        && (!engine->config.fonts.enabled || engine->fonts_ready);
}

bool browser_engine_pump_baseline_fonts(BrowserEngine *engine)
{
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE)
        return false;
    if (!engine->config.fonts.enabled) return true;
    if (engine->fonts_ready) return true;
    if ((engine->font_failed_faces & BROWSER_BASELINE_FONT_FACES) != 0)
        return false;
    const FontSetFaceMask order[] = {
        FONT_SET_FACE_SANS, FONT_SET_FACE_METRIC_SANS
    };
    FontSetFaceMask loaded = 0;
    if (engine->fonts.sans.loaded) loaded |= FONT_SET_FACE_SANS;
    if (engine->fonts.metric_sans.loaded)
        loaded |= FONT_SET_FACE_METRIC_SANS;
    for (size_t at = 0; at < sizeof(order) / sizeof(order[0]); at++) {
        if ((loaded & order[at]) != 0) continue;
        if (!browser_engine_load_font_faces(engine, order[at])) {
            engine->font_failed_faces |= order[at];
            return false;
        }
        loaded |= order[at];
        break;
    }
    engine->fonts_ready =
        (loaded & BROWSER_BASELINE_FONT_FACES)
            == BROWSER_BASELINE_FONT_FACES;
    return true;
}

bool browser_engine_ensure_baseline_fonts(BrowserEngine *engine)
{
    if (engine == NULL || !engine->config.fonts.enabled) return true;
    while (!engine->fonts_ready) {
        if (!browser_engine_pump_baseline_fonts(engine)) return false;
    }
    return true;
}

static FontSetFaceMask browser_engine_loaded_font_faces(
    const BrowserEngine *engine)
{
    if (engine == NULL) return 0;
    FontSetFaceMask loaded = 0;
    if (engine->fonts.sans.loaded) loaded |= FONT_SET_FACE_SANS;
    if (engine->fonts.serif.loaded) loaded |= FONT_SET_FACE_SERIF;
    if (engine->fonts.sans_italic.loaded)
        loaded |= FONT_SET_FACE_SANS_ITALIC;
    if (engine->fonts.sans_bold.loaded) loaded |= FONT_SET_FACE_SANS_BOLD;
    if (engine->fonts.serif_bold.loaded)
        loaded |= FONT_SET_FACE_SERIF_BOLD;
    if (engine->fonts.metric_sans.loaded)
        loaded |= FONT_SET_FACE_METRIC_SANS;
    if (engine->fonts.metric_sans_bold.loaded)
        loaded |= FONT_SET_FACE_METRIC_SANS_BOLD;
    return loaded;
}

void browser_engine_prepare_provider_faces(BrowserEngine *engine)
{
    FontSetFaceMask requested = BROWSER_PROVIDER_FONT_FACES;
    engine->font_requested_faces |= requested;
    FontSetFaceMask missing = requested
        & (FontSetFaceMask) ~(browser_engine_loaded_font_faces(engine)
                             | engine->font_failed_faces);
    if (missing == 0) return;

    /* Navigation already suppresses optional idle work. Drop any partial
       staging allocation as well, otherwise it can make the trusted provider
       face lose an otherwise-valid bounded-budget admission. */
    browser_engine_discard_staged_fonts(engine);

    FontSetFaceMask loaded_before = browser_engine_loaded_font_faces(engine);
    const FontSetFaceMask order[] = {
        FONT_SET_FACE_SANS_BOLD, FONT_SET_FACE_METRIC_SANS_BOLD
    };
    for (size_t at = 0; at < sizeof(order) / sizeof(order[0]); at++) {
        FontSetFaceMask face = order[at];
        if ((missing & face) == 0) continue;
        if (!browser_engine_load_font_faces(engine, face)) {
            /* Optional faces fail stable: keep the fallback for the whole
               document instead of revealing a late metric transition. */
            engine->font_failed_faces |= face;
        }
    }
    FontSetFaceMask loaded_after = browser_engine_loaded_font_faces(engine);
    FontSetFaceMask newly_loaded = loaded_after
        & (FontSetFaceMask) ~loaded_before;
    if (newly_loaded == 0) return;

    /* A still-visible incumbent may also use bold text. Keep rollback pixels
       and geometry coherent before the candidate begins. */
    if ((newly_loaded & FONT_SET_FACE_SANS_BOLD) != 0
        && engine->navigation.page.loaded
        && !navigation_relayout(&engine->navigation)) {
        font_face_destroy(&engine->fonts.sans_bold);
        engine->font_failed_faces |= FONT_SET_FACE_SANS_BOLD;
        newly_loaded &= (FontSetFaceMask) ~FONT_SET_FACE_SANS_BOLD;
    }
    if (engine->render_ready && newly_loaded != 0)
        tile_cache_invalidate_glyphs(&engine->render);
}

bool browser_engine_prepare_navigation_fonts(
    BrowserEngine *engine, const char *method, const char *url)
{
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
        || method == NULL || url == NULL
        || !browser_engine_ensure_baseline_fonts(engine)) return false;
    if (engine->config.fonts.enabled
        && site_adapter_navigation_requires_stable_typography(method, url))
        browser_engine_prepare_provider_faces(engine);
    return true;
}

static bool browser_engine_configure_navigation(BrowserEngine *engine)
{
    NavigationSession *navigation = &engine->navigation;
    navigation->reclaim_optional = browser_engine_reclaim_for_admission;
    navigation->reclaim_optional_opaque = engine;
    navigation->device_viewport_height = engine->config.device.framebuffer_height;
    navigation->canvas_2d = engine->config.canvas_2d;
    navigation->maximum_detached_image_bytes =
        engine->config.maximum_detached_image_bytes;
#ifdef TILEFINCH_MULTITOUCH
    navigation->multitouch = engine->config.javascript.multitouch;
#endif
    navigation->declared_css_width = engine->config.declared_css_width;
    navigation->declared_css_height = engine->config.declared_css_height;
    navigation_attach_browser_session(navigation, ENGINE_SESSION(engine));
    navigation_set_deferred_image_ready_hook(
        navigation, browser_engine_deferred_reader_images_ready, engine);
    navigation_set_image_table_moved_hook(
        navigation, browser_engine_image_table_moved, engine);
    if (!navigation_set_replacement_mode(
            navigation, engine->config.navigation_replacement_mode)
        || !navigation_set_replacement_hooks(
            navigation, browser_engine_freeze_replacement_frame,
            browser_engine_replacement_outcome, engine)) {
        return browser_engine_set_error_code(
            engine, TILEFINCH_SUBSYSTEM_ENGINE,
            TILEFINCH_DIAGNOSTIC_INVALID_INPUT, "replacement-policy",
            "could not apply navigation replacement policy");
    }
    /* Retain half a viewport below the first frame. This is enough to make
       provisional page-down useful while keeping the speculative layout's
       style and intrinsic-size walks local to pixels it can soon present. */
    if (!navigation_set_progressive_preview_lookahead(navigation, 50u)
        || !navigation_set_progressive_paint_hook(
            navigation,
            engine->config.progressive_first_paint
                ? browser_engine_paint_progressive_preview : NULL,
            engine->config.progressive_first_paint ? engine : NULL)) {
        return browser_engine_set_error_code(
            engine, TILEFINCH_SUBSYSTEM_ENGINE,
            TILEFINCH_DIAGNOSTIC_INVALID_INPUT, "progressive-paint-policy",
            "could not apply progressive first-paint policy");
    }
    navigation_set_progressive_paint_preserves_incumbent(
        navigation, engine->config.progressive_first_paint);
    navigation->relayout_preview_threshold_us =
        engine->config.relayout_preview_threshold_us;
    navigation->game_audio_internal_slots =
        engine->config.javascript.game_audio_internal_slots;
    if (!navigation_set_script_execution_policy(
            navigation, &engine->config.javascript.execution_policy)) {
        return browser_engine_set_error_code(
            engine, TILEFINCH_SUBSYSTEM_SCRIPT,
            TILEFINCH_DIAGNOSTIC_INVALID_INPUT, "script-policy",
            "could not apply JavaScript execution policy");
    }
    if (engine->config.javascript.enabled) {
        navigation_enable_scripts(
            navigation, engine->config.javascript.heap_limit,
            engine->config.javascript.runtime_timeout_ms);
    }
    if (engine->config.javascript.document_scripts_enabled) {
        navigation_enable_document_scripts(
            navigation, engine->config.javascript.maximum_scripts,
            engine->config.javascript.maximum_total_bytes,
            engine->config.javascript.maximum_file_bytes,
            engine->config.javascript.network_timeout_ms);
    }
    if (engine->config.resources.enabled) {
        const BrowserResourceConfig *resources = &engine->config.resources;
        navigation_enable_external_resources(
            navigation, resources->maximum_stylesheets,
            resources->maximum_stylesheet_bytes,
            resources->maximum_stylesheet_file_bytes,
            resources->maximum_images, resources->maximum_image_bytes,
            resources->maximum_image_file_bytes,
            resources->maximum_decoded_image_bytes, resources->timeout_ms);
        navigation->maximum_publication_work_units =
            resources->maximum_publication_work_units;
        if (resources->web_fonts_enabled) {
            navigation_enable_web_fonts(
                navigation, resources->maximum_font_attempts,
                resources->maximum_font_bytes,
                resources->maximum_font_file_bytes,
                resources->maximum_font_face_backend_bytes,
                resources->timeout_ms);
        }
        (void) navigation_set_web_font_mode(navigation, resources->web_font_mode);
    }
    return true;
}

static BrowserEngine *create_engine(const BrowserConfig *config, Budget *shared, BrowserSession *profile,
                                    char *error, size_t error_capacity)
{
    TF_PROBE_LOCAL(TfProbeBrowserEngineCreate, create_probe);
    TF_PROBE(browser_engine_create_begin(&create_probe));
#define BROWSER_ENGINE_CREATE_MARK(member_name) \
    TF_PROBE(browser_engine_create_mark( \
        &create_probe, &create_probe.metrics.member_name))
    if (!browser_config_validate(config, error, error_capacity)) return NULL;
#ifdef TILEFINCH_HOST_VIEWS
    if (shared && config->memory_limit != shared->limit) {
        copy_error(error, error_capacity, "view and context budgets must agree");
        return NULL;
    }
    if (active_engine && (!shared || active_engine->shared != shared
            || active_engine->peer || active_engine->state != BROWSER_ENGINE_ACTIVE)) {
#else
    (void) profile;
    (void) shared;
    if (active_engine != NULL) {
#endif
        copy_error(error, error_capacity,
                   "another BrowserEngine is already active");
        return NULL;
    }
#ifdef TILEFINCH_APP_PROVIDER
    if (provider_state_bytes > SITE_PROVIDER_MAX_BYTES) {
        copy_error(error, error_capacity, "site provider state exceeds device limit");
        return NULL;
    }
#endif
    BrowserEngine *engine = calloc(1, sizeof(*engine) + provider_state_bytes);
    if (engine == NULL) {
        copy_error(error, error_capacity,
                   "could not allocate the fixed browser control block");
        return NULL;
    }
    engine->config = *config;
    engine->state = BROWSER_ENGINE_ACTIVE;
    provider_initialize(engine);
    tilefinch_diagnostics_init(
        &engine->diagnostics, config->diagnostics.callback,
        config->diagnostics.opaque, config->diagnostics.minimum_severity);
    browser_engine_clear_error(engine);
#ifdef TILEFINCH_HOST_VIEWS
    engine->shared = shared;
    engine->profile = profile;
#endif
    if (!shared) budget_init(ENGINE_MEMORY(engine), config->memory_limit);
    if (!budget_install_lexbor(ENGINE_MEMORY(engine))) {
        browser_engine_set_error_code(engine, TILEFINCH_SUBSYSTEM_ENGINE,
                       TILEFINCH_DIAGNOSTIC_INTERNAL_FAILED,
                       "lexbor-owner",
                       "another live Lexbor allocation owner is installed");
        if (shared) {
            /* Do not run browser_engine_shutdown() before linking engine->peer:
               it would tear down the live sibling's decode worker and reclaim
               hook and leak `engine` because shared->current != 0. */
            free(engine);
            return NULL;
        }
        goto failed;
    }
#ifdef TILEFINCH_HOST_VIEWS
    if (active_engine) {
        engine->peer = active_engine;
        active_engine->peer = engine;
    }
#endif
    active_engine = engine;
    BROWSER_ENGINE_CREATE_MARK(control_ready_us);

    bool joining = false;
#ifdef TILEFINCH_HOST_VIEWS
    joining = profile && engine->peer && engine->peer->profile == profile;
#endif
    if (!joining) {
        if (!browser_session_init(ENGINE_SESSION(engine), ENGINE_MEMORY(engine),
                                  config->session_cache_limit)) {
            browser_engine_set_error_code(engine, TILEFINCH_SUBSYSTEM_STORAGE,
                           TILEFINCH_DIAGNOSTIC_ALLOCATION_FAILED,
                           "session-init",
                           "browser session initialization failed");
            goto failed;
        }
        provider_attach(ENGINE_SESSION(engine));
        browser_session_module_bytecode_set_limit(
            ENGINE_SESSION(engine), config->module_bytecode_cache_limit);
        browser_session_script_bytecode_set_limit(
            ENGINE_SESSION(engine), BROWSER_SCRIPT_BYTECODE_CLASSIC,
            config->classic_bytecode_cache_limit);
        (void) browser_session_script_disk_configure(
            ENGINE_SESSION(engine), config->script_cache_dir,
            config->script_cache_write, config->script_cache_limit);
    }
    /* Reproducible accelerators use otherwise-free room, never the required
       page's last bytes. Pixel reclamation leaves response metadata intact:
       an allocating caller may still be borrowing that metadata. */
#ifdef TILEFINCH_HOST_VIEWS
    if (engine->peer)
        budget_set_reclaim_hook(ENGINE_MEMORY(engine), reclaim_views, engine);
    else
#endif
        budget_set_reclaim_hook(ENGINE_MEMORY(engine), browser_engine_reclaim_accelerators, engine);
    engine->session_ready = true;
    BROWSER_ENGINE_CREATE_MARK(session_ready_us);
    engine->content_blocker = joining ? ENGINE_SESSION(engine)->content_blocker
        : content_blocker_create(ENGINE_MEMORY(engine));
    if (engine->content_blocker == NULL) {
        browser_engine_set_error_code(engine, TILEFINCH_SUBSYSTEM_STORAGE,
                       TILEFINCH_DIAGNOSTIC_ALLOCATION_FAILED,
                       "content-blocker-init",
                       "content blocker control allocation failed");
        goto failed;
    }
    ENGINE_SESSION(engine)->content_blocker = engine->content_blocker;
    BROWSER_ENGINE_CREATE_MARK(blocker_ready_us);
    if (!navigation_init(&engine->navigation, ENGINE_MEMORY(engine),
                         config->history_capacity)) {
        browser_engine_set_error_code(engine, TILEFINCH_SUBSYSTEM_ENGINE,
                       TILEFINCH_DIAGNOSTIC_ALLOCATION_FAILED,
                       "navigation-init", "navigation initialization failed");
        goto failed;
    }
    engine->navigation_ready = true;
    if (!browser_engine_configure_navigation(engine)) goto failed;
    BROWSER_ENGINE_CREATE_MARK(navigation_ready_us);

    if (config->fonts.enabled) font_set_publish(&engine->fonts);
    if (config->fonts.enabled && !config->fonts.staged_loading) {
        const BrowserFontConfig *fonts = &config->fonts;
        if (!font_set_load(
                &engine->fonts, ENGINE_MEMORY(engine), fonts->sans_path,
                fonts->serif_path, fonts->sans_italic_path,
                fonts->sans_bold_path, fonts->serif_bold_path,
                fonts->metric_sans_path, fonts->metric_sans_bold_path,
                fonts->maximum_total_bytes)) {
            browser_engine_set_error_code(engine, TILEFINCH_SUBSYSTEM_RENDER,
                           TILEFINCH_DIAGNOSTIC_ALLOCATION_FAILED,
                           "font-load", "bounded font loading failed");
            goto failed;
        }
        engine->fonts_ready = true;
    }
    BROWSER_ENGINE_CREATE_MARK(fonts_ready_us);

    if (config->tile_capacity != 0) {
        engine->framebuffer_pixels =
            (size_t) config->device.framebuffer_width
            * (size_t) config->device.framebuffer_height;
        engine->framebuffer = budget_calloc_category(
            ENGINE_MEMORY(engine), BUDGET_CATEGORY_RENDER,
            engine->framebuffer_pixels, sizeof(*engine->framebuffer));
        if (engine->framebuffer == NULL) {
            browser_engine_set_error_code(engine, TILEFINCH_SUBSYSTEM_RENDER,
                           TILEFINCH_DIAGNOSTIC_ALLOCATION_FAILED,
                           "framebuffer-allocation",
                           "bounded framebuffer allocation failed");
            goto failed;
        }
#ifdef TILEFINCH_LIBRARY_DISPLAY
        tf_damage_reset(&engine->damage);
#endif
    }
    BROWSER_ENGINE_CREATE_MARK(framebuffer_ready_us);
    TF_PROBE(browser_engine_create_finished(engine, &create_probe));
    (void) browser_engine_emit_diagnostic(
        engine, TILEFINCH_DIAGNOSTIC_INFO,
        TILEFINCH_SUBSYSTEM_ENGINE, TILEFINCH_DIAGNOSTIC_LIFECYCLE,
        "engine-created", config->device.name, config->memory_limit,
        engine->framebuffer_pixels * sizeof(*engine->framebuffer));
    copy_error(error, error_capacity, "");
#undef BROWSER_ENGINE_CREATE_MARK
    return engine;

failed: {
        char retained[sizeof(engine->last_error)];
        snprintf(retained, sizeof(retained), "%s", engine->last_error);
        if (browser_engine_shutdown(engine)) free(engine);
        copy_error(error, error_capacity, retained);
        return NULL;
    }
}

BrowserEngine *browser_engine_create(const BrowserConfig *config,
                                     char *error, size_t error_capacity)
{
    return create_engine(config, NULL, NULL, error, error_capacity);
}

#ifdef TILEFINCH_HOST_VIEWS
BrowserEngine *browser_engine_create_shared(const BrowserConfig *config, Budget *shared,
                                            char *error, size_t capacity)
{
    return shared ? create_engine(config, shared, NULL, error, capacity) : NULL;
}

BrowserEngine *browser_engine_create_profiled(const BrowserConfig *config, Budget *shared,
    BrowserSession *profile, char *error, size_t capacity)
{
    if (!shared || !profile) return NULL;
    return create_engine(config, shared, profile, error, capacity);
}
#endif

bool browser_engine_creation_metrics(
    const BrowserEngine *engine, BrowserEngineCreationMetrics *metrics)
{
    if (metrics != NULL) *metrics = (BrowserEngineCreationMetrics) {0};
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    if (engine == NULL || metrics == NULL) return false;
    *metrics = engine->creation_metrics;
    return true;
#else
    (void) engine;
    return false;
#endif
}

void browser_engine_arm_installed_app_heap(BrowserEngine *engine, bool armed)
{
    if (engine == NULL) return;
    size_t heap = engine->config.javascript.installed_app_heap_limit;
    /* A floor is never allowed to claim the whole page Budget. */
    navigation_arm_next_top_level_heap(
        &engine->navigation,
        armed && heap < engine->config.memory_limit / 4u * 3u ? heap : 0u);
}

bool browser_engine_set_javascript_enabled(
    BrowserEngine *engine, bool enabled)
{
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
        || browser_engine_navigation_pending(engine)) return false;
    engine->config.javascript.enabled = enabled;
    engine->config.javascript.document_scripts_enabled = enabled;
    navigation_enable_scripts(
        &engine->navigation,
        enabled ? engine->config.javascript.heap_limit : 0u,
        enabled ? engine->config.javascript.runtime_timeout_ms : 0u);
    navigation_enable_document_scripts(
        &engine->navigation,
        enabled ? engine->config.javascript.maximum_scripts : 0u,
        enabled ? engine->config.javascript.maximum_total_bytes : 0u,
        enabled ? engine->config.javascript.maximum_file_bytes : 0u,
        enabled ? engine->config.javascript.network_timeout_ms : 0);
    return true;
}

static bool engine_memory_returned(const Budget *budget)
{
    size_t retained = 0;
#ifdef TILEFINCH_LIBRARY_BRIDGE
    retained = tf_app_bundle_charge(budget);
#endif
    return budget->current == retained &&
           budget_active_allocations(budget, NULL) == (retained ? 1u : 0u);
}

bool browser_engine_shutdown(BrowserEngine *engine)
{
    if (engine == NULL) return false;
    if (engine->state == BROWSER_ENGINE_SHUTDOWN) {
        if (active_engine == engine) {
            if (!budget_uninstall_lexbor(ENGINE_MEMORY(engine))) return false;
            active_engine = NULL;
        }
        return engine_memory_returned(ENGINE_MEMORY(engine));
    }
    browser_engine_cancel_navigation(engine, "browser engine shutdown");
    browser_engine_release_outline(engine);
    budget_free(ENGINE_MEMORY(engine), engine->preview_headings);
    engine->preview_headings = NULL;
    budget_free(ENGINE_MEMORY(engine), engine->feed_pending);
    engine->feed_pending = NULL;
    for (size_t i = 0; i < 4; i++) {
        budget_free(ENGINE_MEMORY(engine), engine->feed_routes[i]);
        engine->feed_routes[i] = NULL;
    }
    (void) browser_engine_set_tab_restore(engine, NULL);
    browser_engine_release_page_network(engine);
    (void) provider_cancel(engine);
    /* A page cancellation only invalidates the JPEG completion token; it
       deliberately never waits on entropy decoding. Engine teardown is the
       ownership boundary that must join the worker before destroying the
       page Budget and its retained encoded body. */
    if (
#ifdef TILEFINCH_HOST_VIEWS
        !engine->peer &&
#endif
        !images_decode_worker_shutdown(ENGINE_MEMORY(engine))) {
        browser_engine_set_error_code(engine, TILEFINCH_SUBSYSTEM_ENGINE,
                       TILEFINCH_DIAGNOSTIC_INTERNAL_FAILED,
                       "image-worker-shutdown",
                       "JPEG worker did not quiesce before teardown");
        return false;
    }
    browser_engine_find_clear(engine);
    document_backing_clear(&engine->backing);
    browser_engine_reset_provisional_viewport(engine);
    browser_engine_abort_candidate_shell(engine);
    browser_engine_reset_shell(engine);
    if (engine->navigation_ready) {
        (void) navigation_set_candidate_commit_hooks(
            &engine->navigation, NULL, NULL, NULL, NULL);
        (void) navigation_set_replacement_hooks(
            &engine->navigation, NULL, NULL, NULL);
        navigation_destroy_managed(&engine->navigation);
    }
    engine->navigation_ready = false;
    browser_engine_discard_staged_fonts(engine);
    font_set_withdraw(&engine->fonts);
    if (font_set_loaded_bytes(&engine->fonts) != 0)
        font_set_destroy(&engine->fonts);
    engine->fonts_ready = false;
    budget_set_reclaim_hook(ENGINE_MEMORY(engine), NULL, NULL);
#ifdef TILEFINCH_HOST_VIEWS
    if (!engine->profile || !engine->peer || engine->peer->profile != engine->profile)
#endif
    {
        if (engine->session_ready) ENGINE_SESSION(engine)->content_blocker = NULL;
        content_blocker_destroy(engine->content_blocker);
        if (engine->session_ready) browser_session_destroy(ENGINE_SESSION(engine));
    }
    engine->content_blocker = NULL;
    engine->session_ready = false;
    budget_free(ENGINE_MEMORY(engine), engine->framebuffer);
    engine->framebuffer = NULL;
    engine->framebuffer_pixels = 0;
    engine->state = BROWSER_ENGINE_SHUTDOWN;
#ifdef TILEFINCH_HOST_VIEWS
    if (engine->peer) {
        /* Session and page teardown above only touch this view. The final
           view owns the worker join, balance check and allocator uninstall. */
        active_engine = engine->peer;
        active_engine->peer = NULL;
        engine->peer = NULL;
        engine->shared = NULL;
        budget_set_reclaim_hook(ENGINE_MEMORY(active_engine),
                                browser_engine_reclaim_accelerators, active_engine);
        if (active_engine->config.fonts.enabled)
            font_set_publish(&active_engine->fonts);
        return true;
    }
#endif
    bool clean = engine_memory_returned(ENGINE_MEMORY(engine))
        && budget_categories_reconcile(ENGINE_MEMORY(engine));
    if (!clean) {
        browser_engine_set_error_code(engine, TILEFINCH_SUBSYSTEM_ENGINE,
                       TILEFINCH_DIAGNOSTIC_INTERNAL_FAILED,
                       "engine-shutdown",
                       "browser engine teardown retained memory");
    } else {
        (void) browser_engine_emit_diagnostic(
            engine, TILEFINCH_DIAGNOSTIC_INFO,
            TILEFINCH_SUBSYSTEM_ENGINE, TILEFINCH_DIAGNOSTIC_LIFECYCLE,
            "engine-shutdown", "clean bounded teardown", 0, 0);
    }
    if (active_engine == engine && clean) {
        clean = budget_uninstall_lexbor(ENGINE_MEMORY(engine));
        if (clean) active_engine = NULL;
    }
    return clean;
}

void browser_engine_destroy(BrowserEngine *engine)
{
    if (engine == NULL) return;
    if (browser_engine_shutdown(engine)) free(engine);
}

const BrowserConfig *browser_engine_config(const BrowserEngine *engine)
{
    return engine == NULL ? NULL : &engine->config;
}

const char *browser_engine_last_error(const BrowserEngine *engine)
{
    return engine == NULL ? "browser engine is null" : engine->last_error;
}

long browser_engine_last_tls_verify_result(const BrowserEngine *engine)
{
    return engine == NULL || !engine->navigation_ready
        ? 0 : engine->navigation.last_tls_verify_result;
}

bool browser_engine_last_tls_verify_result_available(
    const BrowserEngine *engine)
{
    return engine != NULL && engine->navigation_ready
        && engine->navigation.last_tls_verify_result_available;
}

bool browser_engine_last_tls_verification_failed(
    const BrowserEngine *engine)
{
    return engine != NULL && engine->navigation_ready
        && engine->navigation.last_tls_verification_failed;
}

TilefinchDiagnosticCode browser_engine_navigation_failure_code(
    const BrowserEngine *engine)
{
    return engine == NULL ? TILEFINCH_DIAGNOSTIC_INVALID_INPUT
                          : engine->last_navigation_failure_code;
}

TilefinchDiagnosticCode browser_engine_last_diagnostic_code(
    const BrowserEngine *engine)
{
    return engine == NULL ? TILEFINCH_DIAGNOSTIC_INVALID_INPUT
                          : engine->last_diagnostic_code;
}

bool browser_engine_metrics(const BrowserEngine *engine,
                            BrowserEngineMetrics *metrics)
{
    if (engine == NULL || metrics == NULL) return false;
    memset(metrics, 0, sizeof(*metrics));
    metrics->state = engine->state;
    metrics->control_bytes = sizeof(*engine) + provider_state_bytes;
    metrics->framebuffer_bytes = engine->framebuffer_pixels
                                 * sizeof(*engine->framebuffer);
    metrics->non_page_memory_reserve =
        engine->config.non_page_memory_reserve;
    metrics->budget_limit = ENGINE_MEMORY(engine)->limit;
    metrics->budget_current = ENGINE_MEMORY(engine)->current;
    metrics->budget_peak = ENGINE_MEMORY(engine)->peak;
    metrics->budget_external_reserved = ENGINE_MEMORY(engine)->external_reserved;
    metrics->budget_external_reserved_peak =
        ENGINE_MEMORY(engine)->external_reserved_peak;
    metrics->session_inline_accounting_bytes =
        ENGINE_SESSION(engine)->accounting_bytes;
    metrics->budget_active_allocations = budget_active_allocations(
        ENGINE_MEMORY(engine), &metrics->budget_largest_allocation);
    metrics->allocation_failures = ENGINE_MEMORY(engine)->failure_count;
    metrics->diagnostics_emitted = engine->diagnostics.emitted;
    metrics->diagnostics_filtered = engine->diagnostics.filtered;
    metrics->last_diagnostic_subsystem = engine->last_diagnostic_subsystem;
    metrics->last_diagnostic_code = engine->last_diagnostic_code;
    metrics->fonts_ready = engine->fonts_ready;
    metrics->controller_ready = engine->controller_ready;
    metrics->render_ready = engine->render_ready;
    metrics->backing_kind = document_backing_kind(&engine->backing);
    if (engine->navigation_ready) {
        const NavigationSession *navigation = &engine->navigation;
        metrics->page_loaded = navigation->page.loaded;
        metrics->loads_started = navigation->loads_started;
        metrics->loads_committed = navigation->loads_committed;
        metrics->loads_cancelled = navigation->loads_cancelled;
        metrics->pages_destroyed = navigation->page_destroys;
        metrics->navigation = navigation->performance;
    }
    if (engine->controller_ready) {
        metrics->controller_focus_moves = engine->controller.focus_moves;
        metrics->controller_activations = engine->controller.activations;
        metrics->controller_text_edits = engine->controller.text_edits;
    }
    if (engine->render_ready) {
        metrics->rendered_frames = engine->render.frames_rendered;
        metrics->unchanged_runtime_frames_suppressed =
            engine->unchanged_runtime_frames_suppressed;
        metrics->maximum_render_us = engine->render.max_frame_us;
        metrics->idle_jobs_scheduled = engine->render.idle_jobs_scheduled;
        metrics->idle_jobs_completed = engine->render.idle_jobs_completed;
        metrics->idle_jobs_cancelled = engine->render.idle_jobs_cancelled;
        metrics->idle_slices = engine->render.idle_slices;
        metrics->idle_slice_overruns = engine->render.idle_slice_overruns;
        metrics->idle_image_admission_skips =
            engine->render.idle_image_admission_skips;
        metrics->idle_work_us = engine->render.idle_us;
        metrics->maximum_idle_slice_us = engine->render.max_idle_slice_us;
        metrics->maximum_idle_unit_us = engine->render.max_idle_unit_us;
        metrics->startup_visual_slices =
            engine->render.startup_visual_slices;
        metrics->startup_visual_us = engine->render.startup_visual_us;
        metrics->maximum_startup_visual_slice_us =
            engine->render.max_startup_visual_slice_us;
        metrics->maximum_startup_visual_unit_us =
            engine->render.max_startup_visual_unit_us;
    }
    return true;
}

bool browser_engine_content_blocker_configure(
    BrowserEngine *engine, ContentBlockerMode mode,
    const char *custom_path)
{
    return engine != NULL && engine->state == BROWSER_ENGINE_ACTIVE
        && content_blocker_configure(
               engine->content_blocker, mode, custom_path);
}

bool browser_engine_content_blocker_set_allowed_sites(
    BrowserEngine *engine, const char *const *sites, size_t count)
{
    return engine != NULL && engine->state == BROWSER_ENGINE_ACTIVE
        && content_blocker_set_allowed_sites(
               engine->content_blocker, sites, count);
}

bool browser_engine_content_blocker_set_paywall_scripts(
    BrowserEngine *engine, bool blocked)
{
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
        || engine->content_blocker == NULL) return false;
    content_blocker_set_paywall_scripts(engine->content_blocker, blocked);
    return true;
}

bool browser_engine_content_blocker_metrics(
    const BrowserEngine *engine, ContentBlockerMetrics *metrics)
{
    return engine != NULL && engine->state == BROWSER_ENGINE_ACTIVE
        && content_blocker_metrics(engine->content_blocker, metrics);
}

/* One idle turn runs these steps in order. A step either lets the turn
   continue or stops it with the turn's return value; the order is
   load-bearing (see browser_engine_idle_steps). The continuations a step
   leaves behind are combined into the turn's result at the end. */
typedef struct {
    bool *visual_changed;
    bool result;
    bool topics_work;
    size_t relayouts_before;
    NavigationResourceWork resource;
    bool video_preview_work;
    bool layout_still_settling;
    bool retarget_work;
    bool retarget_changed;
    bool autofocus_work;
    bool cache_work;
} BrowserIdleTurn;

typedef enum {
    BROWSER_IDLE_CONTINUE,
    BROWSER_IDLE_STOP
} BrowserIdleStepResult;

static BrowserIdleStepResult browser_idle_stop(BrowserIdleTurn *turn,
                                               bool result)
{
    turn->result = result;
    return BROWSER_IDLE_STOP;
}

#ifdef TILEFINCH_APP_PROVIDER
static BrowserIdleStepResult browser_idle_provider_recover(BrowserEngine *engine, BrowserIdleTurn *turn)
{
    bool started = false;
    return provider_recover(engine, &started) ? browser_idle_stop(turn, started) : BROWSER_IDLE_CONTINUE;
}

static BrowserIdleStepResult browser_idle_provider_pump(BrowserEngine *engine, BrowserIdleTurn *turn)
{
    turn->topics_work = provider_pump(engine, turn->visual_changed);
    return turn->visual_changed && *turn->visual_changed
        ? browser_idle_stop(turn, true) : BROWSER_IDLE_CONTINUE;
}
#endif

static TILEFINCH_OUT_OF_LINE BrowserIdleStepResult
browser_idle_web_font_memory(BrowserEngine *engine, BrowserIdleTurn *turn)
{
    bool *visual_changed = turn->visual_changed;
    /* Dropping optional page fonts relieves pressure; it must not wait in
       the startup queue that deliberately delays acquiring more resources.
       The navigation transaction declines while DOM mutations are pending. */
    size_t font_generation = engine->navigation.incremental_relayouts;
    NavigationBackgroundWorkOutcome font_memory_work =
        navigation_run_web_font_memory_work(&engine->navigation);
    if (font_memory_work == NAVIGATION_BACKGROUND_WORK_SOFT_REFUSAL) return browser_idle_stop(turn, true);
    if (font_generation != engine->navigation.incremental_relayouts) {
        (void) controller_rebind_focus(&engine->controller);
        if (!browser_engine_apply_layout_damage(engine)) return browser_idle_stop(turn, false);
        if (visual_changed != NULL) *visual_changed = true;
        return browser_idle_stop(turn, true);
    }
    return BROWSER_IDLE_CONTINUE;
}

static TILEFINCH_OUT_OF_LINE BrowserIdleStepResult
browser_idle_startup_deferral(BrowserEngine *engine, BrowserIdleTurn *turn)
{
    /* Startup script tasks can still change the whole document's geometry.
       Do not compete with them by reading/publishing optional fonts and
       images only to reflow the same page again immediately. The committed
       baseline frame and input remain usable, and tile preparation can run.
       Timers and unrelated fetches do not delay resources. After 128 runtime
       turns even continuously appended scripts stop deferring idle work. */
    bool defer_for_startup = engine->navigation.page.runtime != NULL
        && engine->navigation.page.script_result.runtime_ticks < 128u
        && (engine->font_load != NULL
            || (engine->font_requested_faces & (FontSetFaceMask)
                ~(BROWSER_BASELINE_FONT_FACES | engine->font_failed_faces)) != 0
            || navigation_background_resources_pending(&engine->navigation))
        && script_runtime_has_pending_startup_scripts(engine->navigation.page.runtime);
    if (defer_for_startup) {
        /* Turns are not time: a device advancing 100 ms scripts reaches 128
           turns only after a quarter of a minute, while an in-flight external
           script keeps the predicate true the whole time. Bound the wait by
           the wall clock as well, per runtime. */
        uint64_t now = tilefinch_platform_monotonic_time_us();
        const void *runtime = engine->navigation.page.runtime;
        if (engine->startup_deferral_runtime != runtime
            || engine->startup_deferral_page != engine->navigation.page.instance_id) {
            engine->startup_deferral_runtime = runtime;
            engine->startup_deferral_page = engine->navigation.page.instance_id;
            engine->startup_deferral_started_us = now;
        }
        uint64_t limit = engine->config.startup_resource_deferral_us;
        if (limit != 0 && now >= engine->startup_deferral_started_us
            && now - engine->startup_deferral_started_us >= limit) {
            defer_for_startup = false;
        }
    }
    if (defer_for_startup) {
        (void) tile_cache_run_idle_work(&engine->render,
            engine->config.idle_work_budget_us,
            engine->config.idle_work_maximum_units);
        return browser_idle_stop(turn, true);
    }
    return BROWSER_IDLE_CONTINUE;
}

static TILEFINCH_OUT_OF_LINE BrowserIdleStepResult
browser_idle_layout_completion(BrowserEngine *engine, BrowserIdleTurn *turn)
{
    bool *visual_changed = turn->visual_changed;
    ScriptRuntime *runtime = engine->navigation.page.runtime;
    if (navigation_layout_completion_pending(&engine->navigation)
        && !browser_engine_navigation_pending(engine)
        /* A bounded focus layout's completion waits for pending author
           mutations (navigation_complete_layout_step): the relayout of
           the next runtime turn publishes them first. Until then the
           later idle steps run; stopping here would starve them. */
        && (runtime == NULL
            || !script_runtime_has_pending_mutations(runtime))) {
        /* The provisional screens of an in-place relayout are showing; the
           rest of the page is built here, one attempt per idle slice. Like
           an optional font batch it holds no author state, so a frontend
           may abandon it for new input and it simply starts again. Fonts
           and images wait: their publication would rebuild it anyway.
           A reader waiting at the bottom for the next screens would only
           cancel them again by pressing on (and never get them): in that
           phase a frontend queues further scrolling down instead and still
           yields to anything else. */
        bool awaited =
            navigation_layout_completion_awaited(&engine->navigation);
        const char *completion_phase = awaited
                ? "optional-layout-extension-awaited"
                : "optional-layout-completion";
        unsigned completion_boundary = TILEFINCH_COOPERATE_LAYOUT_COMPLETION
            | (awaited ? TILEFINCH_COOPERATE_EXTENSION_AWAITED : 0u);
        if (!tilefinch_platform_cooperate_at(
                completion_phase, 1, completion_boundary)) {
            (void) tilefinch_platform_cooperate_at(
                completion_phase, 0, completion_boundary);
            return browser_idle_stop(turn, true);
        }
        TF_PROBE_SNAPSHOT(uint64_t, completion_started,
                          tilefinch_platform_monotonic_time_us());
        engine->layout_completion_running = true;
        engine->completion_scrolled = false;
        /* A relayout's served press may have left its fill unfinished; that
           frame is the main loop's now. */
        engine->completion_frame_pending = false;
        NavigationLayoutCompletion completion =
            navigation_complete_layout(&engine->navigation);
        engine->layout_completion_running = false;
        engine->completion_frame_pending = false;
        if (engine->completion_scrolled && visual_changed != NULL)
            *visual_changed = true;
        (void) tilefinch_platform_cooperate_at(
            completion_phase, 0, completion_boundary);
        TF_PROBE(browser_engine_layout_completion(
            engine, (int) completion, completion_started, awaited));
        if (completion == NAVIGATION_LAYOUT_COMPLETION_ADOPTED
            || completion == NAVIGATION_LAYOUT_COMPLETION_EXTENDED) {
            (void) controller_rebind_focus(&engine->controller);
            if (!browser_engine_apply_layout_damage(engine)) return browser_idle_stop(turn, false);
            if (visual_changed != NULL) *visual_changed = true;
        }
        return browser_idle_stop(turn, true);
    }
    /* A just-restored band is readable while it settles. Keep optional
       font/image publications behind its short completion grace period. */
    if (!browser_engine_navigation_pending(engine)
        && engine->navigation.page.layout_provisional
        && engine->navigation.page.layout_completion_retry_us != 0
        && engine->navigation.page.layout_completion_failures == 0)
        return browser_idle_stop(turn, true);
    return BROWSER_IDLE_CONTINUE;
}

static TILEFINCH_OUT_OF_LINE BrowserIdleStepResult
browser_idle_dispatch_page_resource(BrowserEngine *engine, BrowserIdleTurn *turn)
{
    NavigationBackgroundWorkOutcome background_outcome =
        navigation_dispatch_resource(&engine->navigation, turn->resource);
    if (!engine->navigation.page.loaded) {
        /* Some optional continuations report a soft refusal after their
           required, mutation-driven relayout retired the DOM. A soft outcome
           must not let the controller/render shell keep its borrowed graph. */
        return browser_idle_stop(turn, browser_engine_report_retired_update(engine, "background-publication"));
    }
    if (background_outcome == NAVIGATION_BACKGROUND_WORK_HARD_FAILURE) {
        return browser_idle_stop(turn, browser_engine_set_error_code(
            engine, TILEFINCH_SUBSYSTEM_NETWORK,
            TILEFINCH_DIAGNOSTIC_NETWORK_FAILED, "background-resources",
            "background resource continuation failed"));
    }
    return BROWSER_IDLE_CONTINUE;
}

static TILEFINCH_OUT_OF_LINE BrowserIdleStepResult
browser_idle_background_resources(BrowserEngine *engine, BrowserIdleTurn *turn)
{
    bool *visual_changed = turn->visual_changed;
    /* Optional font and image work share one relayout generation: the
       layout-damage step below compares against it. */
    turn->relayouts_before = engine->navigation.incremental_relayouts;
    bool font_publication = false;
    FontSetFaceMask optional = engine->font_requested_faces
        & (FontSetFaceMask) ~(BROWSER_BASELINE_FONT_FACES
                             | engine->font_failed_faces);
    size_t publication_limit =
        engine->config.fonts.maximum_publication_work_units;
    bool font_guarded = optional != 0 && publication_limit != 0
        && engine->navigation.page.loaded
        && engine->navigation.page.layout.layout_work_units
               > publication_limit;
    if (font_guarded) {
        /* Publishing the batch reflows the whole page at roughly its initial
           layout cost. On a page this large that is seconds of blocked
           input for a font change, and each cancelled attempt would only be
           retried; keep the fallback faces for this page instead. */
        TF_PROBE(browser_engine_font_batch_skipped(
            engine, (unsigned) optional, publication_limit));
        /* Policy refusal applies to this layout, not to the font file for
           the engine's lifetime. Later small/provider pages can load it. */
        browser_engine_discard_staged_fonts(engine);
        optional = 0;
    }
    engine->font_publication_guarded = font_guarded;
    const struct {
        FontSetFaceMask bit;
        FontFace *face;
        FontFace *staged;
        const char *path;
    } font_order[] = {
        { FONT_SET_FACE_SERIF, &engine->fonts.serif, &engine->staged_fonts.serif,
          engine->config.fonts.serif_path },
        { FONT_SET_FACE_SANS_ITALIC, &engine->fonts.sans_italic,
          &engine->staged_fonts.sans_italic,
          engine->config.fonts.sans_italic_path },
        { FONT_SET_FACE_SANS_BOLD, &engine->fonts.sans_bold,
          &engine->staged_fonts.sans_bold,
          engine->config.fonts.sans_bold_path },
        { FONT_SET_FACE_METRIC_SANS_BOLD, &engine->fonts.metric_sans_bold,
          &engine->staged_fonts.metric_sans_bold,
          engine->config.fonts.metric_sans_bold_path },
        { FONT_SET_FACE_SERIF_BOLD, &engine->fonts.serif_bold,
          &engine->staged_fonts.serif_bold,
          engine->config.fonts.serif_bold_path }
    };
    if (browser_engine_navigation_pending(engine)) return BROWSER_IDLE_CONTINUE;
    bool local_pending = engine->font_load != NULL;
    for (size_t i = 0; optional && i < sizeof(font_order) / sizeof(font_order[0]); ++i) {
        if ((optional & font_order[i].bit) && !font_order[i].face->loaded)
            local_pending = true;
    }
    turn->resource = navigation_choose_resource(&engine->navigation, local_pending, false);
    if (turn->resource == RESOURCE_YIELD) return browser_idle_stop(turn, true);
    if (turn->resource != RESOURCE_LOCAL_FONT)
        return browser_idle_dispatch_page_resource(engine, turn);

    /* One installed-font read, with a single publication for the staged batch. */
    {
        for (size_t at = 0;
             at < sizeof(font_order) / sizeof(font_order[0]); at++) {
            if ((optional & font_order[at].bit) == 0
                || font_order[at].face->loaded
                || font_order[at].staged->loaded
                || (engine->font_load != NULL
                    && engine->font_loading_face != font_order[at].bit)) {
                continue;
            }
            if (engine->font_load == NULL) {
                size_t loaded = font_set_loaded_bytes(&engine->fonts);
                size_t staged_bytes = font_set_loaded_bytes(&engine->staged_fonts);
                size_t maximum = engine->config.fonts.maximum_total_bytes;
                if (loaded >= maximum || staged_bytes >= maximum - loaded) {
                    engine->font_failed_faces |= font_order[at].bit;
                    break;
                }
                engine->font_load = font_face_load_begin(
                    ENGINE_MEMORY(engine), font_order[at].path,
                    maximum - loaded - staged_bytes);
                if (engine->font_load == NULL) {
                    engine->font_failed_faces |= font_order[at].bit;
                    break;
                }
                engine->font_loading_face = font_order[at].bit;
            }
            FontFaceLoadStatus status = font_face_load_pump(
                engine->font_load, BROWSER_FONT_IDLE_READ_BYTES,
                font_order[at].staged);
            font_face_load_destroy(
                status == FONT_FACE_LOAD_PENDING ? NULL : engine->font_load);
            if (status == FONT_FACE_LOAD_PENDING) break;
            engine->font_load = NULL;
            engine->font_loading_face = 0;
            if (status != FONT_FACE_LOAD_COMPLETE) {
                engine->font_failed_faces |= font_order[at].bit;
                break;
            }
            break;
        }
        bool batch_ready = engine->font_load == NULL;
        FontSetFaceMask staged = 0;
        for (size_t at = 0; at < sizeof(font_order) / sizeof(font_order[0]); at++) {
            if (font_order[at].staged->loaded) staged |= font_order[at].bit;
            if ((optional & font_order[at].bit) != 0
                && (engine->font_failed_faces & font_order[at].bit) == 0
                && !font_order[at].face->loaded
                && !font_order[at].staged->loaded) batch_ready = false;
        }
        if (batch_ready && staged != 0
            && !script_runtime_has_pending_mutations(engine->navigation.page.runtime)
            && tilefinch_platform_monotonic_time_us()
                   >= engine->font_publication_retry_us) {
            /* This transaction can be abandoned without author mutation.
               Let a frontend yield to new input at layout checkpoints; the
               live page keeps its fallback metrics until adoption succeeds. */
            bool publication_allowed = tilefinch_platform_cooperate_at(
                "optional-font-publication", 1,
                TILEFINCH_COOPERATE_OPTIONAL_PUBLICATION);
            if (!publication_allowed) {
                engine->font_publication_retry_us =
                    tilefinch_platform_monotonic_time_us() + UINT64_C(250000);
                (void) tilefinch_platform_cooperate_at(
                "optional-font-publication", 0,
                TILEFINCH_COOPERATE_OPTIONAL_PUBLICATION);
                return browser_idle_stop(turn, true);
            }
            font_publication = true;
            TF_PROBE_SNAPSHOT(uint64_t, font_started_us,
                              tilefinch_platform_monotonic_time_us());
            for (size_t at = 0; at < sizeof(font_order) / sizeof(font_order[0]); at++) {
                if ((staged & font_order[at].bit) == 0) continue;
                *font_order[at].face = *font_order[at].staged;
                memset(font_order[at].staged, 0, sizeof(*font_order[at].staged));
            }
            font_set_mark_bold_faces(&engine->fonts);
            /* Metrics changed in place, not CSS. Reuse font-independent
               styles but remeasure every geometry and ch-dependent value. */
            layout_reuse_cache_begin_font_publication(
                engine->navigation.page.layout_reuse);
            bool adopted = navigation_relayout(&engine->navigation);
            layout_reuse_cache_end_font_publication(
                engine->navigation.page.layout_reuse);
            if (!adopted) {
                /* A supervisor cancel (Circle during idle work) stops the
                   relayout at a cooperate checkpoint. The faces are still
                   good: return them to staging and publish on a later pump
                   instead of dropping the batch for the rest of the page.
                   A refused build keeps the fallback faces for good. */
                bool retry_later = engine->navigation.page.loaded
                    && engine->navigation.layout_build_cancelled;
                if (retry_later) engine->font_publication_retry_us =
                    tilefinch_platform_monotonic_time_us() + UINT64_C(250000);
                for (size_t at = 0; at < sizeof(font_order) / sizeof(font_order[0]); at++) {
                    if ((staged & font_order[at].bit) == 0) continue;
                    if (retry_later) {
                        *font_order[at].staged = *font_order[at].face;
                        memset(font_order[at].face, 0, sizeof(*font_order[at].face));
                    } else {
                        font_face_destroy(font_order[at].face);
                    }
                }
                if (!retry_later) engine->font_failed_faces |= staged;
                layout_reuse_cache_reset(engine->navigation.page.layout_reuse);
            } else {
                tile_cache_invalidate_glyphs(&engine->render);
                if (visual_changed != NULL) *visual_changed = true;
            }
            TF_PROBE(browser_engine_font_batch(
                (unsigned) staged, adopted, font_started_us));
            (void) tilefinch_platform_cooperate_at(
                "optional-font-publication", 0,
                TILEFINCH_COOPERATE_OPTIONAL_PUBLICATION);
        }
    }
    if (font_publication && !engine->navigation.page.loaded) {
        /* The in-place rebuild path retires the page when its relayout
           fails; that must surface like any other retired page rather than
           be reported as a successful idle pump. */
        browser_engine_reset_shell(engine);
        return browser_idle_stop(turn, browser_engine_set_error_code(
            engine, TILEFINCH_SUBSYSTEM_NETWORK,
            TILEFINCH_DIAGNOSTIC_NETWORK_FAILED, "font-publication",
            "web font publication relayout retired the page"));
    }
    return BROWSER_IDLE_CONTINUE;
}

static TILEFINCH_OUT_OF_LINE BrowserIdleStepResult
browser_idle_video_preview(BrowserEngine *engine, BrowserIdleTurn *turn)
{
    bool video_preview_work = turn->resource == RESOURCE_NONE
        && !browser_engine_navigation_pending(engine)
        && !navigation_background_resources_pending(&engine->navigation)
        && navigation_run_linked_video_preview(&engine->navigation);
    turn->video_preview_work = video_preview_work;
    if (video_preview_work && !engine->navigation.page.loaded) {
        browser_engine_reset_shell(engine);
        return browser_idle_stop(turn, browser_engine_set_error_code(engine, TILEFINCH_SUBSYSTEM_NETWORK,
            TILEFINCH_DIAGNOSTIC_NETWORK_FAILED, "video-preview-publication",
            "preview publication relayout retired the page"));
    }
    return BROWSER_IDLE_CONTINUE;
}

static TILEFINCH_OUT_OF_LINE BrowserIdleStepResult
browser_idle_layout_damage(BrowserEngine *engine, BrowserIdleTurn *turn)
{
    bool *visual_changed = turn->visual_changed;
    size_t relayouts_after = engine->navigation.incremental_relayouts;
    if (engine->navigation.incremental_relayouts
            != turn->relayouts_before) {
        /* Optional font and image work share this continuation. Rebind once
           after all of it so neither path can expose a stale focus to input. */
        (void) controller_rebind_focus(&engine->controller);
    }
    if (relayouts_after != turn->relayouts_before) {
        /* The relayout already computed the union of changed command bounds.
           Preserve decoded images, tiles outside that damage, and the active
           frame job rather than destroying the complete render shell for one
           optional font or thumbnail arrival. */
        if (!browser_engine_apply_layout_damage(engine)) return browser_idle_stop(turn, false);
        /* A background image/font continuation committed new layout and
           display commands. The shell refresh alone does not repaint the
           PSP framebuffer; tell the frontend to schedule that frame. */
        if (visual_changed != NULL) *visual_changed = true;
    }
    return BROWSER_IDLE_CONTINUE;
}

static TILEFINCH_OUT_OF_LINE BrowserIdleStepResult
browser_idle_image_retarget(BrowserEngine *engine, BrowserIdleTurn *turn)
{
    /* Autofocus is a commitment of the settled layout, not of the earlier
       parser checkpoint. Run it after optional font/resource work so a
       relayout cannot immediately retire the region we just selected. */
    bool layout_still_settling = turn->resource != RESOURCE_NONE || turn->video_preview_work
        || engine->font_load != NULL
        || navigation_background_resources_pending(&engine->navigation);
    turn->layout_still_settling = layout_still_settling;
    /* Once visible/near images and fonts have settled (even while far
       off-screen encoded-only targets trickle), keep only the painted size of
       each decoded raster, one surface per turn. */
    bool retarget_settling = turn->video_preview_work
        || engine->font_load != NULL
        || (turn->resource != RESOURCE_NONE
            && turn->resource != RESOURCE_DEFERRED_IMAGE)
        || navigation_image_retarget_resources_settling(&engine->navigation);
    if (!retarget_settling) {
        turn->retarget_changed = navigation_run_image_retarget_work(
            &engine->navigation);
        turn->retarget_work = navigation_image_retarget_pending(
            &engine->navigation);
    }
    return BROWSER_IDLE_CONTINUE;
}

static TILEFINCH_OUT_OF_LINE BrowserIdleStepResult
browser_idle_autofocus(BrowserEngine *engine, BrowserIdleTurn *turn)
{
    bool *visual_changed = turn->visual_changed;
    bool autofocus_work = browser_engine_retry_deferred_autofocus(
        engine, turn->layout_still_settling);
    turn->autofocus_work = autofocus_work;
    if (autofocus_work) {
        if (!browser_engine_finish_input(engine, true)) return browser_idle_stop(turn, false);
        if (visual_changed != NULL) *visual_changed = true;
    }
    return BROWSER_IDLE_CONTINUE;
}

static TILEFINCH_OUT_OF_LINE BrowserIdleStepResult
browser_idle_tiles(BrowserEngine *engine, BrowserIdleTurn *turn)
{
    (void) turn;
    (void) tile_cache_run_idle_work(
        &engine->render, engine->config.idle_work_budget_us,
        engine->config.idle_work_maximum_units);
    return BROWSER_IDLE_CONTINUE;
}

static TILEFINCH_OUT_OF_LINE BrowserIdleStepResult
browser_idle_script_cache(BrowserEngine *engine, BrowserIdleTurn *turn)
{
    bool cache_work = false;
    bool turn_quiet = turn->resource != RESOURCE_LOCAL_FONT && turn->resource != RESOURCE_WEB_FONT
        && !turn->video_preview_work && engine->font_load == NULL
        && !turn->autofocus_work && !tile_cache_idle_work_pending(&engine->render);
    bool store_pending = navigation_script_bytecode_pending(
        &engine->navigation);
    if (turn_quiet && turn->retarget_changed && !engine->idle_cache_waited
        && (store_pending
            || browser_session_lazy_bundle_pending_count(
                   ENGINE_SESSION(engine)) != 0
            || browser_session_script_disk_enabled(ENGINE_SESSION(engine)))) {
        /* A turn that already retargeted an image surface defers the
           compiled-script work (a store or a persistent-tier slice) by one
           turn, and not more: the two alternate while both have work, so
           neither starves the other and a turn does at most one of each. */
        engine->idle_cache_waited = true;
        cache_work = true;
    } else if (turn_quiet && store_pending
               && !browser_engine_navigation_pending(engine)) {
        /* The load queued its classic bytecode stores; serialize one per
           quiet turn. Images still arriving do not hold them back (they
           can keep arriving for as long as the page is open); a turn that
           did font, focus or tile work does.
           A large script is one unbreakable unit, so pending input gets
           the checkpoint first and the store waits a turn. */
        engine->idle_cache_waited = false;
        cache_work = !tilefinch_platform_cooperate(
                "script-bytecode-store", 1)
            || navigation_store_pending_script_bytecode(&engine->navigation)
            || navigation_script_bytecode_pending(&engine->navigation);
    } else if (turn_quiet && !browser_engine_navigation_pending(engine)) {
        /* Bundle records waiting for their digest take one slice of
           hashing per quiet turn; then the persistent tier writes what the
           stores above put in RAM, in small slices. Like them neither
           waits for images. */
        engine->idle_cache_waited = false;
        cache_work = browser_session_lazy_bundle_record_maintenance(
                ENGINE_SESSION(engine))
            || browser_session_script_disk_maintenance(ENGINE_SESSION(engine));
    }
    turn->cache_work = cache_work;
    return BROWSER_IDLE_CONTINUE;
}

typedef struct {
    const char *name;
    BrowserIdleStepResult (*run)(BrowserEngine *engine,
                                 BrowserIdleTurn *turn);
} BrowserIdleStep;

/* The order is the scheduling policy. Provider sign-in recovery and pumps
   come first; web-font memory relief precedes the startup deferral that
   holds back new resources; an unfinished in-place layout is completed
   before fonts or images publish onto it; their shared relayout is applied
   once; retargeting, autofocus, tiles and the script cache run only on the
   settled layout. A new continuation adds a row here. */
static const BrowserIdleStep browser_engine_idle_steps[] = {
#ifdef TILEFINCH_APP_PROVIDER
    { "provider-recovery", browser_idle_provider_recover },
    { "provider-pump", browser_idle_provider_pump },
#endif
    { "web-font-memory", browser_idle_web_font_memory },
    { "startup-deferral", browser_idle_startup_deferral },
    { "layout-completion", browser_idle_layout_completion },
    { "background-resources", browser_idle_background_resources },
    { "video-preview", browser_idle_video_preview },
    { "layout-damage", browser_idle_layout_damage },
    { "image-retarget", browser_idle_image_retarget },
    { "autofocus", browser_idle_autofocus },
    { "tiles", browser_idle_tiles },
    { "script-cache", browser_idle_script_cache }
};

#if !defined(__PSP__)
const char *browser_engine_test_idle_step_name(size_t index)
{
    return index < sizeof(browser_engine_idle_steps)
                       / sizeof(browser_engine_idle_steps[0])
        ? browser_engine_idle_steps[index].name : NULL;
}
#endif

bool browser_engine_run_idle_work(
    BrowserEngine *engine, bool *visual_changed)
{
    if (visual_changed != NULL) *visual_changed = false;
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
        || !engine->render_ready) return false;
    BrowserIdleTurn turn = {.visual_changed = visual_changed};
    for (size_t i = 0; i < sizeof(browser_engine_idle_steps)
                               / sizeof(browser_engine_idle_steps[0]); i++) {
        if (browser_engine_idle_steps[i].run(engine, &turn)
                == BROWSER_IDLE_STOP)
            return turn.result;
    }
    return turn.resource != RESOURCE_NONE || turn.topics_work || turn.cache_work
        || turn.autofocus_work || turn.retarget_work || turn.video_preview_work
        || navigation_background_resources_pending(&engine->navigation)
        || tile_cache_idle_work_pending(&engine->render);
}

bool browser_engine_run_deferred_image_work(
    BrowserEngine *engine, bool *visual_changed)
{
    if (visual_changed != NULL) *visual_changed = false;
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
        || !engine->render_ready || browser_engine_navigation_pending(engine)) {
        return false;
    }
    size_t relayouts_before = engine->navigation.incremental_relayouts;
    bool ok = navigation_run_deferred_image_work(&engine->navigation);
    if (!engine->navigation.page.loaded)
        return browser_engine_report_retired_update(engine, "deferred-image-work");
    if (!ok) {
        return browser_engine_set_error_code(
            engine, TILEFINCH_SUBSYSTEM_NETWORK,
            TILEFINCH_DIAGNOSTIC_NETWORK_FAILED, "deferred-image-work",
            "deferred image continuation failed");
    }
    size_t relayouts_after = engine->navigation.incremental_relayouts;
    if (relayouts_after != relayouts_before) {
        (void) controller_rebind_focus(&engine->controller);
        if (!browser_engine_apply_layout_damage(engine)) return false;
        if (visual_changed != NULL) *visual_changed = true;
    }
    return navigation_background_resources_pending(&engine->navigation);
}

void browser_engine_cancel_idle_work(BrowserEngine *engine)
{
    if (engine == NULL || !engine->render_ready) return;
    tile_cache_cancel_idle_work(&engine->render);
}

uint64_t browser_engine_render_shell_serial(const BrowserEngine *engine)
{
    return engine == NULL ? 0 : engine->render_shell_serial;
}

bool browser_engine_set_web_font_mode(BrowserEngine *engine, WebFontMode mode)
{
    if (engine == NULL || mode < WEB_FONTS_ON || mode >= WEB_FONTS_MODE_COUNT) return false;
    engine->config.resources.web_font_mode = mode;
    return navigation_set_web_font_mode(&engine->navigation, mode);
}

bool browser_engine_reclaim_optional_memory(
    BrowserEngine *engine, BrowserOptionalMemoryReclaim *reclaim)
{
    if (reclaim != NULL) memset(reclaim, 0, sizeof(*reclaim));
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE) return false;

    BrowserOptionalMemoryReclaim result = {0};
    if (engine->font_load != NULL
        || font_set_loaded_bytes(&engine->staged_fonts) != 0) {
        size_t before = budget_remaining(ENGINE_MEMORY(engine));
        browser_engine_discard_staged_fonts(engine);
        size_t after = budget_remaining(ENGINE_MEMORY(engine));
        result.font_staging_bytes = after > before ? after - before : 0;
    }
    if (engine->navigation_ready && engine->navigation.page.runtime != NULL) {
        result.javascript_bytes = script_runtime_collect_and_trim(
            engine->navigation.page.runtime);
    }
    if (engine->session_ready) {
        result.session_cache_bytes = browser_session_cache_reclaim(
            ENGINE_SESSION(engine), SIZE_MAX);
    }
    if (engine->render_ready) {
        result.render_cache_bytes = tile_cache_reclaim_optional(
            &engine->render);
    }
    result.total_bytes = result.font_staging_bytes;
    if (result.total_bytes <= SIZE_MAX - result.javascript_bytes) {
        result.total_bytes += result.javascript_bytes;
    } else {
        result.total_bytes = SIZE_MAX;
    }
    if (result.total_bytes <= SIZE_MAX - result.session_cache_bytes) {
        result.total_bytes += result.session_cache_bytes;
    } else {
        result.total_bytes = SIZE_MAX;
    }
    if (result.total_bytes <= SIZE_MAX - result.render_cache_bytes) {
        result.total_bytes += result.render_cache_bytes;
    } else {
        result.total_bytes = SIZE_MAX;
    }
    if (reclaim != NULL) *reclaim = result;
    (void) browser_engine_emit_diagnostic(
        engine, TILEFINCH_DIAGNOSTIC_DEBUG,
        TILEFINCH_SUBSYSTEM_ENGINE, TILEFINCH_DIAGNOSTIC_OK,
        "optional-memory-reclaimed", "", result.total_bytes,
        budget_remaining(ENGINE_MEMORY(engine)));
    return true;
}

static void browser_optional_reclaim_add(
    size_t *total, size_t amount)
{
    if (total == NULL) return;
    *total = amount > SIZE_MAX - *total ? SIZE_MAX : *total + amount;
}

void browser_engine_prepare_optional_memory_reclaim(
    BrowserEngine *engine, size_t target_remaining_bytes,
    BrowserOptionalMemoryReclaimJob *job)
{
    if (job == NULL) return;
    memset(job, 0, sizeof(*job));
    job->target_remaining_bytes = target_remaining_bytes;
    job->phase = BROWSER_OPTIONAL_RECLAIM_FONT_STAGING;
    job->active = engine != NULL
        && engine->state == BROWSER_ENGINE_ACTIVE
        && budget_remaining(ENGINE_MEMORY(engine)) < target_remaining_bytes;
}

bool browser_engine_optional_memory_reclaim_pending(
    const BrowserOptionalMemoryReclaimJob *job)
{
    return job != NULL && job->active;
}

bool browser_engine_pump_optional_memory_reclaim(
    BrowserEngine *engine, BrowserOptionalMemoryReclaimJob *job)
{
    if (job == NULL || !job->active) return true;
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
        || budget_remaining(ENGINE_MEMORY(engine))
               >= job->target_remaining_bytes) {
        job->active = false;
        return true;
    }

    size_t reclaimed = 0;
    switch (job->phase) {
    case BROWSER_OPTIONAL_RECLAIM_FONT_STAGING:
        if (engine->font_load != NULL
            || font_set_loaded_bytes(&engine->staged_fonts) != 0) {
            size_t before = budget_remaining(ENGINE_MEMORY(engine));
            browser_engine_discard_staged_fonts(engine);
            size_t after = budget_remaining(ENGINE_MEMORY(engine));
            reclaimed = after > before ? after - before : 0;
            job->reclaimed.font_staging_bytes = reclaimed;
        }
        job->phase = BROWSER_OPTIONAL_RECLAIM_SESSION_CACHE;
        break;
    case BROWSER_OPTIONAL_RECLAIM_SESSION_CACHE:
        if (engine->session_ready) {
            /* Bound a frame by reclaimed bytes rather than draining the
               entire cache. One oversized oldest entry may exceed the slice,
               but the fixed entry table keeps lookup/free work finite. */
            size_t remaining = budget_remaining(ENGINE_MEMORY(engine));
            size_t deficit = remaining < job->target_remaining_bytes
                ? job->target_remaining_bytes - remaining : 0;
            size_t slice = deficit < 256u * 1024u
                ? deficit : 256u * 1024u;
            reclaimed = browser_session_cache_reclaim(
                ENGINE_SESSION(engine), slice == 0 ? 1u : slice);
            browser_optional_reclaim_add(
                &job->reclaimed.session_cache_bytes, reclaimed);
        }
        if (reclaimed == 0)
            job->phase = BROWSER_OPTIONAL_RECLAIM_RENDER_CACHE;
        break;
    case BROWSER_OPTIONAL_RECLAIM_RENDER_CACHE:
        if (engine->render_ready) {
            reclaimed = tile_cache_reclaim_optional(&engine->render);
            job->reclaimed.render_cache_bytes = reclaimed;
        }
        job->phase = BROWSER_OPTIONAL_RECLAIM_JS_FIRST_GC;
        break;
    case BROWSER_OPTIONAL_RECLAIM_JS_FIRST_GC:
        if (engine->navigation_ready
            && engine->navigation.page.runtime != NULL) {
            (void) script_runtime_collect_and_trim_phase(
                engine->navigation.page.runtime,
                SCRIPT_RUNTIME_COLLECT_FIRST_GC);
        }
        job->phase = BROWSER_OPTIONAL_RECLAIM_JS_SECOND_GC;
        break;
    case BROWSER_OPTIONAL_RECLAIM_JS_SECOND_GC:
        if (engine->navigation_ready
            && engine->navigation.page.runtime != NULL) {
            (void) script_runtime_collect_and_trim_phase(
                engine->navigation.page.runtime,
                SCRIPT_RUNTIME_COLLECT_SECOND_GC);
        }
        job->phase = BROWSER_OPTIONAL_RECLAIM_JS_TRIM;
        break;
    case BROWSER_OPTIONAL_RECLAIM_JS_TRIM:
        if (engine->navigation_ready
            && engine->navigation.page.runtime != NULL) {
            reclaimed = script_runtime_collect_and_trim_phase(
                engine->navigation.page.runtime,
                SCRIPT_RUNTIME_COLLECT_TRIM);
            job->reclaimed.javascript_bytes = reclaimed;
        }
        job->phase = BROWSER_OPTIONAL_RECLAIM_PHASE_COUNT;
        break;
    case BROWSER_OPTIONAL_RECLAIM_PHASE_COUNT:
        break;
    }
    browser_optional_reclaim_add(
        &job->reclaimed.total_bytes, reclaimed);
    if (budget_remaining(ENGINE_MEMORY(engine)) >= job->target_remaining_bytes
        || job->phase >= BROWSER_OPTIONAL_RECLAIM_PHASE_COUNT) {
        job->active = false;
        (void) browser_engine_emit_diagnostic(
            engine, TILEFINCH_DIAGNOSTIC_DEBUG,
            TILEFINCH_SUBSYSTEM_ENGINE, TILEFINCH_DIAGNOSTIC_OK,
            "optional-memory-reclaim-complete", "",
            job->reclaimed.total_bytes, budget_remaining(ENGINE_MEMORY(engine)));
    }
    return !job->active;
}

bool browser_engine_maintain_background_workers(BrowserEngine *engine)
{
    return engine == NULL || images_decode_worker_reap_cancelled(
        ENGINE_MEMORY(engine));
}

const DocumentBacking *browser_engine_document_backing(
    const BrowserEngine *engine)
{
    return engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
        ? NULL : &engine->backing;
}

bool browser_engine_view_snapshot(
    const BrowserEngine *engine, BrowserViewSnapshot *snapshot)
{
    if (snapshot == NULL) return false;
    memset(snapshot, 0, sizeof(*snapshot));
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
        || !engine->navigation_ready)
        return false;

    const NavigationSession *navigation = &engine->navigation;
    const NavigationEntry *entry = navigation_current(navigation);
    const char *pending_url = browser_engine_pending_navigation_url(engine);
    const char *url = pending_url != NULL
        ? pending_url
        : navigation_active_document_url(navigation);
    const char *title = pending_url != NULL
        ? "Opening page"
        : (navigation->page.loaded
               ? navigation->page.document.title
               : (entry == NULL ? NULL : entry->title));
    snprintf(snapshot->url, sizeof(snapshot->url), "%s",
             url == NULL ? "" : url);
    snprintf(snapshot->title, sizeof(snapshot->title), "%s",
             title == NULL ? "" : title);
    snapshot->secure = strncmp(snapshot->url, "https://", 8) == 0;
    snapshot->can_go_back = navigation_neighbor_url(navigation, false) != NULL;
    snapshot->can_go_forward = navigation_neighbor_url(navigation, true) != NULL;
    snapshot->scroll_y = entry == NULL ? 0 : entry->scroll_y;
    snapshot->maximum_scroll_y = viewport_max_scroll_css(
        &navigation->viewport, navigation->page.layout.height);
    snapshot->loading = browser_engine_navigation_pending(engine);
    snapshot->basic_view = navigation->page.basic_presentation;
    snapshot->navigation_generation = navigation->generation;
    snapshot->tls_verify_result = navigation->last_tls_verify_result;
    snapshot->tls_verify_result_available =
        navigation->last_tls_verify_result_available;
    snapshot->tls_verification_failed =
        navigation->last_tls_verification_failed;
    snprintf(snapshot->tls_version, sizeof(snapshot->tls_version), "%s",
             navigation->last_tls_version);
    snprintf(snapshot->tls_peer_issuer,
             sizeof(snapshot->tls_peer_issuer), "%s",
             navigation->last_tls_peer_issuer);

    if (engine->controller_ready) {
        int x = 0, y = 0, width = 0, height = 0;
        if (controller_focused_rect(
                &engine->controller, &x, &y, &width, &height)) {
            snapshot->has_focus = true;
            snapshot->focus_serial = engine->controller.focus_serial;
            snapshot->focus_is_link = engine->controller.focus_kind == CONTROLLER_FOCUS_LINK;
            snapshot->focus_x =
                viewport_css_to_device(&navigation->viewport, x);
            snapshot->focus_y = viewport_css_to_device(
                &navigation->viewport, y - snapshot->scroll_y);
            int right = viewport_css_to_device(
                &navigation->viewport, x + width);
            int bottom = viewport_css_to_device(
                &navigation->viewport,
                y - snapshot->scroll_y + height);
            snapshot->focus_width = right - snapshot->focus_x;
            snapshot->focus_height = bottom - snapshot->focus_y;
            snapshot->focus_has_authored_outline =
                engine->controller.has_authored_focus_outline;
            lxb_dom_node_t *node = controller_focused_node(&engine->controller);
            size_t length = 0;
            const char *label = document_attribute(node, "aria-label", &length);
            if (label == NULL || length == 0)
                label = document_attribute(node, "title", &length);
            if (label != NULL) {
                size_t n = length < sizeof(snapshot->focus_label) - 1u
                    ? length : sizeof(snapshot->focus_label) - 1u;
                /* Do not split a multibyte label at the fixed snapshot bound. */
                while (n < length && n != 0 && ((unsigned char) label[n] & 0xc0u) == 0x80u) n--;
                for (size_t i = 0; i < n; i++)
                    snapshot->focus_label[i] = (unsigned char) label[i] < 0x20u
                        || label[i] == 0x7f ? ' ' : label[i];
                snapshot->focus_label[n] = '\0';
            }
        }
    }
    return true;
}

bool browser_engine_reader_view_active(const BrowserEngine *engine)
{
    return engine && engine->reader_view_owner != 0
        && engine->reader_view_owner == browser_engine_document_id(engine);
}

void browser_engine_suspend_style(BrowserEngine *engine, BrowserSuspendedStyle *saved,
                                  unsigned normal_zoom)
{
    if (!saved || saved->document || (!browser_engine_basic_view_active(engine)
        && !browser_engine_reader_view_active(engine))) return;
    NavigationSession *nav = &engine->navigation;
    *saved = (BrowserSuspendedStyle){nav->page.instance_id, nav->user_css,
                                    nav->user_css_length, browser_engine_page_zoom(engine)};
    nav->user_css = NULL;
    nav->user_css_length = 0;
    (void)navigation_set_page_zoom(nav, normal_zoom);
}

void browser_engine_finish_style(BrowserEngine *engine, BrowserSuspendedStyle *saved)
{
    if (!saved || !saved->document) return;
    NavigationSession *nav = &engine->navigation;
    if (saved->document == browser_engine_document_id(engine) && !nav->user_css) {
        /* Same-document traversal or a refused replacement. */
        nav->user_css = saved->css;
        nav->user_css_length = saved->length;
        (void)navigation_set_page_zoom(nav, saved->zoom);
    } else budget_free(nav->budget, saved->css);
    *saved = (BrowserSuspendedStyle){0};
}

bool browser_engine_basic_view_active(const BrowserEngine *engine)
{
    const NavigationSession *navigation = browser_engine_navigation_view(engine);
    return navigation != NULL && navigation->page.basic_presentation;
}

uint64_t browser_engine_page_generation(const BrowserEngine *engine)
{
    const NavigationSession *navigation =
        browser_engine_navigation_view(engine);
    return navigation == NULL ? 0u : navigation->generation;
}

uint64_t browser_engine_document_id(const BrowserEngine *engine)
{
    const NavigationSession *navigation = browser_engine_navigation_view(engine);
    return navigation != NULL && navigation->page.loaded
        ? navigation->page.instance_id : 0u;
}

bool browser_engine_page_loaded(const BrowserEngine *engine)
{
    const NavigationSession *navigation =
        browser_engine_navigation_view(engine);
    return navigation != NULL && navigation->page.loaded;
}

bool browser_engine_page_script_memory_failed(const BrowserEngine *engine)
{
    const NavigationSession *navigation =
        browser_engine_navigation_view(engine);
    return navigation != NULL
        && (navigation->page.script_memory_limited
            || navigation->page.script_result.host_compile_memory_refusals
                   > navigation_page_late_compile_memory_refusals(
                         &navigation->page)
            || (navigation->page.runtime == NULL
                && navigation->page.script_degradation_observed));
}

bool browser_engine_page_scripts_stopped_for_memory(
    const BrowserEngine *engine)
{
    const NavigationSession *navigation =
        browser_engine_navigation_view(engine);
    return navigation != NULL && navigation->page.loaded
        && navigation->page.script_stop.reason
               == NAVIGATION_SCRIPT_STOP_MEMORY;
}

bool browser_engine_copy_entry_text(
    char *out, size_t capacity, const char *text)
{
    if (out == NULL) return true;
    if (capacity == 0u) return false;
    out[0] = '\0';
    if (text == NULL) text = "";
    size_t length = strnlen(text, capacity);
    if (length >= capacity) return false;
    memcpy(out, text, length + 1u);
    return true;
}

uint64_t browser_engine_document_entry(const BrowserEngine *engine,
                                       char *url, size_t capacity)
{
    if (!url || !capacity) return 0;
    url[0] = 0;
    const NavigationSession *session = browser_engine_navigation_view(engine);
    const NavigationEntry *entry = navigation_current(session);
    if (!navigation_entry_is_same_document(session, entry)
        || !browser_engine_copy_entry_text(url, capacity, entry->url)) return 0;
    return session->page.instance_id;
}

bool browser_engine_current_entry(
    const BrowserEngine *engine, char *url, size_t url_capacity,
    int *scroll_y)
{
    if (url != NULL && url_capacity != 0u) url[0] = '\0';
    if (scroll_y != NULL) *scroll_y = 0;
    const NavigationEntry *entry =
        navigation_current(browser_engine_navigation_view(engine));
    if (entry == NULL
        || !browser_engine_copy_entry_text(url, url_capacity, entry->url)) {
        if (url != NULL && url_capacity != 0u) url[0] = '\0';
        return false;
    }
    if (scroll_y != NULL) *scroll_y = entry->scroll_y;
    return true;
}

bool browser_engine_current_entry_text(
    const BrowserEngine *engine, BrowserHistoryEntryText *text,
    int *scroll_y)
{
    if (text != NULL) {
        text->url[0] = '\0';
        text->title[0] = '\0';
    }
    if (scroll_y != NULL) *scroll_y = 0;
    const NavigationEntry *entry =
        navigation_current(browser_engine_navigation_view(engine));
    if (entry == NULL) return false;
    if (text != NULL
        && (!browser_engine_copy_entry_text(
                text->url, sizeof(text->url), entry->url)
            || !browser_engine_copy_entry_text(
                text->title, sizeof(text->title), entry->title))) {
        text->url[0] = '\0';
        text->title[0] = '\0';
        return false;
    }
    if (scroll_y != NULL) *scroll_y = entry->scroll_y;
    return true;
}

bool browser_engine_history_peek(
    const BrowserEngine *engine, bool forward, char *url,
    size_t url_capacity)
{
    if (url != NULL && url_capacity != 0u) url[0] = '\0';
    const NavigationSession *navigation =
        browser_engine_navigation_view(engine);
    const char *target = navigation_neighbor_url(navigation, forward);
    if (!target || !browser_engine_copy_entry_text(url, url_capacity, target)) {
        if (url != NULL && url_capacity != 0u) url[0] = '\0';
        return false;
    }
    return true;
}

#include "tilefinch/browser_tabs.h"

bool browser_engine_capture_tab(const BrowserEngine *engine, BrowserTabs *tabs)
{
    const NavigationSession *nav = browser_engine_navigation_view(engine);
    return nav && browser_tabs_capture_active(tabs, nav);
}

BrowserTabs *browser_engine_create_tabs(BrowserEngine *engine)
{
    const NavigationSession *nav = browser_engine_navigation_view(engine);
    return nav ? browser_tabs_create(browser_engine_budget(engine), nav) : NULL;
}

bool browser_engine_restore_tab_entries(BrowserEngine *engine,
    NavigationHistoryRecord *records, size_t count, size_t current)
{
    const NavigationSession *nav = browser_engine_navigation_view(engine);
    if (!nav || !records || current >= count) return false;
    const char *old = records[current].title;
    if (nav->page.document.title) records[current].title = nav->page.document.title;
    bool restored = browser_engine_replace_history(engine, records, count, current);
    records[current].title = old;
    return restored;
}

bool browser_engine_focus_kind(const BrowserEngine *engine, ControllerFocusKind *out)
{
    const BrowserController *controller = browser_engine_controller_view(engine);
    if (!controller || !out) return false;
    *out = controller->focus_kind;
    return true;
}

size_t browser_engine_activation_count(const BrowserEngine *engine)
{
    const BrowserController *controller = browser_engine_controller_view(engine);
    return controller ? controller->activations : 0;
}

bool browser_engine_rebind_focus(BrowserEngine *engine)
{
    BrowserController *controller = browser_engine_controller(engine);
    return controller && controller_rebind_focus(controller);
}

bool browser_engine_background_pending(const BrowserEngine *engine)
{
    const NavigationSession *nav = browser_engine_navigation_view(engine);
    return nav && navigation_background_resources_pending(nav);
}

bool browser_engine_bot_wall(const BrowserEngine *engine, NavigationBotWall *wall)
{
    const NavigationSession *nav = browser_engine_navigation_view(engine);
    return nav && wall && navigation_bot_wall(nav, wall);
}

bool browser_engine_viewport(const BrowserEngine *engine, ViewportContext *out)
{
    const NavigationSession *nav = browser_engine_navigation_view(engine);
    if (!nav || !out) return false;
    *out = nav->viewport;
    return true;
}

size_t browser_engine_image_headroom(const BrowserEngine *engine)
{
    const NavigationSession *nav = browser_engine_navigation_view(engine);
    if (!nav) return 0;
    size_t limit = nav->maximum_decoded_image_bytes;
    size_t used = nav->page.images.stats.decoded_bytes;
    return used < limit ? limit - used : 0;
}

bool browser_engine_page_document_url(
    const BrowserEngine *engine, char *url, size_t url_capacity)
{
    if (url != NULL && url_capacity != 0u) url[0] = '\0';
    const NavigationSession *navigation =
        browser_engine_navigation_view(engine);
    if (navigation == NULL
        || !browser_engine_copy_entry_text(
               url, url_capacity, navigation->page.document_url)) {
        if (url != NULL && url_capacity != 0u) url[0] = '\0';
        return false;
    }
    return true;
}

bool browser_engine_committed_location(
    const BrowserEngine *engine, char *url, size_t url_capacity)
{
    if (url == NULL || url_capacity == 0) return false;
    url[0] = '\0';
    const NavigationSession *navigation = browser_engine_navigation_view(engine);
    if (navigation == NULL || !navigation->page.loaded) return false;
    const BrowserEngineNavigationWork *work = &engine->navigation_work;
    const NavigationEntry *entry = navigation_current(navigation);
    if (work->status == BROWSER_NAVIGATION_JOB_PENDING && work->history_move) {
        /* The history target owns the cursor during the load, not the DOM. */
        entry = work->previous_history_index < navigation->history_count
            ? &navigation->history[work->previous_history_index] : NULL;
    }
    const char *location = navigation_document_url_for_entry(navigation, entry);
    return location != NULL && location[0] != '\0'
        && browser_engine_copy_entry_text(url, url_capacity, location);
}

const struct TilefinchContentSecurityPolicy *
browser_engine_page_content_security_policy(const BrowserEngine *engine)
{
    return engine == NULL
        ? NULL : &engine->navigation.page.document.content_security_policy;
}

long browser_engine_last_http_status(const BrowserEngine *engine)
{
    const NavigationSession *navigation =
        browser_engine_navigation_view(engine);
    return navigation == NULL ? 0 : navigation->last_http_status;
}

size_t browser_engine_page_incremental_relayouts(const BrowserEngine *engine)
{
    const NavigationSession *navigation =
        browser_engine_navigation_view(engine);
    return navigation == NULL ? 0u : navigation->incremental_relayouts;
}

#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
bool browser_engine_validation_counters(
    const BrowserEngine *engine, BrowserValidationCounters *counters)
{
    if (counters == NULL) return false;
    memset(counters, 0, sizeof(*counters));
    /* Same gate as the validation reports' former browser_engine_navigation()
       reads: a navigation session, whatever the engine's lifecycle state. */
    if (engine == NULL || !engine->navigation_ready) return false;
    const NavigationSession *navigation = &engine->navigation;
    counters->generation = navigation->generation;
    counters->loaded = navigation->page.loaded;
    counters->incremental_relayouts = navigation->incremental_relayouts;
    counters->full_relayouts = navigation->performance.full_relayouts;
    counters->fast_relayouts = navigation->performance.fast_relayouts;
    counters->layout_us = navigation->performance.layout_us;
    counters->layout_height = navigation->page.layout.height;
    counters->layout_fixed_count = navigation->page.layout.fixed_count;
    counters->layout_text_fingerprint =
        navigation->page.layout.text_fingerprint;
    counters->layout_performance = navigation->page.layout.performance;
    _Static_assert(sizeof(counters->last_cf_mitigated)
                       == sizeof(navigation->last_cf_mitigated),
                   "validation counters copy the whole header value");
    memcpy(counters->last_cf_mitigated, navigation->last_cf_mitigated,
           sizeof(counters->last_cf_mitigated));
    counters->managed_challenge_heap_raises =
        navigation->managed_challenge_heap_raises;
    const NavigationEntry *entry = navigation_current(navigation);
    int64_t top = entry == NULL ? 0 : entry->scroll_y;
    int64_t bottom = top + navigation->viewport.css_height;
    const LayoutDocument *layout = &navigation->page.layout;
    for (size_t i = 0; i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (command->type == DRAW_IMAGE && command->image != NULL
            && command->width >= 32 && command->height >= 32
            && command->y < bottom
            && (int64_t) command->y + command->height > top)
            counters->visible_images++;
    }
    return true;
}
#endif

bool browser_engine_frame_view(
    const BrowserEngine *engine, BrowserFrameView *view)
{
    if (view == NULL) return false;
    memset(view, 0, sizeof(*view));
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
        || engine->framebuffer == NULL)
        return false;
    view->pixels = engine->framebuffer;
    view->pixel_count = engine->framebuffer_pixels;
    view->width = engine->config.device.framebuffer_width;
    view->height = engine->config.device.framebuffer_height;
    view->stride = engine->config.device.framebuffer_width;
    return true;
}

bool browser_engine_frontend_snapshot(
    const BrowserEngine *engine, BrowserFrontendSnapshot *snapshot)
{
    if (snapshot == NULL) return false;
    memset(snapshot, 0, sizeof(*snapshot));
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE)
        return false;
    if (engine->framebuffer != NULL) {
        snapshot->frame.pixels = engine->framebuffer;
        snapshot->frame.pixel_count = engine->framebuffer_pixels;
        snapshot->frame.width = engine->config.device.framebuffer_width;
        snapshot->frame.height = engine->config.device.framebuffer_height;
        snapshot->frame.stride = engine->config.device.framebuffer_width;
    }
    if (engine->navigation_ready)
        snapshot->navigation = &engine->navigation;
    if (engine->controller_ready)
        snapshot->controller = &engine->controller;
    return true;
}

bool browser_engine_fill_frame(BrowserEngine *engine, uint16_t color)
{
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
        || engine->framebuffer == NULL)
        return false;
#ifdef TILEFINCH_LIBRARY_DISPLAY
    if (engine->frame_held) return false;
    tf_damage_reset(&engine->damage);
#endif
    for (size_t index = 0; index < engine->framebuffer_pixels; index++)
        engine->framebuffer[index] = color;
    return true;
}

bool browser_engine_set_user_css(
    BrowserEngine *engine, const char *css, size_t length)
{
    if (engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
        || !engine->navigation_ready)
        return false;
    /* The frontend reapplies its presentation policy before each navigation.
       Marking identical CSS dirty forces a still-visible page to rebuild its
       cascade and rediscover images when only its font metrics changed.
       Leave any independently pending rebuild alone. */
    const NavigationSession *nav = &engine->navigation;
    if (nav->user_css_length == length
        && (length == 0 || (css != NULL && nav->user_css != NULL
                            && !memcmp(css, nav->user_css, length))))
        return true;
    return navigation_set_user_css(&engine->navigation, css, length);
}

const NavigationSession *browser_engine_navigation_view(
    const BrowserEngine *engine)
{
    return engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
            || !engine->navigation_ready
        ? NULL : &engine->navigation;
}

const BrowserController *browser_engine_controller_view(
    const BrowserEngine *engine)
{
    return engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
            || !engine->controller_ready
        ? NULL : &engine->controller;
}

const FontFace *browser_engine_font_face(
    const BrowserEngine *engine, FontFamily family)
{
    return engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
            || !engine->fonts_ready
        ? NULL : font_set_face(&engine->fonts, family);
}

const FontFace *browser_engine_font_face_variant(
    const BrowserEngine *engine, FontFamily family, bool italic, bool bold)
{
    return engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
            || !engine->fonts_ready
        ? NULL : font_set_face_variant(
            &engine->fonts, family, italic, bold);
}

const TileCache *browser_engine_render_metrics_view(
    const BrowserEngine *engine)
{
    return engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
            || !engine->render_ready
        ? NULL : &engine->render;
}

Budget *browser_engine_budget(BrowserEngine *engine)
{
    return engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
        ? NULL : ENGINE_MEMORY(engine);
}

BrowserSession *browser_engine_session(BrowserEngine *engine)
{
    return engine == NULL || !engine->session_ready ? NULL : ENGINE_SESSION(engine);
}

const BrowserSession *browser_engine_session_view(const BrowserEngine *engine)
{
    return engine == NULL || !engine->session_ready ? NULL : ENGINE_SESSION(engine);
}

NavigationSession *browser_engine_navigation(BrowserEngine *engine)
{
    return engine == NULL || !engine->navigation_ready
        ? NULL : &engine->navigation;
}

const char *browser_engine_download_offer(const BrowserEngine *engine)
{
    return engine && engine->navigation_work.download_filename[0]
        ? engine->navigation_work.url : NULL;
}

bool browser_engine_take_download_offer(BrowserEngine *engine,
    char *url, size_t url_capacity, char *filename, size_t filename_capacity)
{
    if (engine == NULL || url == NULL || filename == NULL) return false;
    BrowserEngineNavigationWork *work = &engine->navigation_work;
    if (!work->download_filename[0] || strlen(work->url) >= url_capacity
        || strlen(work->download_filename) >= filename_capacity) return false;
    strcpy(url, work->url);
    strcpy(filename, work->download_filename);
    work->download_filename[0] = '\0';
    return true;
}

bool browser_engine_take_media_audio_offer(BrowserEngine *engine,
                                           char *url, size_t url_capacity)
{
    if (engine == NULL || url == NULL) return false;
    BrowserEngineNavigationWork *work = &engine->navigation_work;
    size_t length = strlen(work->media_audio_url);
    if (length == 0 || length >= url_capacity) return false;
    memcpy(url, work->media_audio_url, length + 1u);
    work->media_audio_url[0] = '\0';
    return true;
}

BrowserController *browser_engine_controller(BrowserEngine *engine)
{
    return engine == NULL || !engine->controller_ready
        ? NULL : &engine->controller;
}

FontSet *browser_engine_fonts(BrowserEngine *engine)
{
    return engine == NULL || !engine->fonts_ready ? NULL : &engine->fonts;
}

TileCache *browser_engine_render_shell(BrowserEngine *engine)
{
    return engine == NULL || !engine->render_ready ? NULL : &engine->render;
}

uint16_t *browser_engine_framebuffer(BrowserEngine *engine,
                                     size_t *pixel_count)
{
    if (pixel_count != NULL)
        *pixel_count = engine == NULL ? 0 : engine->framebuffer_pixels;
    return engine == NULL || engine->state != BROWSER_ENGINE_ACTIVE
        ? NULL : engine->framebuffer;
}

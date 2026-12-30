bool navigation_init(NavigationSession *session, Budget *budget,
                     size_t history_capacity)
{
    if (session == NULL || budget == NULL || history_capacity == 0
        || history_capacity > 64) return false;
    memset(session, 0, sizeof(*session));
    session->budget = budget;
    session->history = budget_calloc(budget, history_capacity,
                                     sizeof(*session->history));
    if (session->history == NULL) {
        memset(session, 0, sizeof(*session));
        return false;
    }
    session->history_capacity = history_capacity;
    session->window_name = budget_calloc(budget, 1,
                                         sizeof(*session->window_name));
    if (session->window_name == NULL) {
        budget_free(budget, session->history);
        memset(session, 0, sizeof(*session));
        return false;
    }
    session->window_name->budget = budget;
    session->device_viewport_height = 272;
    session->stream_delivery.chunk_bytes = 16384;
    session->progressive_preview_lookahead_percent = 50;
    /* A relayout that cost a visible fraction of a second shows its first
       screens first; cheaper pages keep the single synchronous build. */
    session->relayout_preview_threshold_us = UINT64_C(150000);
    session->performance.low_memory_last_rollback_available = true;
    return true;
}

void navigation_set_stream_delivery(
    NavigationSession *session, size_t chunk_bytes, uint64_t irregular_seed,
    size_t irregular_max_chunk_bytes, size_t stall_every_chunks,
    size_t cancel_after_bytes, size_t truncate_after_bytes)
{
    if (session == NULL || chunk_bytes > 65536
        || irregular_max_chunk_bytes > 65536) return;
    session->stream_delivery = (FetchStreamOptions) {
        .chunk_bytes = chunk_bytes,
        .irregular_seed = irregular_seed,
        .irregular_max_chunk_bytes = irregular_max_chunk_bytes,
        .stall_every_chunks = stall_every_chunks,
        .cancel_after_bytes = cancel_after_bytes,
        .truncate_after_bytes = truncate_after_bytes
    };
}

void navigation_enable_scripts(NavigationSession *session,
                               size_t js_memory_limit,
                               unsigned timeout_ms)
{
    if (session == NULL) return;
    session->scripts_enabled = js_memory_limit != 0 && timeout_ms != 0;
    session->js_memory_limit = js_memory_limit;
    session->js_timeout_ms = timeout_ms;
    if (!session->scripts_enabled && session->page.runtime != NULL) {
        /* Disabling the global setting is immediate, even if a replacement
           navigation later fails. Keep the already-rendered DOM and retire
           only author realms and their pending callbacks. */
        navigation_retire_current_page_scripts(session);
        session->page.script_result.success = true;
        snprintf(session->page.script_result.summary,
                 sizeof(session->page.script_result.summary),
                 "JavaScript disabled by browser setting");
    }
}

bool navigation_set_script_execution_policy(
    NavigationSession *session, const ScriptExecutionPolicy *policy)
{
    if (session == NULL || policy == NULL
        || session->page.runtime != NULL) return false;
    session->script_execution_policy = *policy;
    return true;
}

void navigation_attach_browser_session(NavigationSession *session,
                                       BrowserSession *browser_session)
{
    if (session != NULL) session->browser_session = browser_session;
}

bool navigation_set_candidate_commit_hooks(
    NavigationSession *session, NavigationCandidatePrepareCallback prepare,
    NavigationCandidateFinalizeCallback abort,
    NavigationCandidateFinalizeCallback commit, void *opaque)
{
    if (session == NULL
        || ((prepare == NULL || abort == NULL || commit == NULL)
            && (prepare != NULL || abort != NULL || commit != NULL))) {
        return false;
    }
    session->candidate_hooks = (NavigationCandidateHooks) {
        .prepare = prepare, .abort = abort, .commit = commit, .opaque = opaque
    };
    return true;
}

bool navigation_set_progressive_paint_hook(
    NavigationSession *session, NavigationProgressivePaintCallback paint,
    void *opaque)
{
    if (session == NULL) return false;
    session->progressive_paint = paint;
    session->progressive_paint_opaque = paint == NULL ? NULL : opaque;
    return true;
}

void navigation_set_deferred_image_ready_hook(
    NavigationSession *session,
    NavigationDeferredImageReadyCallback callback, void *opaque)
{
    if (session == NULL) return;
    session->deferred_image_ready = callback;
    session->deferred_image_ready_opaque = callback == NULL ? NULL : opaque;
}

void navigation_set_image_table_moved_hook(
    NavigationSession *session, NavigationImageTableMovedCallback callback,
    void *opaque)
{
    if (session == NULL) return;
    session->image_table_moved = callback;
    session->image_table_moved_opaque = callback == NULL ? NULL : opaque;
}

bool navigation_set_progressive_preview_lookahead(
    NavigationSession *session, unsigned percent)
{
    if (session == NULL || percent > 200) return false;
    session->progressive_preview_lookahead_percent = percent;
    return true;
}

void navigation_set_progressive_paint_preserves_incumbent(
    NavigationSession *session, bool preserves)
{
    if (session != NULL)
        session->progressive_paint_preserves_incumbent = preserves;
}

bool navigation_set_replacement_mode(
    NavigationSession *session, NavigationReplacementMode mode)
{
    if (session == NULL
        || (mode != NAVIGATION_REPLACEMENT_TRANSACTIONAL
            && mode != NAVIGATION_REPLACEMENT_LOW_MEMORY)) return false;
    session->replacement_mode = mode;
    return true;
}

bool navigation_set_replacement_hooks(
    NavigationSession *session, NavigationReplacementFreezeCallback freeze,
    NavigationReplacementOutcomeCallback outcome, void *opaque)
{
    if (session == NULL || ((freeze == NULL) != (outcome == NULL))) {
        return false;
    }
    session->replacement_freeze = freeze;
    session->replacement_outcome = outcome;
    session->replacement_hook_opaque = opaque;
    return true;
}

void navigation_enable_document_scripts(
    NavigationSession *session, size_t maximum_scripts,
    size_t maximum_total_bytes, size_t maximum_file_bytes,
    long timeout_ms)
{
    if (session == NULL) return;
    session->document_scripts_enabled = maximum_scripts != 0
                                        && maximum_total_bytes != 0
                                        && maximum_file_bytes != 0
                                        && timeout_ms > 0;
    session->maximum_scripts = maximum_scripts;
    session->maximum_script_bytes = maximum_total_bytes;
    session->maximum_script_file_bytes = maximum_file_bytes;
    session->script_timeout_ms = timeout_ms;
}

void navigation_enable_external_resources(
    NavigationSession *session, size_t maximum_stylesheets,
    size_t maximum_stylesheet_bytes, size_t maximum_stylesheet_file_bytes,
    size_t maximum_images, size_t maximum_image_bytes,
    size_t maximum_image_file_bytes, size_t maximum_decoded_image_bytes,
    long timeout_ms)
{
    if (session == NULL || maximum_stylesheets == 0
        || maximum_stylesheet_bytes == 0
        || maximum_stylesheet_file_bytes == 0 || maximum_images == 0
        || maximum_image_bytes == 0 || maximum_image_file_bytes == 0
        || maximum_decoded_image_bytes == 0 || timeout_ms <= 0) return;
    session->external_resources_enabled = true;
    session->maximum_stylesheets = maximum_stylesheets;
    session->maximum_stylesheet_bytes = maximum_stylesheet_bytes;
    session->maximum_stylesheet_file_bytes = maximum_stylesheet_file_bytes;
    session->maximum_images = maximum_images;
    session->maximum_image_bytes = maximum_image_bytes;
    session->maximum_image_file_bytes = maximum_image_file_bytes;
    session->maximum_decoded_image_bytes = maximum_decoded_image_bytes;
    session->resource_timeout_ms = timeout_ms;
}

void navigation_enable_web_fonts(
    NavigationSession *session, size_t maximum_attempts,
    size_t maximum_total_encoded_bytes,
    size_t maximum_single_encoded_bytes,
    size_t maximum_face_backend_bytes, long timeout_ms)
{
#ifndef TILEFINCH_HAVE_FREETYPE
    (void) session;
    (void) maximum_attempts;
    (void) maximum_total_encoded_bytes;
    (void) maximum_single_encoded_bytes;
    (void) maximum_face_backend_bytes;
    (void) timeout_ms;
    return;
#else
    if (session == NULL || maximum_attempts == 0
        || maximum_attempts
               > TILEFINCH_WEB_FONT_FAMILY_LIMIT * 2u
                 * STYLE_WEB_FONT_SOURCE_LIMIT
        || maximum_total_encoded_bytes == 0
        || maximum_single_encoded_bytes == 0
        || maximum_single_encoded_bytes > maximum_total_encoded_bytes
        || maximum_face_backend_bytes == 0 || timeout_ms <= 0) return;
    session->web_fonts_enabled = true;
    session->maximum_font_attempts = maximum_attempts;
    session->maximum_font_bytes = maximum_total_encoded_bytes;
    session->maximum_font_file_bytes = maximum_single_encoded_bytes;
    session->maximum_font_face_backend_bytes = maximum_face_backend_bytes;
    session->font_timeout_ms = timeout_ms;
#endif
}

bool navigation_set_user_css(NavigationSession *session, const char *css,
                             size_t length)
{
    if (session == NULL || session->budget == NULL
        || (css == NULL && length != 0) || length > 128 * 1024) return false;
    char *copy = NULL;
    if (length != 0) {
        copy = budget_malloc(session->budget, length + 1);
        if (copy == NULL) return false;
        memcpy(copy, css, length);
        copy[length] = '\0';
    }
    budget_free(session->budget, session->user_css);
    session->user_css = copy;
    session->user_css_length = length;
    session->style_rebuild_required = true;
    return true;
}

bool navigation_set_page_zoom(NavigationSession *session, unsigned percent)
{
    if (session == NULL || !viewport_page_zoom_valid(percent)) return false;
    session->page_zoom_percent = percent;
    return true;
}

void navigation_set_reader_candidate_mode(NavigationSession *session,
                                          bool enabled)
{
    if (session != NULL) session->prepare_reader_candidates = enabled;
}

void navigation_enable_frame_capability_trace(NavigationSession *session,
                                              bool enabled)
{
    if (session != NULL) session->trace_frame_capabilities = enabled;
}

void navigation_enable_page_capability_trace(NavigationSession *session,
                                             bool enabled)
{
    if (session != NULL) session->trace_page_capabilities = enabled;
}

void navigation_enable_diagnostic_frame_safari(NavigationSession *session,
                                               bool enabled)
{
    if (session != NULL) session->diagnostic_frame_safari = enabled;
}

void navigation_set_fixed_script_memory_limits(NavigationSession *session,
                                               bool fixed)
{
    if (session != NULL) session->fixed_script_memory_limits = fixed;
}

void navigation_arm_next_top_level_heap(NavigationSession *session,
                                        size_t heap_limit)
{
    if (session != NULL) session->next_top_level_js_heap = heap_limit;
}

void navigation_arm_next_commit_local(NavigationSession *session, bool armed)
{
    if (session != NULL) session->next_commit_local = armed;
}

void navigation_arm_next_commit_installed_app(NavigationSession *session,
                                              bool armed)
{
    if (session != NULL) session->next_commit_installed_app = armed;
}

_Static_assert(NAVIGATION_PRELOAD_LIMIT <= SCRIPT_PRELOADED_SCRIPT_LIMIT,
               "the map of preloaded scripts has room for every preload");

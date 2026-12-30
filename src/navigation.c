/* Navigation owner: session setup and configuration (configuration.inc),
   the page lifecycle the other navigation units share
   (page_lifecycle.inc), and teardown. The rest of the owner is in
   src/navigation/; navigation_internal.h is its map. */

#include "navigation/navigation_internal.h"

/* last_error stays a plain status: the frontends show it. The numbers go to
   the diagnostic record beside it. */
void navigation_note_layout_failure(
    NavigationSession *session, unsigned phase, bool cancelled,
    size_t refusals)
{
    snprintf(session->last_error, sizeof(session->last_error), "%s",
             NAVIGATION_LAYOUT_FAILED_ERROR);
    session->last_layout_failure = (NavigationLayoutFailure) {
        .phase = phase,
        .cancelled = cancelled,
        .refusals = refusals,
        .current = session->budget->current,
        .limit = session->budget->limit
    };
}

#include "navigation/navigation_probes.h"
#include "navigation/page_lifecycle.inc"
#include "navigation/configuration.inc"
#include "navigation/diagnostics.inc"

uint64_t navigation_begin(NavigationSession *session)
{
    if (session == NULL) return 0;
    session->committed_scroll_reflection_pending = false;
    navigation_refresh_supersede(session);
    navigation_keep_history_states(session);
    session->visit = session->next_visit;
    session->next_visit = SCRIPT_VISIT_NAVIGATE;
    session->generation++;
    if (session->generation == 0) session->generation++;
    navigation_hand_history_replace(session);
    session->cancelled = false;
    session->navigation_started_us = navigation_now_us();
    navigation_reset_attempt_diagnostics(session);
    /* Direct navigation_commit_html callers do not pass through the
       asynchronous load-state metric reset. A prior provisional paint must
       never suppress the next navigation's preview/image continuation. */
    session->performance.partial_paints = 0;
    session->loads_started++;
    tilefinch_work_begin_document(session);
    return session->generation;
}

void navigation_cancel(NavigationSession *session, uint64_t generation)
{
    if (session == NULL || generation == 0
        || !navigation_attempt_current(session, generation)) return;
    session->cancelled = true;
    session->loads_cancelled++;
}

/* A queued target belongs to this page. Validate its weak identity before
   consulting the DOM, both during relayout and on every async resume. */
bool navigation_deferred_target_live(
    const NavigationPage *page, const ImagePriorityTarget *target)
{
    if (page == NULL || target == NULL || target->node == NULL) return false;
    if (target->source != NULL
        && page->deferred_image_sheet_generation
               != page->stylesheet.build_generation) {
        return false;
    }
    return target->weak_handle == 0
        || (page->runtime != NULL && script_runtime_node_handle_resolve_connected(
                page->runtime, target->weak_handle) == target->node);
}

void navigation_destroy(NavigationSession *session)
{
    if (!session) return;
    Budget *budget = session->budget;
    navigation_destroy_managed(session);
    /* Direct owners have no outer worker coordinator. */
    (void) images_decode_worker_shutdown(budget);
}

void navigation_destroy_managed(NavigationSession *session)
{
    navigation_page_destroy(session);
    navigation_compiled_stylesheet_cache_discard(session);
    if (session->budget != NULL) {
        for (size_t i = 0; i < session->history_count; i++) {
            navigation_entry_destroy(session->budget, &session->history[i]);
        }
        budget_free(session->budget, session->history);
        budget_free(session->budget, session->user_css);
        budget_free(session->budget, session->form_submission_body);
        script_window_name_release(session->window_name);
        budget_free(session->budget, session->window_name);
    }
    memset(session, 0, sizeof(*session));
}

#ifndef __PSP__
/* Exercise the transfer/retirement ordering without a site fixture or an
   allocator-dependent OOM threshold. The production teardown is the oracle. */
void navigation_test_retired_stream_teardown(NavigationSession *session);
void navigation_test_retired_stream_teardown(NavigationSession *session)
{
    NavigationDocumentStream stream = {
        .session = session,
        .runtime = session->page.runtime,
        .runtime_transferred = true,
        .scheduler_transferred = true
    };
    navigation_retire_current_page_scripts(session);
    navigation_stream_destroy_staging(&stream);
}
#endif

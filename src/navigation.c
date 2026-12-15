#include "tilefinch/navigation.h"
#ifdef TILEFINCH_LIBRARY_BRIDGE
#include "app_bridge.h"
#endif
#include "tilefinch/feed_view.h"
#include "tilefinch/file_download.h"
#include "tilefinch/preview_policy.h"
#include "diagnostic_trace.h"
#include "tilefinch_test_faults.h"
#include "layout_validation_diff.h"
#include "tilefinch_compiler.h"
#include "navigation_staging_policy.h"
#include "navigation_resource_work.h"
#include "stylesheet_inputs.h"
#include "tilefinch/content_blocker.h"
#include "tilefinch/declarative_refresh.h"
#include "tilefinch/fetch.h"
#include "tilefinch/frame_sandbox.h"
#include "tilefinch/frame_lite.h"
#include "tilefinch/image_retarget.h"
#include "tilefinch/linked_video_preview.h"
#include "tilefinch/media_capture.h"
#include "tilefinch/media_discovery.h"
#include "tilefinch/media_mp3.h"
#include "tilefinch/script_loader.h"
#include "tilefinch/platform.h"
#include "tilefinch/pixel_math.h"
#include "tilefinch/render.h"
#include "tilefinch/request_context.h"
#include "tilefinch/resource_integrity.h"
#include "tilefinch/site_identity.h"
#include "tilefinch/site_adapter.h"
#include "tilefinch/url.h"
#include "tilefinch/web_crypto.h"
#include "tilefinch/work_vector.h"
#include "tilefinch/work_ledger.h"

#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include <lexbor/ns/const.h>

#define budget_malloc(b, s) budget_malloc_category((b), BUDGET_CATEGORY_NAVIGATION, (s))
#define budget_calloc(b, n, s) budget_calloc_category((b), BUDGET_CATEGORY_NAVIGATION, (n), (s))
#define budget_realloc(b, p, s) budget_realloc_category((b), BUDGET_CATEGORY_NAVIGATION, (p), (s))

#define NAVIGATION_DOM_TRAVERSAL_NODE_LIMIT 65536u


/* The frame and page capability traces are host-lab instrumentation: only
   interactive_main.c enables them. A PSP build without tracing or the
   validation log reads them as constant false, so the probe scripts, report
   formatting and stack-source capture they guard are compiled out. */
#if defined(TILEFINCH_NO_TRACE) && !defined(TILEFINCH_PSP_VALIDATION_LOG)
#define NAVIGATION_TRACES_FRAME_CAPABILITIES(session) ((void) (session), false)
#define NAVIGATION_TRACES_PAGE_CAPABILITIES(session) ((void) (session), false)
#define NAVIGATION_CAPABILITY_TRACES_COMPILED 0
#else
#define NAVIGATION_CAPABILITY_TRACES_COMPILED 1
#define NAVIGATION_TRACES_FRAME_CAPABILITIES(session) \
    ((session)->trace_frame_capabilities)
#define NAVIGATION_TRACES_PAGE_CAPABILITIES(session) \
    ((session)->trace_page_capabilities)
#endif

/* Counters only tests, the host lab and the validation log read
   (NavigationRefreshStats beyond its chain guard and the refresh's counted
   latch, installed_app_heap_raises): builds without tracing or that log keep
   the fields but never fill them. */
#if defined(TILEFINCH_NO_TRACE) && !defined(TILEFINCH_PSP_VALIDATION_LOG)
#define NAVIGATION_TEST_COUNTERS 0
#else
#define NAVIGATION_TEST_COUNTERS 1
#endif

/* Navigation remains one private translation unit so candidate/page state is
   never exported.  The ordered implementation seams mirror its lifecycle. */
static void navigation_bind_node_retirement(NavigationSession *session);
static void navigation_attach_history(NavigationSession *session);

/* last_error stays a plain status: the frontends show it. The numbers go to
   the diagnostic record beside it. */
static void navigation_note_layout_failure(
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

#include "navigation/page_lifecycle.inc"
#include "navigation/frames.inc"
#include "navigation/declarative_refresh.inc"
#include "navigation/configuration.inc"
#include "navigation/document_stream.inc"
#include "navigation/stylesheet_checkpoint.inc"
#include "navigation/stream_runtime.inc"
#include "navigation/parser_script_checkpoint.inc"
#include "navigation/style_prepare.inc"
/* Candidate adoption is a distinct transactional boundary. */
#include "navigation/commit_transaction.inc"
#include "navigation/progressive_preview.inc"
#include "navigation/commit_html.inc"
#include "navigation/load_state.inc"
#include "navigation/history.inc"
#include "navigation/mutation_classify.inc"
#include "navigation/style_sources.inc"
#include "navigation/layout_reuse.inc"
/* A queued target belongs to this page. Validate its weak identity before
   consulting the DOM, both during relayout and on every async resume. */
static bool navigation_deferred_target_live(
    const NavigationPage *page, const ImagePriorityTarget *target)
{
    return target->node != NULL && (target->weak_handle == 0
        || (page->runtime != NULL && script_runtime_node_handle_resolve_connected(
                page->runtime, target->weak_handle) == target->node));
}

#include "navigation/relayout.inc"
#include "navigation/geometry_proof.inc"
#include "navigation/deferred_images.inc"
#include "navigation/runtime_advance.inc"
#include "navigation/events.inc"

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
    page_destroy(session);
    navigation_compiled_stylesheet_cache_discard(session);
    if (session->budget != NULL) {
        for (size_t i = 0; i < session->history_count; i++) {
            entry_destroy(session->budget, &session->history[i]);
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

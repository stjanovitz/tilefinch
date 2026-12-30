#include "tilefinch/budget.h"
#include "tilefinch/content_blocker.h"
#include "tilefinch/fetch.h"
#include "tilefinch/image_retarget.h"
#include "tilefinch/layout.h"
#include "tilefinch/media_discovery.h"
#include "tilefinch/navigation.h"
#include "tilefinch/platform.h"
#include "tilefinch/render.h"
#include "tilefinch/script_loader.h"
#include "tilefinch/site_adapter.h"
#include "tilefinch/style.h"
#include "tilefinch/user_agent.h"
#include "tilefinch/work_vector.h"
#include "../src/image_decode_internal.h"
#include "../src/image_svg_decode_internal.h"
#include "../src/js_runtime_internal.h"
#include "../src/layout_internal.h"
#include "../src/navigation_staging_policy.h"
#include "../src/style_match_internal.h"
#include "../src/style_scopes.h"
#include "../src/psp_navigation_watchdog.h"
#include "../src/tilefinch_test_faults.h"
#include "tilefinch_test_clocks.h"
#include "bootstrap_resident_probe.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <zlib.h>

#ifndef TILEFINCH_TEST_SOURCE_DIR
#define TILEFINCH_TEST_SOURCE_DIR "."
#endif

#define MIB (1024u * 1024u)

static lxb_dom_node_t *test_find_id(lxb_dom_node_t *node, const char *id);
static bool test_resumable_initial_layout_pressure(void);
static bool test_runtime_navigation_releases_large_incumbent(void);
/* Private deterministic seam implemented by navigation_load.c for this test
   executable; zero restores the production realm source-policy bound. */
void navigation_test_set_parser_script_stage_work_limit(size_t limit);
void navigation_test_set_parser_script_stage_elapsed_us(uint64_t elapsed_us);
void navigation_test_set_parser_script_stage_time_limit_us(uint64_t limit_us);
void navigation_test_retired_stream_teardown(NavigationSession *session);

static bool replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-stream", error,
        sizeof(error));
}

static bool parser_checkpoint_replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-parser-checkpoint",
        error, sizeof(error));
}

static bool parser_script_circuit_replay_begin(bool work_bound)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        work_bound
            ? TILEFINCH_TEST_SOURCE_DIR
                "/fixtures/http-parser-script-work-circuit"
            : TILEFINCH_TEST_SOURCE_DIR
                "/fixtures/http-parser-script-circuit",
        error, sizeof(error));
}

static bool parser_script_transport_failures_replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR
            "/fixtures/http-parser-script-transport-failures",
        error, sizeof(error));
}

static bool parser_script_time_circuit_replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR
            "/fixtures/http-parser-script-time-circuit",
        error, sizeof(error));
}

static bool parser_script_preload_time_replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR
            "/fixtures/http-parser-script-preload-time",
        error, sizeof(error));
}

static bool parser_script_failure_reset_replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR
            "/fixtures/http-parser-script-failure-reset",
        error, sizeof(error));
}

static bool parser_script_work_failure_replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR
            "/fixtures/http-parser-script-work-failure",
        error, sizeof(error));
}

static bool parser_script_policy_refusal_replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR
            "/fixtures/http-parser-script-policy-refusal",
        error, sizeof(error));
}

static bool parser_script_sri_refusal_replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR
            "/fixtures/http-parser-script-sri-refusal",
        error, sizeof(error));
}

static bool parser_script_work_external_replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR
            "/fixtures/http-parser-script-work-external",
        error, sizeof(error));
}

static bool parser_script_file_overflow_replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR
            "/fixtures/http-parser-script-file-overflow",
        error, sizeof(error));
}

static bool parser_script_work_failed_body_replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR
            "/fixtures/http-parser-script-work-failed-body",
        error, sizeof(error));
}

static bool parser_script_mutation_rebind_replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR
            "/fixtures/http-parser-script-mutation-rebind",
        error, sizeof(error));
}

static bool parser_script_stage_clock_replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-parser-script-stage-clock",
        error, sizeof(error));
}

static bool parser_classic_import_replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-parser-classic-import",
        error, sizeof(error));
}

static bool parser_script_mutation_time_replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR
            "/fixtures/http-parser-script-mutation-time",
        error, sizeof(error));
}

static bool parser_mutation_fixture_replay_begin(const char *fixture)
{
    char directory[512];
    char error[256] = {0};
    int written = snprintf(directory, sizeof(directory), "%s/fixtures/%s",
                           TILEFINCH_TEST_SOURCE_DIR, fixture);
    return written > 0 && (size_t) written < sizeof(directory)
        && fetch_trace_replay_begin(directory, error, sizeof(error));
}

static bool parser_script_late_ssr_replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-parser-script-late-ssr",
        error, sizeof(error));
}

static bool resource_only_shed_replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-resource-only-shed",
        error, sizeof(error));
}

static bool progressive_preview_replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-progressive-preview",
        error, sizeof(error));
}

static bool progressive_visual_readiness_replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR
            "/fixtures/http-progressive-visual-readiness",
        error, sizeof(error));
}

static bool stylesheet_cache_nonce_replay_begin(bool allowed)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        allowed
            ? TILEFINCH_TEST_SOURCE_DIR
                "/fixtures/http-stylesheet-cache-nonce-good"
            : TILEFINCH_TEST_SOURCE_DIR
                "/fixtures/http-stylesheet-cache-nonce-bad",
        error, sizeof(error));
}

static bool stylesheet_cache_metadata_replay_begin(unsigned variant)
{
    const char *directory = variant == 1
        ? "/fixtures/http-stylesheet-cache-metadata-integrity"
        : (variant == 2
              ? "/fixtures/http-stylesheet-cache-metadata-crossorigin"
              : "/fixtures/http-stylesheet-cache-metadata-base");
    char path[512], error[256] = {0};
    int length = snprintf(path, sizeof(path), "%s%s",
                          TILEFINCH_TEST_SOURCE_DIR, directory);
    return length > 0 && (size_t) length < sizeof(path)
        && fetch_trace_replay_begin(path, error, sizeof(error));
}

static bool background_image_continuation_replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR
            "/fixtures/http-background-image-continuation",
        error, sizeof(error));
}

static bool deferred_document_images_replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR
            "/fixtures/http-deferred-document-images",
        error, sizeof(error));
}

static bool canvas_taint_replay_begin(void)
{
    char error[256] = {0};
    /* Response-keyed replay: this test is about canvas policy, not the
       request-header shape of an image fetch, and it must not go stale when
       that shape changes. */
    return fetch_trace_replay_begin_response_keyed(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-canvas-taint",
        error, sizeof(error));
}

static bool deferred_document_images_partial_failure_replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR
            "/fixtures/http-deferred-document-images-partial-failure",
        error, sizeof(error));
}

static bool streaming_preview_replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-stream-preview",
        error, sizeof(error));
}

static bool streaming_preview_empty_replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-stream-preview-empty",
        error, sizeof(error));
}

static bool resumable_layout_replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-resumable-layout",
        error, sizeof(error));
}

static bool streaming_preview_css_failure_replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR
            "/fixtures/http-stream-preview-css-failure",
        error, sizeof(error));
}

static bool csp_gate_replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-csp-gate",
        error, sizeof(error));
}

typedef struct {
    size_t calls;
    size_t rollbacks;
    size_t boxes;
    bool candidate_loaded;
    bool tail_visible;
    bool unresolved_external_visuals;
    bool painted_image;
    bool script_ran_at_paint;
    bool fail_after_paint;
    size_t resolved_images;
} ProgressivePreviewProbe;

static size_t layout_resolved_images(const LayoutDocument *layout)
{
    size_t resolved = 0;
    for (size_t i = 0; i < layout->count; i++) {
        if (layout->commands[i].type == DRAW_IMAGE
            && layout->commands[i].image != NULL) resolved++;
    }
    return resolved;
}

static bool capture_progressive_preview(
    void *opaque, NavigationSession *candidate,
    const LayoutDocument *layout)
{
    ProgressivePreviewProbe *probe = opaque;
    if (probe == NULL || candidate == NULL) return false;
    if (layout == NULL) {
        probe->rollbacks++;
        return true;
    }
    probe->calls++;
    probe->boxes = layout->count;
    probe->candidate_loaded = candidate->page.loaded;
    probe->unresolved_external_visuals =
        layout->unresolved_external_visuals;
    for (size_t i = 0; i < layout->count; i++) {
        if (layout->commands[i].type == DRAW_IMAGE) {
            probe->painted_image = true;
            if (layout->commands[i].image != NULL) probe->resolved_images++;
        }
    }
    for (size_t i = 0; i < layout->node_box_count; i++) {
        size_t length = 0;
        if (document_attribute(
                layout->node_boxes[i].node, "data-script-ran", &length)
            != NULL) {
            probe->script_ran_at_paint = true;
        }
        const char *id = document_attribute(
            layout->node_boxes[i].node, "id", &length);
        if (id != NULL && length == 4 && memcmp(id, "tail", 4) == 0) {
            probe->tail_visible = true;
        }
    }
    /* Optional resource caches may be the next allocation. Refuse the
       authoritative layout itself, not whichever allocation happens first. */
    if (probe->fail_after_paint)
        tilefinch_test_faults()->cancel_next_layout_cooperate = true;
    return layout->count != 0;
}

static bool finish_bounded(NavigationLoad *load,
                           const NavigationLoadQuota *quota);

static bool test_progressive_preview_is_bounded_and_transient(void)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    ProgressivePreviewProbe probe = {0};
    bool ready = lexbor_installed
        && navigation_init(&navigation, &budget, 4)
        && navigation_set_progressive_paint_hook(
               &navigation, capture_progressive_preview, &probe)
        && progressive_preview_replay_begin();
    if (ready) {
        navigation_enable_scripts(&navigation, 3 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 32 * 1024, 16 * 1024, 1000);
        navigation_enable_external_resources(
            &navigation, 2, 32 * 1024, 16 * 1024,
            2, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool loaded = ready && navigation_load_url(
        &navigation, generation, "https://progressive.test/document",
        4096, 1000, 480, NULL, NULL, true);
    bool ok = loaded
        && probe.calls == 1 && probe.boxes != 0 && !probe.candidate_loaded
        && navigation.performance.progressive_layout_attempts == 1
        && navigation.performance.progressive_layout_skips == 0
        && navigation.performance.progressive_layout_failures == 0
        /* The image-incomplete preview is always transient, even when its
           bounded DOM prefix happens to cover this small fixture. The
           authoritative pass must still materialize the inline SVG. */
        && navigation.performance.partial_layouts == 1
        && navigation.performance.partial_paints == 1
        /* Inline SVG remains authoritative-only; the direct priority list
           accepts visible HTML image sources without guessing inherited CSS
           or consuming resource quota out of document order. */
        && navigation.performance.progressive_image_priority_nodes == 0
        && navigation.performance.progressive_image_priority_loaded == 0
        && navigation.page.runtime == NULL
        && probe.resolved_images
            < layout_resolved_images(&navigation.page.layout)
        && navigation.performance.first_layout_us != 0
        && navigation.performance.first_paint_us != 0
        && navigation.page.loaded
        && strcmp(navigation.page.document.title,
                  "Progressive preview") == 0;
    if (ready) fetch_trace_end();
    if (lexbor_installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_failed_candidate_rolls_back_presented_preview(void)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    ProgressivePreviewProbe probe = {.fail_after_paint = true};
    bool ready = installed
        && navigation_init(&navigation, &budget, 4)
        && navigation_set_progressive_paint_hook(
               &navigation, capture_progressive_preview, &probe)
        && progressive_preview_replay_begin();
    if (ready) {
        navigation_enable_external_resources(
            &navigation, 2, 32 * 1024, 16 * 1024,
            2, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool loaded = ready && navigation_load_url(
        &navigation, generation, "https://progressive.test/document",
        4096, 1000, 480, NULL, NULL, true);
    budget_clear_failure_injection(&budget);
    tilefinch_test_faults()->cancel_next_layout_cooperate = false;
    bool ok = !loaded && probe.calls == 1 && probe.rollbacks == 1
        && !navigation.page.loaded;
    if (!ok) {
        fprintf(
            stderr,
            "preview-rollback loaded=%d calls=%zu rollbacks=%zu "
            "partial=%zu recorded-rollbacks=%zu page=%d error=\"%s\"\n",
            loaded, probe.calls, probe.rollbacks,
            navigation.performance.partial_paints,
            navigation.performance.progressive_paint_rollbacks,
            navigation.page.loaded, navigation.last_error);
    }
    if (ready) fetch_trace_end();
    if (installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_progressive_preview_waits_for_external_visuals(void)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    ProgressivePreviewProbe probe = {0};
    bool ready = lexbor_installed
        && navigation_init(&navigation, &budget, 4)
        && navigation_set_progressive_paint_hook(
               &navigation, capture_progressive_preview, &probe)
        && progressive_visual_readiness_replay_begin();
    if (ready) {
        navigation_enable_scripts(&navigation, 3 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 32 * 1024, 16 * 1024, 1000);
        navigation_enable_external_resources(
            &navigation, 2, 32 * 1024, 16 * 1024,
            2, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool loaded = ready && navigation_load_url(
        &navigation, generation,
        "https://visual-readiness.test/document",
        4096, 1000, 480, NULL, NULL, true);
    bool ok = loaded
        && probe.calls == 1 && probe.boxes != 0
        && !probe.candidate_loaded
        && !probe.unresolved_external_visuals
        && probe.painted_image
        && navigation.performance.progressive_layout_attempts == 2
        && navigation.performance.progressive_layout_adoptions == 1
        && navigation.performance.progressive_visual_readiness_skips == 1
        && navigation.performance.progressive_image_priority_nodes == 1
        && navigation.performance.progressive_image_priority_loaded == 1
        && navigation.performance.partial_paints == 1
        && navigation.page.images.stats.loaded == 1
        && navigation.page.runtime == NULL
        && navigation.page.loaded
        && strcmp(navigation.page.document.title,
                  "Visual readiness") == 0;
    if (!ok) {
        fprintf(stderr,
                "visual-readiness loaded=%d calls=%zu boxes=%zu "
                "candidate-loaded=%d unresolved=%d image=%d attempts=%zu "
                "adoptions=%zu skips=%zu partial=%zu images=%zu "
                "error=\"%s\"\n",
                loaded, probe.calls, probe.boxes, probe.candidate_loaded,
                probe.unresolved_external_visuals, probe.painted_image,
                navigation.performance.progressive_layout_attempts,
                navigation.performance.progressive_layout_adoptions,
                navigation.performance.progressive_visual_readiness_skips,
                navigation.performance.partial_paints,
                navigation.page.images.stats.loaded,
                navigation.last_error);
    }
    if (ready) fetch_trace_end();
    if (lexbor_installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_markup_priority_survives_preview_pressure(void)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 4)
        && background_image_continuation_replay_begin();
    if (ready) {
        navigation_enable_external_resources(
            &navigation, 2, 32 * 1024, 16 * 1024,
            2, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
        (void) setenv("TILEFINCH_DISABLE_BOUNDED_LAYOUT_PREVIEW", "1", 1);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool loaded = ready && navigation_load_url(
        &navigation, generation,
        "https://background-images.test/document",
        4096, 1000, 480, NULL, NULL, true);
    bool ok = loaded && navigation.page.loaded
        && navigation.performance.progressive_layout_attempts == 0
        && navigation.performance.markup_image_priority_nodes == 2
        && navigation.performance.progressive_image_priority_loaded == 2
        && navigation.page.images.stats.loaded == 2;
    if (!ok) {
        fprintf(stderr,
                "markup-priority loaded=%d page=%d attempts=%zu markup=%zu "
                "priority-loaded=%zu images=%zu error=\"%s\"\n",
                loaded, navigation.page.loaded,
                navigation.performance.progressive_layout_attempts,
                navigation.performance.markup_image_priority_nodes,
                navigation.performance.progressive_image_priority_loaded,
                navigation.page.images.stats.loaded, navigation.last_error);
    }
    (void) unsetenv("TILEFINCH_DISABLE_BOUNDED_LAYOUT_PREVIEW");
    if (ready) fetch_trace_end();
    if (installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

/* When no bounded preview proves which images are visible, eager <img>
   elements are prioritized in markup order. Images inside hidden markup
   (display:none by style or class, [hidden], closed dialogs) are never
   painted, so they must not be fetched or decoded ahead of the page; the
   style-aware traversal that follows skips them as well. */
static bool test_markup_priority_skips_hidden_images(void)
{
#define HIDDEN_IMAGE_PNG(seed) "data:image/png;base64," seed
    static const char html[] =
        "<!doctype html><title>Hidden images</title><style>"
        ".gone{display:none}</style><body><p>visible</p>"
        "<img width=4 height=4 src='" HIDDEN_IMAGE_PNG(
            "iVBORw0KGgoAAAANSUhEUgAAAAQAAAAECAIAAAAmkwkpAAAAPElEQVR4nGNgYOcT"
            "lVHWMrSwd/NlYOYSlJBX0zWxdvIMYGDjFZFW0jQwt3P1CWbgFBCXU9UxtnL08A8D"
            "ALkMCBHFwtNPAAAAAElFTkSuQmCC") "'>"
        "<div style='display:none'><img width=4 height=4 src='"
        HIDDEN_IMAGE_PNG(
            "iVBORw0KGgoAAAANSUhEUgAAAAQAAAAECAIAAAAmkwkpAAAAPElEQVR4nGNg5OAX"
            "k1XRNrJ0cPdjYOEWklRQ1zO1cfYKZGDnE5VR1jK0sHfzDWHgEpSQV9M1sXbyDAgH"
            "AL3sCEEcL2cFAAAAAElFTkSuQmCC") "'></div>"
        "<div class=gone><img width=4 height=4 src='" HIDDEN_IMAGE_PNG(
            "iVBORw0KGgoAAAANSUhEUgAAAAQAAAAECAIAAAAmkwkpAAAAPElEQVR4nGNg4hQQ"
            "l1PVMbZy9PBnYOURllLU0DezdfEOYuDgF5NV0TaydHD3C2XgFpJUUNcztXH2CowA"
            "AMLMCHGzNvmPAAAAAElFTkSuQmCC") "'></div>"
        "<div hidden><img width=4 height=4 src='" HIDDEN_IMAGE_PNG(
            "iVBORw0KGgoAAAANSUhEUgAAAAQAAAAECAIAAAAmkwkpAAAAPElEQVR4nGNg4hQQ"
            "l1PVMbZy9PBnYOURllLU0DezdfEOYuDgF5NV0TaydHD3C2XgFpJUUNcztXH2CowA"
            "AMLMCHGzNvmPAAAAAElFTkSuQmCC") "#a'></div>"
        "<dialog><img width=4 height=4 src='" HIDDEN_IMAGE_PNG(
            "iVBORw0KGgoAAAANSUhEUgAAAAQAAAAECAIAAAAmkwkpAAAAPElEQVR4nGNg4hQQ"
            "l1PVMbZy9PBnYOURllLU0DezdfEOYuDgF5NV0TaydHD3C2XgFpJUUNcztXH2CowA"
            "AMLMCHGzNvmPAAAAAElFTkSuQmCC") "#b'></dialog>"
        "<img hidden width=4 height=4 src='" HIDDEN_IMAGE_PNG(
            "iVBORw0KGgoAAAANSUhEUgAAAAQAAAAECAIAAAAmkwkpAAAAPElEQVR4nGNg4hQQ"
            "l1PVMbZy9PBnYOURllLU0DezdfEOYuDgF5NV0TaydHD3C2XgFpJUUNcztXH2CowA"
            "AMLMCHGzNvmPAAAAAElFTkSuQmCC") "#c'></body>";
#undef HIDDEN_IMAGE_PNG
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_enable_external_resources(
            &navigation, 2, 32 * 1024, 16 * 1024,
            8, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
        (void) setenv("TILEFINCH_DISABLE_BOUNDED_LAYOUT_PREVIEW", "1", 1);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool committed = ready && navigation_commit_html(
        &navigation, generation, "https://hidden-images.test/page",
        html, sizeof(html) - 1u, 480, NULL, NULL, true);
    size_t pumps = 0;
    while (committed && navigation_background_resources_pending(&navigation)
           && pumps++ < 16u) {
        if (!navigation_run_background_resources(&navigation)) break;
    }
    const ExternalImageStats *stats = &navigation.page.images.stats;
    bool ok = committed && navigation.page.loaded
        && navigation.performance.progressive_layout_attempts == 0
        && stats->loaded == 1 && stats->attempted == 1
        && navigation.page.images.count == 1;
    if (!ok) {
        fprintf(stderr,
                "hidden-images committed=%d loaded=%zu attempted=%zu "
                "tracked=%zu markup=%zu priority-loaded=%zu decoded=%zu "
                "error=\"%s\"\n",
                committed, stats->loaded, stats->attempted,
                navigation.page.images.count,
                navigation.performance.markup_image_priority_nodes,
                navigation.performance.progressive_image_priority_loaded,
                stats->decoded_bytes, navigation.last_error);
    }
    (void) unsetenv("TILEFINCH_DISABLE_BOUNDED_LAYOUT_PREVIEW");
    if (installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

/* Icon sprite sheets (chatgpt.com ships three) are zero-size inline SVGs
   whose <symbol>s render only through <use>. The sheet itself draws
   nothing, so it must not take markup SVG priority slots, image quota or
   a serialize/decode attempt; the icon that uses a symbol still renders. */
static bool test_svg_sprite_sheet_is_not_an_image(void)
{
    static const char html[] =
        "<!doctype html><title>Sprite</title><body><p>visible</p>"
        "<svg width=0 height=0 aria-hidden=true><defs>"
        "<symbol id=a viewBox='0 0 10 10'><path d='M0 0L10 10L0 10Z'/>"
        "</symbol><symbol id=b viewBox='0 0 10 10'><rect width=5 height=5/>"
        "</symbol></defs></svg>"
        "<svg width=0 height=0><symbol id=c viewBox='0 0 10 10'>"
        "<circle cx=5 cy=5 r=4/></symbol></svg>"
        "<svg width=10 height=10><use href='#a'/></svg></body>";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_enable_external_resources(
            &navigation, 2, 32 * 1024, 16 * 1024,
            8, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
        (void) setenv("TILEFINCH_DISABLE_BOUNDED_LAYOUT_PREVIEW", "1", 1);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool committed = ready && navigation_commit_html(
        &navigation, generation, "https://sprite.test/page",
        html, sizeof(html) - 1u, 480, NULL, NULL, true);
    size_t pumps = 0;
    while (committed && navigation_background_resources_pending(&navigation)
           && pumps++ < 16u) {
        if (!navigation_run_background_resources(&navigation)) break;
    }
    const ExternalImageStats *stats = &navigation.page.images.stats;
    bool ok = committed && navigation.page.loaded
        && navigation.performance.markup_image_priority_nodes == 1
        && stats->discovered == 1 && stats->attempted == 1
        && stats->loaded == 1 && stats->unsupported == 0;
    if (!ok) {
        fprintf(stderr,
                "svg-sprite committed=%d markup=%zu discovered=%zu "
                "attempted=%zu loaded=%zu unsupported=%zu error=\"%s\"\n",
                committed,
                navigation.performance.markup_image_priority_nodes,
                stats->discovered, stats->attempted, stats->loaded,
                stats->unsupported, navigation.last_error);
    }
    (void) unsetenv("TILEFINCH_DISABLE_BOUNDED_LAYOUT_PREVIEW");
    if (installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

/* Loads a page with one 8 px inline SVG and copies its first row's first and
   last pixels. */
static bool load_inline_svg_pixels(const char *html, unsigned char first[4],
                                   unsigned char last[4])
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_enable_external_resources(
            &navigation, 2, 32 * 1024, 16 * 1024,
            8, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
        (void) setenv("TILEFINCH_DISABLE_BOUNDED_LAYOUT_PREVIEW", "1", 1);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool committed = ready && navigation_commit_html(
        &navigation, generation, "https://sprite.test/page",
        html, strlen(html), 480, NULL, NULL, true);
    size_t pumps = 0;
    while (committed && navigation_background_resources_pending(&navigation)
           && pumps++ < 16u) {
        if (!navigation_run_background_resources(&navigation)) break;
    }
    const ImageResources *images = &navigation.page.images;
    const unsigned char *pixels = committed && images->count == 1
        ? images->items[0].pixels : NULL;
    bool ok = pixels != NULL && images->items[0].width == 8;
    if (ok) {
        memcpy(first, pixels, 4);
        memcpy(last, pixels + 7u * 4u, 4);
    }
    (void) unsetenv("TILEFINCH_DISABLE_BOUNDED_LAYOUT_PREVIEW");
    if (installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

/* The serializer writes <lineargradient>; the rasterizer must know it. */
static bool test_inline_svg_gradient_is_painted(void)
{
    unsigned char first[4], last[4];
    return load_inline_svg_pixels(
            "<!doctype html><title>Gradient</title><body>"
            "<svg width=8 height=8>"
            "<g><defs><linearGradient id=a><stop stop-color=#ff0000 offset=0%>"
            "</stop><stop stop-color=#ff0000 offset=100%></stop>"
            "</linearGradient><radialGradient id=b><stop stop-color=#0000ff "
            "offset=0%></stop></radialGradient></defs>"
            "<rect width=4 height=8 fill='url(#a)'/>"
            "<rect x=4 width=4 height=8 fill='url(#b)'/></g></svg></body>",
            first, last)
        && first[0] == 255u && first[2] == 0u && first[3] == 255u
        && last[0] == 0u && last[2] == 255u;
}

/* currentColor inherits as a keyword: a shape reads its own color. */
static bool test_inline_svg_shape_reads_own_color(void)
{
    unsigned char first[4], last[4];
    return load_inline_svg_pixels(
            "<!doctype html><title>Color</title><style>body{color:#0000ff}"
            ".r{color:#ff0000}</style><body>"
            "<svg width=8 height=8 fill=currentColor>"
            "<g><rect class=r width=4 height=8 />"
            "<rect x=4 width=4 height=8 /></g></svg></body>", first, last)
        && first[0] == 255u && first[2] == 0u
        && last[0] == 0u && last[2] == 255u;
}

/* An inline SVG paints with the definitions of the page's other SVGs, clips
   to a clipPath, and fits a symbol's viewBox to the size of its <use>. */
static bool test_inline_svg_uses_page_definitions(void)
{
    static const char *const icons[] = {
        "<svg width=8 height=8><defs><clipPath id=c><path d='M0 0h4v8H0z'/>"
        "</clipPath></defs><rect width=8 height=8 fill=red "
        "clip-path='url(#c)'/></svg>",
        "<svg width=8 height=8><rect width=4 height=8 fill='url(#g)'/></svg>"
        "<svg width=0 height=0><linearGradient id=g href='#h'/>"
        "<linearGradient id=h><stop stop-color=red /></linearGradient></svg>",
        "<svg width=8 height=8><symbol id=s viewBox='0 0 80 80'>"
        "<rect width=80 height=80 fill=red /></symbol>"
        "<use href='#s' width=4 height=4 /></svg>",
        /* A symbol's own size serves where the <use> has none. */
        "<svg width=8 height=8><symbol id=s viewBox='0 0 80 80' width=4 "
        "height=4><rect width=80 height=80 fill=red /></symbol>"
        "<use href='#s'/></svg>",
        /* A picture whose <use> holds itself draws the rest. */
        "<img width=8 height=8 src=\"data:image/svg+xml,%3Csvg xmlns='http:"
        "//www.w3.org/2000/svg' width='8' height='8'%3E%3Cg id='a'%3E%3Crect "
        "width='4' height='8' fill='red'/%3E%3Cg%3E%3Cuse href='%23a' "
        "x='4'/%3E%3C/g%3E%3C/g%3E%3C/svg%3E\">",
    };
    for (size_t i = 0; i < sizeof(icons) / sizeof(icons[0]); i++) {
        char html[512];
        unsigned char first[4], last[4];
        snprintf(html, sizeof(html),
                 "<!doctype html><title>Definitions</title><body>%s</body>",
                 icons[i]);
        if (!load_inline_svg_pixels(html, first, last)
            || first[0] != 255u || first[3] != 255u || last[3] != 0u) {
            fprintf(stderr, "inline SVG definitions: icon %zu\n", i);
            return false;
        }
    }
    return true;
}

static bool test_background_images_continue_after_useful_paint(void)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    ProgressivePreviewProbe probe = {0};
    bool ready = lexbor_installed
        && navigation_init(&navigation, &budget, 4)
        && navigation_set_progressive_paint_hook(
               &navigation, capture_progressive_preview, &probe)
        && background_image_continuation_replay_begin();
    if (ready) {
        navigation_enable_external_resources(
            &navigation, 2, 32 * 1024, 16 * 1024,
            2, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
        (void) setenv("TILEFINCH_EXPERIMENTAL_BACKGROUND_IMAGES", "1", 1);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool loaded = ready && navigation_load_url(
        &navigation, generation,
        "https://background-images.test/document",
        4096, 1000, 480, NULL, NULL, true);
    bool first_frame = loaded && probe.calls == 1 && probe.painted_image
        && navigation.page.images.stats.loaded == 1
        && navigation_background_resources_pending(&navigation);
    bool continued = first_frame
        && navigation_run_background_resources(&navigation);
    bool ok = continued
        && !navigation_background_resources_pending(&navigation)
        && navigation.page.images.stats.loaded == 2
        && navigation.performance.background_image_batches == 1
        && navigation.performance.background_images_loaded == 1
        && navigation.performance.background_image_relayouts == 1
        && navigation.performance.background_image_failures == 0
        && navigation.page.loaded;
    (void) unsetenv("TILEFINCH_EXPERIMENTAL_BACKGROUND_IMAGES");
    if (ready) fetch_trace_end();
    if (lexbor_installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool cancel_optional_image_work(void *opaque, const char *phase, size_t work)
{
    (void) work;
    bool *cancelled = opaque;
    if (phase != NULL && strncmp(phase, "image-", 6) == 0) {
        *cancelled = true;
        return false;
    }
    return true;
}

static bool test_optional_initial_image_refusal_case(bool cancel, bool priority)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 4)
        && background_image_continuation_replay_begin();
    bool cancelled = false;
    TilefinchPlatformServices services = {
        .context = &cancelled, .cooperate = cancel_optional_image_work
    };
    if (ready) {
        navigation_enable_external_resources(&navigation, 2, 32 * 1024, 16 * 1024,
            2, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
        (void) setenv("TILEFINCH_DISABLE_BOUNDED_LAYOUT_PREVIEW", "1", 1);
        tilefinch_test_faults()->refuse_next_image_load_setup = !cancel;
        if (cancel) tilefinch_platform_set_services(&services);
    }
    static const char text_only[] = "<h1>Useful document</h1><p>Keep this page when optional images are refused.</p>";
    bool loaded = ready && (priority
        ? navigation_load_url(&navigation, navigation_begin(&navigation),
            "https://background-images.test/document", 4096, 1000, 480, NULL, NULL, true)
        : navigation_commit_html(&navigation, navigation_begin(&navigation),
            "https://background-images.test/text", text_only, strlen(text_only),
            480, NULL, NULL, true));
    tilefinch_platform_set_services(NULL);
    tilefinch_test_faults()->refuse_next_image_load_setup = false;
    bool ok = cancel ? !loaded && cancelled
        : loaded && navigation.page.loaded && navigation.page.document.html != NULL
            && navigation.page.images.count == 0
            && navigation.performance.image_pressure_fallbacks == 1
            && !navigation.page.image_continuation_pending;
    (void) unsetenv("TILEFINCH_DISABLE_BOUNDED_LAYOUT_PREVIEW");
    if (ready) fetch_trace_end();
    if (installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0 && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_optional_initial_image_refusal_retains_page(void)
{
    return test_optional_initial_image_refusal_case(false, true)
        && test_optional_initial_image_refusal_case(false, false)
        && test_optional_initial_image_refusal_case(true, true);
}

typedef struct {
    Budget *budget;
    unsigned mode;
    bool clamped;
    bool cancelled;
    bool resumable;
} InitialLayoutPressure;

static bool clamp_initial_layout_budget(void *opaque, const char *phase, size_t work)
{
    (void) work;
    InitialLayoutPressure *pressure = opaque;
    if (!pressure->clamped && phase != NULL
        && strcmp(phase, "navigation-images") == 0) {
        pressure->clamped = true;
        if (pressure->mode == 0) {
            /* Refuse the context while author rules are retained, but leave
               enough room after dropping that optional sheet. */
            size_t room = sizeof(LayoutContext) > 32u * 1024u
                ? sizeof(LayoutContext) - 32u * 1024u : 1u;
            pressure->budget->limit = pressure->budget->current + room;
        } else if (pressure->mode == 1) {
            if (pressure->resumable)
                tilefinch_test_faults()->refuse_next_layout_context = true;
            else budget_inject_failure_after(pressure->budget, 0);
        } else if (pressure->mode == 3 || pressure->mode == 4) {
            /* Dropping all optional CSS still cannot admit the context. */
            pressure->budget->limit = pressure->budget->current + 1;
            /* Mode 4: the minimal stylesheet cannot be installed either,
               so the retry never starts. */
            if (pressure->mode == 4)
                tilefinch_test_faults()->refuse_next_minimal_stylesheet = true;
        }
    }
    if (pressure->clamped && pressure->mode == 2 && phase != NULL
        && strncmp(phase, "layout", 6) == 0) {
        pressure->cancelled = true;
        return false;
    }
    return true;
}

static bool test_initial_layout_pressure_case(unsigned mode)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 4);
    char *html = malloc(256u * 1024u);
    size_t length = 0;
    if (html != NULL) {
        length += (size_t) sprintf(html + length, "<style>");
        for (unsigned i = 0; i < 1800; i++)
            length += (size_t) sprintf(html + length,
                ".optional-%u{color:#234567;background-color:#abcdef}", i);
        length += (size_t) sprintf(html + length, "</style><body class='");
        for (unsigned i = 0; i < 1800; i++)
            length += (size_t) sprintf(html + length, "optional-%u ", i);
        length += (size_t) sprintf(html + length,
            "'><h1>Useful document</h1><button>Continue</button>");
    }
    InitialLayoutPressure pressure = {.budget = &budget, .mode = mode};
    TilefinchPlatformServices services = {
        .context = &pressure, .cooperate = clamp_initial_layout_budget
    };
    if (ready && html != NULL) tilefinch_platform_set_services(&services);
    bool loaded = ready && html != NULL && navigation_commit_html(
        &navigation, navigation_begin(&navigation), "https://style-pressure.test/",
        html, length, 480, NULL, NULL, true);
    tilefinch_platform_set_services(NULL);
    budget_clear_failure_injection(&budget);
    budget.limit = 16 * MIB;
    free(html);
    bool ok = pressure.clamped && (mode == 0
        ? loaded && navigation.page.loaded
            && navigation.performance.stylesheet_pressure_fallbacks == 1
            && navigation.page.layout.control_count == 1
        : !loaded && navigation.performance.stylesheet_pressure_fallbacks
                         == (mode == 3 ? 1u : 0u)
            && (mode != 2 || pressure.cancelled));
    /* The first build's failed phase survives layout_destroy when the
       retry cannot start (it read 0, "no failure"). */
    if (mode == 4 && navigation.last_layout_failure.phase == 0)
        fprintf(stderr, "layout pressure mode 4: failed phase lost\n");
    tilefinch_test_faults()->refuse_next_minimal_stylesheet = false;
    if (mode != 0) {
        ok = ok && !strcmp(navigation.last_error, NAVIGATION_LAYOUT_FAILED_ERROR)
            && navigation.last_layout_failure.phase != 0
            && (navigation.last_layout_failure.phase <= 11
                || navigation.last_layout_failure.phase == LAYOUT_BUILD_FAILED_AT_STARTUP)
            && navigation.last_layout_failure.limit != 0
            && navigation.last_layout_failure.cancelled == (mode == 2)
            && (mode != 1 || navigation.last_layout_failure.refusals != 0);
    }
    if (installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0 && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_initial_layout_pressure_uses_minimal_style(void)
{
    return test_initial_layout_pressure_case(0)
        && test_initial_layout_pressure_case(1)
        && test_initial_layout_pressure_case(2)
        && test_initial_layout_pressure_case(3)
        && test_initial_layout_pressure_case(4)
        && test_resumable_initial_layout_pressure();
}

static bool test_optional_image_layout_refusal_retains_page(void)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    ProgressivePreviewProbe probe = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 4)
        && navigation_set_progressive_paint_hook(&navigation, capture_progressive_preview, &probe)
        && background_image_continuation_replay_begin();
    if (ready) {
        navigation_enable_external_resources(&navigation, 2, 32 * 1024, 16 * 1024,
            2, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
        (void) setenv("TILEFINCH_EXPERIMENTAL_BACKGROUND_IMAGES", "1", 1);
    }
    bool loaded = ready && navigation_load_url(&navigation, navigation_begin(&navigation),
        "https://background-images.test/document", 4096, 1000, 480, NULL, NULL, true);
    bool first_frame = loaded && navigation.page.images.stats.loaded == 1
        && navigation_background_resources_pending(&navigation);
    DrawCommand *commands = navigation.page.layout.commands;
    if (first_frame) navigation_test_refuse_next_same_document_relayout();
    NavigationBackgroundWorkOutcome outcome = first_frame
        ? navigation_run_background_resources(&navigation) : NAVIGATION_BACKGROUND_WORK_HARD_FAILURE;
    bool ok = first_frame && outcome == NAVIGATION_BACKGROUND_WORK_SOFT_REFUSAL
        && navigation.page.loaded && navigation.page.layout.commands == commands
        && navigation.page.layout.count != 0 && navigation.page.images.stats.loaded == 2
        && !navigation_background_resources_pending(&navigation)
        && navigation.performance.background_image_failures == 1;
    (void) unsetenv("TILEFINCH_EXPERIMENTAL_BACKGROUND_IMAGES");
    if (ready) fetch_trace_end();
    if (installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0 && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

typedef struct {
    NavigationSession *navigation;
    bool cancel_retry;
    /* Refuse the static rebuild too: clamp the ceiling once the realm is
       retired, so the page must be retired after all. */
    bool refuse_static;
    bool inject_retry;
    bool retry_checkpoint;
    bool unsafe;
} PressureRetryProbe;

static bool pressure_retry_checkpoint(void *context, const char *phase,
                                     size_t work)
{
    (void) phase;
    (void) work;
    PressureRetryProbe *probe = context;
    NavigationSession *navigation = probe->navigation;
    if (navigation->performance.mutation_layout_pressure_retries != 0) {
        if (probe->inject_retry && !probe->retry_checkpoint)
            budget_inject_failure_after(navigation->budget, 0);
        probe->retry_checkpoint = true;
        probe->unsafe |= navigation->committed_layout_servable
            || navigation->page.layout.commands != NULL;
        if (probe->cancel_retry) return false;
    }
    if (probe->refuse_static
        && navigation->performance.mutation_layout_script_retirements != 0)
        navigation->budget->limit = navigation->budget->current;
    return true;
}

typedef enum {
    PRESSURE_RECOVERS,     /* the retry without the incumbent fits */
    PRESSURE_STATIC,       /* only a static rebuild, scripts stopped, fits */
    PRESSURE_RETIRES,      /* not even that fits: the page is retired */
    PRESSURE_CANCELLED,    /* the retry is cancelled */
    PRESSURE_INJECTED      /* real first refusal, synthetic retry refusal */
} PressureOutcome;

static bool test_mutation_layout_pressure_case(PressureOutcome outcome)
{
    bool recover = outcome == PRESSURE_RECOVERS
        || outcome == PRESSURE_INJECTED
        || outcome == PRESSURE_CANCELLED;
    bool cancel_retry = outcome == PRESSURE_CANCELLED;
    char html[32768];
    size_t length = (size_t) snprintf(html, sizeof(html),
        "<!doctype html><style>p{margin:0;height:24px}"
        "#scroll{height:60px;overflow:auto}</style><body>"
        "<div id=scroll><p>one</p><p>two</p><p>three</p><p>four</p></div>");
    for (size_t i = 0; i < 400; i++) {
        int n = snprintf(html + length, sizeof(html) - length,
                         "<p>Retained replacement row %zu</p>", i);
        if (n < 0 || (size_t) n >= sizeof(html) - length) return false;
        length += (size_t) n;
    }
    int n = snprintf(html + length, sizeof(html) - length,
                     "<script>globalThis.ready=1</script></body>");
    if (n < 0 || (size_t) n >= sizeof(html) - length) return false;
    length += (size_t) n;
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_enable_scripts(&navigation, 4 * MIB, 1000);
        navigation_enable_document_scripts(&navigation, 4, 64 * 1024,
                                            32 * 1024, 1000);
        navigation.relayout_preview_threshold_us = UINT64_MAX;
    }
    bool loaded = ready && navigation_commit_html(&navigation,
        navigation_begin(&navigation), "https://replacement.test/page",
        html, length, 480, NULL, NULL, true);
    lxb_dom_node_t *scroll = loaded ? test_find_id(
        lxb_dom_interface_node(navigation.page.document.html), "scroll") : NULL;
    bool scrolled = scroll != NULL
        && layout_scroll_node(&navigation.page.layout, scroll, 0, 20);
    ScriptResult result = {0};
    bool mutated = scrolled && script_runtime_evaluate_diagnostic(
        navigation.page.runtime, "document.body.style.fontSize='18px'",
        "<replacement-pressure>", &result);
    /* Enough room for a replacement after releasing the incumbent, but not
       for the two complete layouts to coexist. No synthetic fault is used. */
    size_t original_limit = budget.limit;
    if (mutated) {
        layout_reuse_cache_destroy(navigation.page.layout_reuse);
        navigation.page.layout_reuse = NULL;
        budget.limit = budget.current + (recover ? 320 * 1024u : 0);
    }
    PressureRetryProbe probe = { &navigation, cancel_retry,
                                 outcome == PRESSURE_RETIRES,
                                 outcome == PRESSURE_INJECTED, false, false };
    TilefinchPlatformServices services = {
        .context = &probe, .cooperate = pressure_retry_checkpoint };
    tilefinch_platform_set_services(&services);
    bool rebuilt = mutated && navigation_relayout(&navigation);
    if (probe.inject_retry) budget_clear_failure_injection(&budget);
    tilefinch_platform_set_services(NULL);
    const LayoutNodeBox *box = rebuilt
        ? layout_box_for_node(&navigation.page.layout, scroll) : NULL;
    const NavigationPerformance *counters = &navigation.performance;
    bool ok = false;
    switch (outcome) {
    case PRESSURE_RECOVERS:
        ok = rebuilt && navigation.page.loaded && box != NULL
            && box->scroll_y == 20
            && navigation.page.runtime != NULL
            && counters->mutation_layout_pressure_retries == 1
            && counters->mutation_layout_pressure_recoveries == 1
            && counters->mutation_layout_script_retirements == 0
            && navigation.relayout_damage_valid;
        break;
    case PRESSURE_STATIC:
        /* The page stays, readable and laid out from the mutated DOM, with
           its scripts stopped at their memory limit. */
        ok = rebuilt && navigation.page.loaded
            && navigation.page.runtime == NULL
            && navigation.page.layout.commands != NULL
            && navigation.page.layout.count != 0
            && navigation.page.script_memory_limited
            && strcmp(navigation.page.script_result.summary,
                      "JavaScript stopped at its memory limit") == 0
            && navigation.last_error[0] == '\0'
            && counters->mutation_layout_pressure_retries == 1
            && counters->mutation_layout_pressure_recoveries == 0
            && counters->mutation_layout_script_retirements == 1
            && navigation.relayout_damage_valid
            && navigation_advance_runtime(&navigation, 16, 4);
        break;
    case PRESSURE_RETIRES:
    case PRESSURE_INJECTED:
    case PRESSURE_CANCELLED:
        ok = !rebuilt && !navigation.page.loaded
            && navigation.page.runtime == NULL
            && navigation.page.document.html == NULL
            && navigation.page.layout.commands == NULL
            && counters->mutation_layout_pressure_retries == 1
            && counters->mutation_layout_pressure_recoveries == 0
            && counters->mutation_layout_script_retirements
                   == (outcome == PRESSURE_RETIRES ? 1u : 0u)
            /* Memory is named; a cancelled build is not a memory failure. */
            && (strcmp(navigation.last_error,
                       NAVIGATION_PAGE_OUT_OF_MEMORY_ERROR) == 0)
                   == (outcome == PRESSURE_RETIRES);
        break;
    }
    ok = ok && (!probe.inject_retry || budget.injected_failure_count != 0)
        && !probe.unsafe && (!cancel_retry
        || (probe.retry_checkpoint && navigation.layout_build_cancelled));
    if (!ok) fprintf(stderr,
        "replacement-pressure outcome=%d loaded=%d mutated=%d rebuilt=%d "
        "retries=%zu recoveries=%zu retirements=%zu runtime=%d scroll=%d "
        "current=%zu limit=%zu error=\"%s\"\n", (int) outcome, loaded,
        mutated, rebuilt, counters->mutation_layout_pressure_retries,
        counters->mutation_layout_pressure_recoveries,
        counters->mutation_layout_script_retirements,
        navigation.page.runtime != NULL,
        box == NULL ? -1 : box->scroll_y, budget.current, budget.limit,
        navigation.last_error);
    budget.limit = original_limit;
    if (installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0 && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_mutation_layout_pressure_releases_invalid_incumbent(void)
{
    return test_mutation_layout_pressure_case(PRESSURE_RECOVERS)
        && test_mutation_layout_pressure_case(PRESSURE_STATIC)
        && test_mutation_layout_pressure_case(PRESSURE_RETIRES)
        && test_mutation_layout_pressure_case(PRESSURE_INJECTED)
        && test_mutation_layout_pressure_case(PRESSURE_CANCELLED);
}

/* A full rebuild (the sheet itself is rebuilt) refused for memory before
   any layout exists: the old display list is already gone. A realm holding
   most of the page's memory is stopped and the rebuild restarts once as a
   static page; when even that is refused the page is retired, naming
   memory as the reason. No synthetic fault is used. */
static bool test_full_rebuild_style_pressure_case(bool static_fits)
{
    static const char html[] =
        "<!doctype html><style>p{margin:0;color:#123}</style><body>"
        "<h1>Survivor heading</h1><p id=target>Static text survives.</p>"
        "<script>globalThis.hold=[];for(let i=0;i<64;i++)"
        "globalThis.hold.push(new Array(4096).fill(i))</script></body>";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_enable_scripts(&navigation, 4 * MIB, 1000);
        navigation_enable_document_scripts(&navigation, 4, 64 * 1024,
                                            32 * 1024, 1000);
        navigation.relayout_preview_threshold_us = UINT64_MAX;
    }
    bool loaded = ready && navigation_commit_html(&navigation,
        navigation_begin(&navigation), "https://full-pressure.test/page",
        html, sizeof(html) - 1u, 480, NULL, NULL, true);
    size_t heap = loaded && navigation.page.runtime != NULL
        ? script_runtime_heap_used(navigation.page.runtime) : 0;
    ScriptResult result = {0};
    bool mutated = heap >= 1 * MIB && script_runtime_evaluate_diagnostic(
        navigation.page.runtime,
        "document.getElementById('target').textContent='Mutated text'",
        "<full-pressure>", &result);
    size_t original_limit = budget.limit;
    size_t failures_before = budget.failure_count;
    if (mutated) {
        navigation.style_rebuild_required = true;
        layout_reuse_cache_destroy(navigation.page.layout_reuse);
        navigation.page.layout_reuse = NULL;
        /* An optional relayout stopped by input earlier says nothing
           about this one. */
        navigation.layout_build_cancelled = true;
        /* Below what the page holds without its old layout and sheet, but
           (static_fits) above it once the realm's heap is returned. */
        budget.limit = static_fits ? budget.current - 256u * 1024u : 1u;
    }
    bool rebuilt = mutated && navigation_relayout(&navigation);
    bool refused = budget.failure_count > failures_before
        && budget.injected_failure_count == 0;
    bool ok = static_fits
        ? rebuilt && refused && navigation.page.loaded
            && navigation.page.runtime == NULL
            && navigation.page.script_memory_limited
            && strcmp(navigation.page.script_result.summary,
                      "JavaScript stopped at its memory limit") == 0
            && navigation.page.layout.count != 0
            && !navigation.style_rebuild_required
            && navigation.performance.full_relayouts != 0
            && navigation.last_error[0] == '\0'
        : mutated && !rebuilt && refused && !navigation.page.loaded
            && navigation.page.runtime == NULL
            && navigation.page.layout.commands == NULL
            && strcmp(navigation.last_error,
                      NAVIGATION_PAGE_OUT_OF_MEMORY_ERROR) == 0;
    if (!ok) fprintf(stderr,
        "full-rebuild-pressure static=%d loaded=%d heap=%zu mutated=%d "
        "rebuilt=%d refused=%d page=%d runtime=%d limited=%d commands=%zu "
        "current=%zu limit=%zu error=\"%s\"\n", static_fits, loaded, heap,
        mutated, rebuilt, refused, navigation.page.loaded,
        navigation.page.runtime != NULL, navigation.page.script_memory_limited,
        navigation.page.layout.count, budget.current, budget.limit,
        navigation.last_error);
    budget.limit = original_limit;
    if (installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0 && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_full_rebuild_style_pressure_stops_scripts(void)
{
    return test_full_rebuild_style_pressure_case(true)
        && test_full_rebuild_style_pressure_case(false);
}

typedef struct {
    NavigationSession *navigation;
    DrawCommand *incumbent;
    size_t admissions;
    bool deferred;
} RetainedScrollProbe;

static bool retained_scroll_checkpoint(void *context, const char *phase,
                                       size_t work)
{
    RetainedScrollProbe *probe = context;
    if (phase == NULL || strcmp(phase, "page-scroll-servable") != 0
        || work == 0) return true;
    probe->admissions++;
    NavigationSession *navigation = probe->navigation;
    bool moved = navigation_set_scroll(navigation, 80);
    size_t length = 0;
    const char *reflected = document_attribute(
        document_body_node(&navigation->page.document), "data-reflected",
        &length);
    probe->deferred = moved && navigation->committed_layout_servable
        && navigation->page.layout.commands == probe->incumbent
        && navigation_current(navigation)->scroll_y == 80
        && reflected == NULL;
    return true;
}

static bool test_stable_relayout_scroll_defers_author_reflection(void)
{
    static const char html[] =
        "<!doctype html><style>p{height:80px}</style><body>"
        "<p id=first>one</p><p>two</p><p>three</p><p>four</p>"
        "<p>five</p><p>six</p><p>seven</p><p>eight</p>"
        "<script>globalThis.ready=1</script></body>";
    bool ok = true;
    for (size_t variant = 0; variant < 2; variant++) {
        Budget budget;
        budget_init(&budget, 16 * MIB);
        bool installed = budget_install_lexbor(&budget);
        NavigationSession navigation = {0};
        bool ready = installed && navigation_init(&navigation, &budget, 4);
        if (ready) {
            navigation_enable_scripts(&navigation, 4 * MIB, 1000);
            navigation_enable_document_scripts(&navigation, 4, 64 * 1024,
                                                32 * 1024, 1000);
            navigation.relayout_preview_threshold_us = UINT64_MAX;
        }
        bool loaded = ready && navigation_commit_html(&navigation,
            navigation_begin(&navigation), "https://retained-scroll.test/page",
            html, sizeof(html) - 1, 480, NULL, NULL, true);
        ScriptResult result = {0};
        bool prepared = loaded && script_runtime_evaluate_diagnostic(
            navigation.page.runtime,
            "Object.defineProperty(visualViewport,'pageTop',{configurable:true,"
            "set(v){document.body.setAttribute('data-reflected',String(v));"
            "document.body.textContent='reflected replacement '+v;"
            "document.body.getBoundingClientRect()}})",
            "<scroll-reflection>", &result);
        bool mutated = prepared && script_runtime_evaluate_diagnostic(
            navigation.page.runtime, variant == 0
                ? "document.body.style.fontSize='18px'"
                : "document.getElementById('first').textContent='replacement'",
            "<scroll-mutation>", &result);
        RetainedScrollProbe probe = { &navigation,
            navigation.page.layout.commands, 0, false };
        TilefinchPlatformServices services = {
            .context = &probe, .cooperate = retained_scroll_checkpoint };
        tilefinch_platform_set_services(&services);
        bool rebuilt = mutated && navigation_relayout(&navigation);
        tilefinch_platform_set_services(NULL);
        size_t length = 0;
        const char *reflected = rebuilt ? document_attribute(
            document_body_node(&navigation.page.document), "data-reflected",
            &length) : NULL;
        bool passed = rebuilt && navigation.page.loaded
            && !navigation.committed_layout_servable
            && (variant == 0 ? probe.admissions == 1 && probe.deferred
                && reflected == NULL
                && navigation.committed_scroll_reflection_pending
                : probe.admissions == 0 && reflected == NULL
                    && !navigation.committed_scroll_reflection_pending);
        if (variant == 0) {
            ScriptMutationJournal pending = {0};
            passed = passed && !script_runtime_consume_mutations(
                navigation.page.runtime, &pending);
            /* The author setter runs only in the following owner turn. Its
               text deletion must be laid out before that turn returns. */
            passed = passed && navigation_advance_runtime(&navigation, 1, 2)
                && navigation.committed_scroll_reflection_pending;
            reflected = document_attribute(
                document_body_node(&navigation.page.document),
                "data-reflected", &length);
            passed = passed && reflected != NULL && length == 2
                && memcmp(reflected, "80", 2) == 0
                && test_find_id(lxb_dom_interface_node(
                    navigation.page.document.html), "first") == NULL
                && navigation.page.layout.height <= navigation.viewport.css_height;
            /* Shrinking the page clamps native scrolling. Its second author
               reflection is likewise deferred, not called from adoption. */
            passed = passed && navigation_current(&navigation)->scroll_y == 0
                && navigation_advance_runtime(&navigation, 1, 2)
                && !navigation.committed_scroll_reflection_pending;
            reflected = document_attribute(
                document_body_node(&navigation.page.document),
                "data-reflected", &length);
            passed = passed && reflected != NULL && length == 1
                && reflected[0] == '0';
        }
        if (!passed) fprintf(stderr,
            "retained-scroll variant=%zu loaded=%d prepared=%d rebuilt=%d "
            "admissions=%zu deferred=%d reflected=%.*s height=%d scroll=%d pending=%d\n", variant, loaded,
            prepared, rebuilt, probe.admissions, probe.deferred,
            (int) length, reflected == NULL ? "" : reflected,
            navigation.page.layout.height, navigation_current(&navigation)->scroll_y,
            navigation.committed_scroll_reflection_pending);
        navigation.committed_scroll_reflection_pending = true;
        (void) navigation_begin(&navigation);
        passed = passed && !navigation.committed_scroll_reflection_pending;
        navigation.committed_scroll_reflection_pending = true;
        navigation_discard_current_page(&navigation);
        passed = passed && !navigation.committed_scroll_reflection_pending;
        if (installed) navigation_destroy(&navigation);
        bool clean = budget.current == 0 && budget_categories_reconcile(&budget);
        if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
        ok = passed && clean && ok;
    }
    return ok;
}

static bool test_background_image_failure_retains_visible_prefix(void)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    ProgressivePreviewProbe probe = {0};
    bool ready = lexbor_installed
        && navigation_init(&navigation, &budget, 4)
        && navigation_set_progressive_paint_hook(
               &navigation, capture_progressive_preview, &probe)
        && background_image_continuation_replay_begin();
    if (ready) {
        navigation_enable_external_resources(
            &navigation, 2, 32 * 1024, 16 * 1024,
            2, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
        (void) setenv("TILEFINCH_EXPERIMENTAL_BACKGROUND_IMAGES", "1", 1);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool loaded = ready && navigation_load_url(
        &navigation, generation,
        "https://background-images.test/document",
        4096, 1000, 480, NULL, NULL, true);
    bool first_frame = loaded
        && navigation_background_resources_pending(&navigation)
        && navigation.page.images.stats.loaded == 1;
    if (first_frame) budget_inject_failure_after(&budget, 0);
    bool continued = first_frame
        && navigation_run_background_resources(&navigation);
    budget_clear_failure_injection(&budget);
    bool ok = first_frame && continued && navigation.page.loaded
        && !navigation_background_resources_pending(&navigation)
        && navigation.performance.background_image_failures == 1
        && navigation.performance.background_image_relayouts == 0
        && navigation.page.images.count == 1
        && navigation.page.images.stats.loaded == 1
        && navigation.page.images.stats.priority_retained_on_failure == 1;
    if (!ok) {
        fprintf(stderr,
                "background-failure ready=%d loaded=%d first=%d "
                "continued=%d page-loaded=%d pending=%d failures=%zu "
                "images=%zu/%zu budget=%zu error=\"%s\"\n",
                ready, loaded, first_frame, continued,
                navigation.page.loaded,
                navigation_background_resources_pending(&navigation),
                navigation.performance.background_image_failures,
                navigation.page.images.stats.loaded,
                navigation.page.images.count, budget.current,
                navigation.last_error);
    }
    (void) unsetenv("TILEFINCH_EXPERIMENTAL_BACKGROUND_IMAGES");
    if (ready) fetch_trace_end();
    if (lexbor_installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_static_images_retry_after_transient_idle_failure(void)
{
    static const char html[] =
        "<!doctype html><title>Deferred images</title>"
        "<style>html,body{margin:0}img{display:block;width:24px;height:24px}"
        "#tail{margin-top:600px}</style>"
        "<body><img id=hero src=/hero.svg>"
        "<img id=tail src=/tail.svg></body>";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 4)
        && deferred_document_images_replay_begin();
    if (ready) {
        navigation_enable_external_resources(
            &navigation, 2, 32 * 1024, 16 * 1024,
            2, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool committed = ready && navigation_commit_static_html(
        &navigation, generation, "https://deferred-images.test/page",
        html, sizeof(html) - 1u, 480, NULL, NULL, true);
    size_t relayouts_before = navigation.performance.fast_relayouts
        + navigation.performance.full_relayouts;
    size_t publications_before = navigation.incremental_relayouts;
    bool first_frame = committed && navigation.page.loaded
        && navigation.performance.static_image_layout_adoptions == 0
        && navigation.page.images.stats.loaded == 1
        && navigation.page.deferred_image_count == 2
        && navigation.page.deferred_image_job == NULL
        && navigation_background_resources_pending(&navigation);
    if (first_frame) budget_inject_failure_after(&budget, 0);
    bool admitted = first_frame
        && navigation_run_background_resources(&navigation);
    budget_clear_failure_injection(&budget);
    bool retry_parked = admitted
        && navigation.page.images.stats.loaded == 1
        && navigation.page.deferred_image_job == NULL
        && navigation.page.deferred_image_cursor == 0
        && navigation.page.deferred_image_targets[0].retry_count == 1
        && navigation.performance.background_image_rank_scans == 1
        && navigation.performance.background_image_failures == 1
        && navigation.performance.fast_relayouts
               + navigation.performance.full_relayouts == relayouts_before;
    lxb_dom_node_t *retry_node = retry_parked
        ? navigation.page.deferred_image_targets[0].node : NULL;
    bool scroll_kept_retry = retry_parked
        && navigation_set_scroll(&navigation, 600)
        && navigation_run_background_resources(&navigation)
        && navigation.page.deferred_image_cursor == 0
        && navigation.page.deferred_image_targets[0].node == retry_node
        && navigation.page.deferred_image_targets[0].retry_count == 1
        && navigation.performance.background_image_rank_scans == 1;
    size_t pumps = 0;
    while (scroll_kept_retry
           && navigation_background_resources_pending(&navigation)
           && pumps++ < 32u) {
        if (!navigation_run_background_resources(&navigation)) break;
    }
    size_t relayouts_after = navigation.performance.fast_relayouts
        + navigation.performance.full_relayouts;
    bool ok = scroll_kept_retry && navigation.page.loaded
        && !navigation_background_resources_pending(&navigation)
        && navigation.page.images.stats.loaded == 2
        && navigation.performance.background_images_loaded == 1
        && navigation.performance.background_image_relayouts == 0
        && navigation.performance.background_image_failures == 1
        && navigation.performance.background_image_rank_scans == 2
        && relayouts_after == relayouts_before
        && navigation.incremental_relayouts == publications_before + 1
        && pumps >= 10u;
    if (!ok) {
        fprintf(stderr,
                "deferred-images ready=%d committed=%d first=%d "
                "admitted=%d retry=%d page=%d pending=%d images=%zu "
                "queue=%zu/%zu job=%d fetch=%zu pumps=%zu batches=%zu "
                "loaded=%zu relayout=%zu failures=%zu error=\"%s\"\n",
                ready, committed, first_frame, admitted, retry_parked,
                navigation.page.loaded,
                navigation_background_resources_pending(&navigation),
                navigation.page.images.stats.loaded,
                navigation.page.deferred_image_cursor,
                navigation.page.deferred_image_count,
                navigation.page.deferred_image_job != NULL,
                fetch_scheduler_pending(
                    navigation.page.resource_scheduler),
                pumps, navigation.performance.background_image_batches,
                navigation.performance.background_images_loaded,
                navigation.performance.background_image_relayouts,
                navigation.performance.background_image_failures,
                navigation.last_error);
    }
    if (ready) fetch_trace_end();
    if (installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_visible_lazy_static_image_variant(bool inline_icon)
{
    static const char plain[] =
        "<!doctype html><title>Lazy image</title>"
        "<style>html,body{margin:0}img{display:block;width:24px;height:24px}"
        "</style><body><h1>Results</h1><a href=/play>"
        "<img loading=lazy src=/hero.svg>Play this result</a></body>";
    static const char with_icon[] =
        "<!doctype html><title>Lazy image with an icon</title>"
        "<style>html,body{margin:0}img{display:block;width:24px;height:24px}"
        "</style><body><h1>Results</h1><a href=/play>"
        "<img loading=lazy src=/hero.svg>Play this result</a>"
        "<svg width=20 height=20 viewBox='0 0 20 20'><circle cx=10 cy=10 r=8 fill='#abc'/></svg></body>";
    const char *html = inline_icon ? with_icon : plain;
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 4)
        && deferred_document_images_replay_begin();
    if (ready) {
        navigation_enable_external_resources(
            &navigation, 2, 32 * 1024, 16 * 1024,
            2, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    TilefinchWorkCount passes_before = tilefinch_work_tally.layout_passes;
    bool committed = ready && navigation_commit_static_html(
        &navigation, generation, "https://deferred-images.test/page",
        html, strlen(html), 480, NULL, NULL, true);
    TilefinchWorkCount layout_passes =
        tilefinch_work_tally.layout_passes - passes_before;
    FetchTraceReplayStats replay = {0};
    /* The inline icon is published before the planning layout, so that
       layout is already final and the commit lays the page out once. */
    bool ok = committed && navigation.page.loaded
        && navigation.page.images.stats.loaded == (inline_icon ? 1u : 0u)
        && navigation.page.deferred_image_count == 1
        && navigation.performance.static_image_layout_adoptions == 1
        && layout_passes == 1
        && navigation.page.deferred_image_cursor == 0
        && fetch_trace_replay_stats(&replay) && replay.request_count == 0
        && navigation_background_resources_pending(&navigation);
    /* Moving the planning layout must preserve final pixels and geometry,
       not merely save a counted build. Compare against a fresh full build. */
    LayoutDocument reference = {0};
    TileCache planned_cache = {0}, reference_cache = {0};
    size_t frame_bytes = 480u * 272u * sizeof(uint16_t);
    uint16_t *planned_frame = budget_malloc(&budget, frame_bytes);
    uint16_t *reference_frame = budget_malloc(&budget, frame_bytes);
    ok = ok && planned_frame != NULL && reference_frame != NULL
        && layout_build_context_reuse(
            &reference, &budget, &navigation.page.document,
            &navigation.page.stylesheet, NULL, &navigation.page.images,
            &navigation.viewport, NULL)
        && reference.height == navigation.page.layout.height
        && reference.link_count == navigation.page.layout.link_count
        && tile_cache_init(&planned_cache, &budget, &navigation.page.layout, 8)
        && tile_cache_init(&reference_cache, &budget, &reference, 8)
        && tile_cache_set_frame(&planned_cache, planned_frame, 480u * 272u)
        && tile_cache_set_frame(&reference_cache, reference_frame, 480u * 272u)
        && tile_cache_render_frame(&planned_cache, 0, 480, 272, NULL)
        && tile_cache_render_frame(&reference_cache, 0, 480, 272, NULL)
        && memcmp(planned_frame, reference_frame, frame_bytes) == 0;
    tile_cache_destroy(&planned_cache);
    tile_cache_destroy(&reference_cache);
    layout_destroy(&reference);
    budget_free(&budget, planned_frame);
    budget_free(&budget, reference_frame);
    if (!ok) {
        fprintf(stderr,
                "visible-lazy icon=%d ready=%d committed=%d loaded=%zu "
                "adoptions=%zu passes=%llu queue=%zu/%zu pending=%d "
                "error=\"%s\"\n",
                inline_icon, ready, committed,
                navigation.page.images.stats.loaded,
                navigation.performance.static_image_layout_adoptions,
                (unsigned long long) layout_passes,
                navigation.page.deferred_image_cursor,
                navigation.page.deferred_image_count,
                navigation_background_resources_pending(&navigation),
                navigation.last_error);
    }
    if (ready) fetch_trace_end();
    if (installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_visible_lazy_static_image_waits_until_idle(void)
{
    return test_visible_lazy_static_image_variant(false)
        && test_visible_lazy_static_image_variant(true);
}

/* A refusal anywhere in a static commit, including while its inline SVG is
   published ahead of the planning layout, either fails the commit cleanly or
   commits a usable page; a refused SVG publication takes the image-pressure
   fallback (no icon, no second attempt) and never adopts a layout that
   lacks the icon. */
static bool test_static_svg_publication_refusal_is_clean(void)
{
    static const char html[] =
        "<!doctype html><title>Icon refusal</title>"
        "<style>html,body{margin:0}img{display:block;width:24px;height:24px}"
        "</style><body><h1>Results</h1><a href=/play>"
        "<img loading=lazy src=/hero.svg>Play this result</a>"
        "<svg width=20 height=20 viewBox='0 0 20 20'><circle cx=10 cy=10 r=8 fill='#abc'/></svg></body>";
    size_t fallbacks_committed = 0, committed_runs = 0;
    bool ok = true;
    for (size_t attempt = 0; ok && attempt < 1200u; attempt++) {
        Budget budget;
        budget_init(&budget, 16 * MIB);
        bool installed = budget_install_lexbor(&budget);
        NavigationSession navigation = {0};
        bool ready = installed && navigation_init(&navigation, &budget, 4)
            && deferred_document_images_replay_begin();
        if (ready) {
            navigation_enable_external_resources(
                &navigation, 2, 32 * 1024, 16 * 1024,
                2, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
        }
        uint64_t generation = ready ? navigation_begin(&navigation) : 0;
        if (ready) budget_inject_failure_after(&budget, attempt);
        bool committed = ready && navigation_commit_static_html(
            &navigation, generation, "https://deferred-images.test/page",
            html, strlen(html), 480, NULL, NULL, true);
        bool injected = budget.injected_failure_count != 0;
        budget_clear_failure_injection(&budget);
        if (committed) {
            committed_runs++;
            bool icon = false;
            for (size_t i = 0; i < navigation.page.images.count; i++)
                icon |= navigation.page.images.items[i].pixels != NULL;
            if (navigation.performance.image_pressure_fallbacks != 0) {
                fallbacks_committed++;
                ok = !icon
                    && navigation.performance.static_image_layout_adoptions == 0;
            }
            ok = ok && navigation.page.loaded
                && navigation.page.layout.commands != NULL;
        }
        if (ready) fetch_trace_end();
        if (installed) navigation_destroy(&navigation);
        bool clean = budget.current == 0
            && budget_active_allocations(&budget, NULL) == 0
            && budget_categories_reconcile(&budget);
        if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
        if (!ok || !clean) {
            fprintf(stderr, "static svg refusal attempt=%zu committed=%d "
                    "clean=%d fallbacks=%zu\n", attempt, committed, clean,
                    navigation.performance.image_pressure_fallbacks);
            ok = false;
        }
        if (!injected) break;
    }
    if (ok && (fallbacks_committed == 0 || committed_runs == 0)) {
        fprintf(stderr, "static svg refusal never reached: committed=%zu "
                "fallbacks=%zu\n", committed_runs, fallbacks_committed);
        ok = false;
    }
    return ok;
}

/* A pending job borrows the live page's image table by address. A successful
   commit reuses that address before disposing of the old page. */
static bool test_retired_image_job_preserves_replacement(void)
{
    static const char old[] = "<body><img width=24 height=24 loading=lazy src=/tail.svg>";
    static const char next[] = "<body><img id=hero width=24 height=24 src=/hero.svg>";
    static const char url[] = "https://deferred-images.test/page";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession nav = {0};
    bool ready = installed && navigation_init(&nav, &budget, 4)
        && deferred_document_images_replay_begin();
    if (ready)
        navigation_enable_external_resources(&nav, 2, 32768, 16384, 2, 32768, 16384, 65536, 1000);
    bool admitted = ready && navigation_commit_static_html(
        &nav, navigation_begin(&nav), url, old, sizeof(old) - 1, 480, NULL, NULL, true)
        && navigation_run_background_resources(&nav)
        && nav.page.deferred_image_job && !nav.page.images.count;
    bool replaced = admitted && navigation_commit_static_html(
        &nav, navigation_begin(&nav), url, next, sizeof(next) - 1, 480, NULL, NULL, true);
    bool ok = replaced && nav.page.images.stats.loaded == 1
        && image_resource_available(images_find_node(&nav.page.images,
            test_find_id(lxb_dom_interface_node(nav.page.document.html), "hero")));
    if (!ok) fprintf(stderr, "image retirement: admitted=%d replaced=%d images=%zu loaded=%zu\n",
                     admitted, replaced, nav.page.images.count, nav.page.images.stats.loaded);
    if (ready) fetch_trace_end();
    if (installed) navigation_destroy(&nav);
    bool clean = !budget.current && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_visible_lazy_pair_overlaps_transport_and_decode(void)
{
    static const char html[] =
        "<!doctype html><title>Lazy image pair</title>"
        "<style>html,body{margin:0}img{display:block;width:24px;height:24px}"
        "</style><body><img id=first loading=lazy src=/hero.svg>"
        "<img id=second loading=lazy src=/tail.svg></body>";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 4)
        && deferred_document_images_replay_begin();
    if (ready) {
        navigation_enable_external_resources(
            &navigation, 2, 32 * 1024, 16 * 1024,
            2, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool committed = ready && navigation_commit_static_html(
        &navigation, generation, "https://deferred-images.test/page",
        html, sizeof(html) - 1u, 480, NULL, NULL, true);
    bool admitted = committed
        && navigation.page.deferred_image_count == 2
        && navigation.page.images.stats.loaded == 0
        && navigation_run_background_resources(&navigation)
        && navigation.page.deferred_image_job != NULL
        && navigation.page.deferred_image_batch_count == 2
        && navigation.page.images.stats.loaded == 0;
    size_t first_publish_pumps = 0;
    while (admitted && navigation.page.images.stats.loaded == 0
           && first_publish_pumps++ < 8u) {
        if (!navigation_run_background_resources(&navigation)) break;
    }
    bool first_published = admitted
        && navigation.page.deferred_image_job != NULL
        && navigation.page.deferred_image_batch_count == 2
        && navigation.page.images.stats.loaded == 1
        && navigation.performance.background_images_loaded == 1
        && navigation.performance.background_image_relayouts == 0
        && navigation.page.deferred_image_publication_age != 0;
    lxb_dom_node_t *root = ready
        ? lxb_dom_interface_node(navigation.page.document.html) : NULL;
    lxb_dom_node_t *first = root == NULL
        ? NULL : test_find_id(root, "first");
    lxb_dom_node_t *second = root == NULL
        ? NULL : test_find_id(root, "second");
    first_published = first_published && first != NULL && second != NULL
        && image_resource_available(images_find_node(
               &navigation.page.images, first))
        && !image_resource_available(images_find_node(
               &navigation.page.images, second));
    size_t pumps = 0;
    while (first_published
           && navigation_background_resources_pending(&navigation)
           && pumps++ < 16u) {
        if (!navigation_run_background_resources(&navigation)) break;
    }
    bool ok = first_published
        && !navigation_background_resources_pending(&navigation)
        && navigation.page.images.stats.loaded == 2
        && navigation.performance.background_images_loaded == 2
        && navigation.performance.background_image_relayouts == 0
        && navigation.incremental_relayouts == 1;
    if (ready) fetch_trace_end();
    if (installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

/* The <noscript> image fallback (image_noscript_arm): a placeholder the
   page's script leaves empty takes the one <img src> its <noscript> sibling
   holds, after the load event and a settle period (at once when the realm
   has stopped), as one request through the ordinary image queue. Script
   never sees it: the DOM, currentSrc, natural size and load events stay as
   the page left them. A placeholder its script fills requests nothing, and
   a fallback that fails is not asked for again. The
   pages are fixtures/http-noscript-images; requests count the page. The
   probe reports through globalThis.pocSummary. */
static void noscript_fallback_ticks(NavigationSession *navigation,
                                    size_t ticks)
{
    for (size_t tick = 0; tick < ticks; tick++) {
        (void) navigation_advance_runtime(navigation, 100, 8);
        size_t pumps = 0;
        while (navigation_background_resources_pending(navigation)
               && pumps++ < 16u) {
            if (!navigation_run_background_resources(navigation)) break;
        }
    }
}

static bool noscript_fallback_case(const char *page, const char *drawn_id,
                                   bool cover, bool memory_stop,
                                   const char *probe, const char *expected,
                                   size_t expected_images,
                                   bool failing)
{
    char error[256] = {0};
    char url[96];
    snprintf(url, sizeof(url), "https://noscript-images.test/%s", page);
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 4)
        && fetch_trace_replay_begin_response_keyed(
               TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-noscript-images",
               error, sizeof(error));
    if (ready) {
        navigation_enable_scripts(&navigation, 4 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 64 * 1024, 32 * 1024, 1000);
        navigation_enable_external_resources(
            &navigation, 2, 32 * 1024, 16 * 1024,
            2, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
        /* No memory-pressure growth: the 4 MiB limit is the limit. */
        navigation.fixed_script_memory_limits = true;
    }
    bool loaded = ready && navigation_load_url(
        &navigation, navigation_begin(&navigation), url, 64 * 1024, 1000,
        480, NULL, NULL, true);
    size_t pumps = 0;
    while (loaded && navigation_background_resources_pending(&navigation)
           && pumps++ < 16u) {
        if (!navigation_run_background_resources(&navigation)) break;
    }
    FetchTraceReplayStats before = {0};
    bool counted = loaded && fetch_trace_replay_stats(&before);
    /* Five seconds of page clock in 100 ms ticks, the image queue run to
       rest after each; then the reader moves away and back, settling at
       each place, which looks again and must not ask again. */
    FetchTraceReplayStats settled = {0};
    if (counted) {
        noscript_fallback_ticks(&navigation, 50u);
        counted = fetch_trace_replay_stats(&settled);
        (void) navigation_set_scroll(&navigation, 40);
        noscript_fallback_ticks(&navigation, 20u);
        (void) navigation_set_scroll(&navigation, 0);
        noscript_fallback_ticks(&navigation, 20u);
    }
    FetchTraceReplayStats after = {0};
    counted = counted && fetch_trace_replay_stats(&after);
    bool stopped = navigation.page.runtime == NULL
        && navigation.page.script_stop.reason
               == NAVIGATION_SCRIPT_STOP_MEMORY;
    bool drawn = drawn_id == NULL;
    lxb_dom_node_t *root = loaded
        ? lxb_dom_interface_node(navigation.page.document.html) : NULL;
    lxb_dom_node_t *target = root == NULL || drawn_id == NULL
        ? NULL : test_find_id(root, drawn_id);
    const ImageResource *image = target == NULL
        ? NULL : images_find_node(&navigation.page.images, target);
    for (size_t i = 0; image != NULL && image_resource_available(image)
         && i < navigation.page.layout.count; i++) {
        const DrawCommand *command = &navigation.page.layout.commands[i];
        /* A cover fills the placeholder's 40x20 box. */
        if (command->type == DRAW_IMAGE && command->image == image
            && command->width > 0 && command->height > 0
            && (command->image_fit == LAYOUT_IMAGE_FIT_COVER) == cover
            && (!cover || (command->width == 40 && command->height == 20)))
            drawn = true;
    }
    ScriptResult result;
    memset(&result, 0, sizeof(result));
    bool evaluated = probe != NULL && navigation.page.runtime != NULL
        && script_runtime_evaluate_diagnostic(
               navigation.page.runtime, probe, "<noscript-images>",
               &result);
    bool probed = probe == NULL || (evaluated
        && strcmp(result.summary, expected) == 0);
    bool ok = counted && !navigation.page.document.noscript_rendered
        && before.request_count == 1u
        /* A failing fallback is the deferred queue's like any image's: one
           retry (navigation_deferred_image_failed), the second of a pair
           once more alone. Its failure is then kept, and no look asks
           again. */
        && (failing
            ? after.request_count >= 1u + expected_images
                && after.request_count <= 1u + 3u * expected_images
            : after.request_count == 1u + expected_images)
        && settled.request_count == after.request_count
        && after.served_request_count == after.request_count
        && after.unmatched_request_count == 0
        && stopped == memory_stop && drawn && probed;
    if (!ok) {
        fprintf(stderr,
                "noscript-fallback %s ready=%d loaded=%d before=%zu "
                "settled=%zu requests=%zu served=%zu unmatched=%zu stopped=%d drawn=%d "
                "image=%d summary=\"%s\" error=\"%s\" last=\"%s\" %s\n",
                page, ready, loaded, before.request_count,
                settled.request_count, after.request_count, after.served_request_count,
                after.unmatched_request_count, stopped, drawn,
                image != NULL && image_resource_available(image),
                result.summary, result.error, navigation.last_error, error);
    }
    if (ready) fetch_trace_end();
    if (installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_noscript_image_fallback_fills_empty_placeholders(void)
{
    /* Arming schedules a viewport scan. A document with no fallbacks must
       never arm, but one inserted after parsing must still be noticed. */
    static const char plain[] = "<!doctype html><body>Article";
    static const char added[] = "<img><noscript><img src='cover.png'></noscript>";
    Budget budget;
    budget_init(&budget, 4 * MIB);
    if (!budget_install_lexbor(&budget)) return false;
    PocDocument doc = {0}, other = {0};
    bool parsed = document_parse(&doc, &budget, plain, sizeof(plain) - 1u, 17);
    bool other_parsed = parsed && document_parse(
        &other, &budget, added, sizeof(added) - 1u, 17);
    bool correct = other_parsed && image_noscript_arm(&other, NULL)
        && !image_noscript_arm(&doc, NULL)
        && doc.noscript_images == NULL
        && document_set_element_inner_html(&doc, document_body_node(&doc),
                                           added, sizeof(added) - 1u)
        && image_noscript_arm(&doc, NULL);
    if (other_parsed) document_destroy(&other);
    if (parsed) document_destroy(&doc);
    if (!budget_uninstall_lexbor(&budget) || budget.current != 0 || !correct)
        return false;
    return noscript_fallback_case(
               "image.html", "a", false, false,
               "const a=document.getElementById('a');"
               "globalThis.pocSummary=String(a.getAttribute('src'))+'|'"
               "+a.currentSrc+'|'"
               "+a.naturalWidth+'|'+loads+'|'"
               "+document.querySelector('noscript').textContent"
               ".includes('&amp;')",
               "null||0|0|true", 1u, false)
        && noscript_fallback_case(
               "cover.html", "b", true, false,
               "const b=document.getElementById('b');"
               "globalThis.pocSummary=b.childNodes.length+'|'"
               "+getComputedStyle(b).backgroundImage",
               "1|none", 1u, false)
        && noscript_fallback_case("filled.html", NULL, false, false,
                                  NULL, NULL, 2u, false)
        && noscript_fallback_case("stopped.html", "d", false, true,
                                  NULL, NULL, 1u, false)
        && noscript_fallback_case("missing.html", NULL, false, false,
                                  "globalThis.pocSummary=String(errors)",
                                  "0", 2u, true);
}

/* Same-origin policy for canvas readback: pixels from a cross-origin image
   must never reach script. Drawing such an image makes the canvas
   origin-unclean, readback and export then throw SecurityError, and the
   taint follows the pixels into any canvas they are drawn onto. A same-origin
   image leaves every readback available. */
static bool test_cross_origin_image_taints_canvas(void)
{
    static const char html[] =
        "<!doctype html><title>Canvas taint</title>"
        "<style>img{display:block;width:2px;height:2px}</style><body>"
        "<img id=same src=/same.svg>"
        "<img id=cross src=https://taint-other.test/cross.svg>"
        "<script>globalThis.pageReady=1</script></body>";
    static const char probe[] =
        "const probe=(id)=>{const c=document.createElement('canvas');"
        "c.width=2;c.height=2;const g=c.getContext('2d');"
        "g.drawImage(document.getElementById(id),0,0);"
        "let read='ok';try{g.getImageData(0,0,1,1)}catch(e){read=e.name}"
        "let url='ok';try{c.toDataURL()}catch(e){url=e.name}"
        "const copy=document.createElement('canvas');copy.width=2;copy.height=2;"
        "const cg=copy.getContext('2d');cg.drawImage(c,0,0);"
        "let copied='ok';try{cg.getImageData(0,0,1,1)}catch(e){copied=e.name}"
        "return read+'/'+url+'/'+copied};"
        "globalThis.pocSummary=probe('same')+'|'+probe('cross')+'|'"
        "+probe('same')+'|'+probe('cross')";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 4)
        && canvas_taint_replay_begin();
    if (ready) {
        navigation_enable_scripts(&navigation, 4 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 64 * 1024, 32 * 1024, 1000);
        navigation_enable_external_resources(
            &navigation, 2, 32 * 1024, 16 * 1024,
            2, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool committed = ready && navigation_commit_html(
        &navigation, generation, "https://taint-page.test/page",
        html, sizeof(html) - 1u, 480, NULL, NULL, true);
    size_t pumps = 0;
    while (committed && navigation_background_resources_pending(&navigation)
           && pumps++ < 16u) {
        if (!navigation_run_background_resources(&navigation)) break;
    }
    bool loaded = committed
        && navigation.page.images.stats.loaded == 2
        && navigation.page.runtime != NULL;
    ScriptResult probe_result;
    memset(&probe_result, 0, sizeof(probe_result));
    bool probed = loaded && script_runtime_evaluate_diagnostic(
        navigation.page.runtime, probe, "<canvas-taint>", &probe_result);
    bool ok = probed
        && strcmp(probe_result.summary,
                  "ok/ok/ok|SecurityError/SecurityError/SecurityError|"
                  "ok/ok/ok|SecurityError/SecurityError/SecurityError") == 0;
    if (!ok) {
        fprintf(stderr,
                "canvas-taint ready=%d committed=%d loaded=%zu runtime=%d "
                "probed=%d summary=\"%s\" error=\"%s\" last=\"%s\"\n",
                ready, committed, navigation.page.images.stats.loaded,
                navigation.page.runtime != NULL, probed,
                probe_result.summary, probe_result.error,
                navigation.last_error);
    }
    if (ready) fetch_trace_end();
    if (installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

/* Legacy single-byte documents (Encoding Standard, HTML 13.2.3): the
   fixtures hold "Привет, мир" in windows-1251 named by the HTTP charset,
   and in KOI8-R named only by <meta http-equiv>. The decoded DOM text is
   read back through JavaScript. The windows-1251 page also runs an external
   script in windows-1251 served without a charset (it inherits the
   document's encoding) and one in UTF-8 served with charset=utf-8. */
static bool legacy_charset_load(const char *fixture, const char *url,
                                size_t chunk_bytes, const char *probe,
                                const char *expected,
                                uint8_t expected_encoding)
{
    char error[256] = {0};
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 2)
        && fetch_trace_replay_begin(fixture, error, sizeof(error));
    if (ready) {
        navigation_enable_scripts(&navigation, 4 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 64 * 1024, 32 * 1024, 1000);
        if (chunk_bytes != 0)
            navigation_set_stream_delivery(
                &navigation, chunk_bytes, 0, 0, 0, 0, 0);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool loaded = ready && navigation_load_url(
        &navigation, generation, url, 64 * 1024, 1000, 480, NULL, NULL,
        true);
    ScriptResult result;
    memset(&result, 0, sizeof(result));
    bool probed = loaded && navigation.page.runtime != NULL
        && script_runtime_evaluate_diagnostic(
               navigation.page.runtime, probe, "<legacy-charset>", &result);
    bool ok = probed && strcmp(result.summary, expected) == 0
        && navigation.page.document.encoding == expected_encoding;
    if (!ok) {
        fprintf(stderr,
                "legacy-charset %s ready=%d loaded=%d probed=%d "
                "encoding=%u summary=\"%s\" error=\"%s\" last=\"%s\"\n",
                url, ready, loaded, probed,
                (unsigned) navigation.page.document.encoding,
                result.summary, result.error, navigation.last_error);
    }
    if (ready) fetch_trace_end();
    if (installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_legacy_charset_documents_decode(void)
{
    static const char hello_probe[] =
        "const hello='\\u041f\\u0440\\u0438\\u0432\\u0435\\u0442, "
        "\\u043c\\u0438\\u0440',hedgehog='\\u0401\\u0436\\u0438\\u043a',"
        "text=document.getElementById('p').textContent,"
        "q=document.getElementById('q');"
        "globalThis.pocSummary=[text===hello,"
        "document.title===hello||document.title==='t',"
        "q===null||q.getAttribute('data-legacy')===hedgehog,"
        "q===null||globalThis.utf8Script===hedgehog].join(',')+'|'+"
        "encodeURIComponent(text)";
    static const char expected[] =
        "true,true,true,true|"
        "%D0%9F%D1%80%D0%B8%D0%B2%D0%B5%D1%82%2C%20"
        "%D0%BC%D0%B8%D1%80";
    /* The header names windows-1251; both external scripts ran. */
    bool header = legacy_charset_load(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-legacy-charset",
        "https://charset.test/cp1251", 0, hello_probe, expected,
        TILEFINCH_ENCODING_WINDOWS_1251);
    /* Only <meta http-equiv> names KOI8-R. Delivered in 37-byte chunks,
       the declaration arrives after the first chunk was parsed as UTF-8;
       every byte before it was ASCII, so the decoder still switches. */
    bool meta = legacy_charset_load(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-legacy-charset-meta",
        "https://charset.test/koi8", 0, hello_probe, expected,
        TILEFINCH_ENCODING_KOI8_R);
    bool meta_chunked = legacy_charset_load(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-legacy-charset-meta",
        "https://charset.test/koi8", 37, hello_probe, expected,
        TILEFINCH_ENCODING_KOI8_R);
    return header && meta && meta_chunked;
}

static bool test_deferred_jpeg_decode_publishes_on_later_pump(void)
{
    static const unsigned char probe_png[] = {
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a,
        0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52,
        0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
        0x08, 0x04, 0x00, 0x00, 0x00, 0xb5, 0x1c, 0x0c,
        0x02, 0x00, 0x00, 0x00, 0x0b, 0x49, 0x44, 0x41,
        0x54, 0x78, 0xda, 0x63, 0x64, 0xf8, 0x0f, 0x00,
        0x01, 0x05, 0x01, 0x01, 0x27, 0x18, 0xe3, 0x66,
        0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44,
        0xae, 0x42, 0x60, 0x82
    };
    static const char html[] =
        "<!doctype html><title>Deferred JPEG</title>"
        "<style>img{display:block;width:24px;height:24px}</style>"
        "<img id=thumb loading=lazy src=\"data:image/jpeg;base64,"
        "/9j/4AAQSkZJRgABAgAAAQABAAD//gAQTGF2YzYyLjI4LjEwMgD/2wBDAAgEBAQE"
        "BAUFBQUFBQYGBgYGBgYGBgYGBgYGBgYHBwcICAgHBwcGBgcHCAgICAkJCQgICAgJ"
        "CQoKCgwMCwsODg4RERT/xABMAAEBAAAAAAAAAAAAAAAAAAAABQEBAQAAAAAAAAAA"
        "AAAAAAAAAAYQAQAAAAAAAAAAAAAAAAAAAAARAQAAAAAAAAAAAAAAAAAAAAD/wAAR"
        "CABAAEADASIAAhEAAxEA/9oADAMBAAIRAxEAPwCUAvEOAAAAAAAAAAAAAAAAAAAA"
        "AAAAAAAAAA//2Q==\">";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 4)
        && deferred_document_images_replay_begin();
    if (ready) {
        navigation_enable_external_resources(
            &navigation, 2, 32 * 1024, 16 * 1024,
            2, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool committed = ready && navigation_commit_static_html(
        &navigation, generation, "https://deferred-images.test/jpeg",
        html, sizeof(html) - 1u, 480, NULL, NULL, true);
    bool saw_pending_decode = false;
    bool saw_busy_probe = false;
    size_t pumps = 0;
    while (committed && navigation_background_resources_pending(&navigation)
           && pumps++ < 16u) {
        size_t loaded_before = navigation.page.images.stats.loaded;
        if (!navigation_run_background_resources(&navigation)) break;
        if (navigation.page.deferred_image_job != NULL
            && loaded_before == 0
            && navigation.page.images.stats.loaded == 0) {
            saw_pending_decode = true;
            int width = 0, height = 0, components = 0;
            bool webp = false;
            if (image_decode_probe_info(
                    &budget, probe_png, sizeof(probe_png),
                    &width, &height, &components, &webp)
                == IMAGE_DECODE_PROBE_BUSY) {
                saw_busy_probe = true;
            }
        }
    }
    lxb_dom_node_t *root = ready
        ? lxb_dom_interface_node(navigation.page.document.html) : NULL;
    lxb_dom_node_t *thumb = root == NULL
        ? NULL : test_find_id(root, "thumb");
    const ImageResource *image = thumb == NULL ? NULL
        : images_find_node(&navigation.page.images, thumb);
    int probe_width = 0, probe_height = 0, probe_components = 0;
    bool probe_webp = false;
    bool probe_retried = image_decode_probe_info(
        &budget, probe_png, sizeof(probe_png), &probe_width, &probe_height,
        &probe_components, &probe_webp) == IMAGE_DECODE_PROBE_SUPPORTED;
    bool ok = committed && saw_pending_decode && saw_busy_probe && probe_retried
        && !navigation_background_resources_pending(&navigation)
        && navigation.page.images.stats.loaded == 1
        && navigation.page.images.stats.downsampled == 1
        && image != NULL && image->pixels != NULL
        && image->source_width == 64 && image->source_height == 64
        && image->width > 0 && image->width <= 24
        && image->height > 0 && image->height <= 24;
    if (!ok) {
        fprintf(stderr,
                "deferred-jpeg ready=%d committed=%d pending=%d busy=%d "
                "retried=%d pumps=%zu "
                "loaded=%zu downsampled=%zu image=%d pixels=%d "
                "source=%dx%d target=%dx%d skipped=%zu error=\"%s\"\n",
                ready, committed, saw_pending_decode, saw_busy_probe,
                probe_retried, pumps,
                navigation.page.images.stats.loaded,
                navigation.page.images.stats.downsampled,
                image != NULL, image != NULL && image->pixels != NULL,
                image == NULL ? 0 : image->source_width,
                image == NULL ? 0 : image->source_height,
                image == NULL ? 0 : image->width,
                image == NULL ? 0 : image->height,
                navigation.page.images.stats.skipped_limit,
                navigation.last_error);
    }
    if (ready) fetch_trace_end();
    if (installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

/* A JPEG whose header probes fine but whose scan the decode worker
   refuses (its scan names a component the frame lacks) failed for good:
   it is recorded as the image's failure, which fires its error event once
   the table is published (test_connected_image_errors), not as a limit
   skip, which left it with neither load nor error and complete false. The
   one retry fails the same way and keeps the one record. */
static bool test_deferred_jpeg_decode_failure_is_an_error(void)
{
    static const char html[] =
        "<!doctype html><title>Deferred corrupt JPEG</title>"
        "<style>img{display:block;width:24px;height:24px}</style>"
        "<img id=thumb loading=lazy src=\"data:image/jpeg;base64,"
        "/9j/4AAQSkZJRgABAgAAAQABAAD//gAQTGF2YzYyLjI4LjEwMgD/2wBDAAgEBAQE"
        "BAUFBQUFBQYGBgYGBgYGBgYGBgYGBgYHBwcICAgHBwcGBgcHCAgICAkJCQgICAgJ"
        "CQoKCgwMCwsODg4RERT/xABMAAEBAAAAAAAAAAAAAAAAAAAABQEBAQAAAAAAAAAA"
        "AAAAAAAAAAYQAQAAAAAAAAAAAAAAAAAAAAARAQAAAAAAAAAAAAAAAAAAAAD/wAAR"
        "CABAAEADASIAAhEAAxEA/9oADAMJAAIRAxEAPwCUAvEOAAAAAAAAAAAAAAAAAAAA"
        "AAAAAAAAAA//2Q==\">";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 4)
        && deferred_document_images_replay_begin();
    if (ready) {
        navigation_enable_external_resources(
            &navigation, 2, 32 * 1024, 16 * 1024,
            2, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool committed = ready && navigation_commit_static_html(
        &navigation, generation, "https://deferred-images.test/jpeg",
        html, sizeof(html) - 1u, 480, NULL, NULL, true);
    bool saw_pending_decode = false;
    size_t pumps = 0;
    while (committed && navigation_background_resources_pending(&navigation)
           && pumps++ < 64u) {
        if (!navigation_run_background_resources(&navigation)) break;
        saw_pending_decode |= navigation.page.deferred_image_job != NULL;
    }
    lxb_dom_node_t *root = ready
        ? lxb_dom_interface_node(navigation.page.document.html) : NULL;
    lxb_dom_node_t *thumb = root == NULL
        ? NULL : test_find_id(root, "thumb");
    const ExternalImageStats *stats = &navigation.page.images.stats;
    bool ok = committed && saw_pending_decode && thumb != NULL
        && !navigation_background_resources_pending(&navigation)
        && stats->loaded == 0 && stats->unsupported != 0
        && stats->skipped_limit == 0
        && !image_resource_available(
               images_find_node(&navigation.page.images, thumb))
        && navigation.page.images.failure_count == 1
        && navigation.page.images.failures[0].node == thumb;
    if (!ok) {
        fprintf(stderr,
                "deferred-jpeg-failure committed=%d pending=%d pumps=%zu "
                "loaded=%zu unsupported=%zu skipped=%zu failures=%zu "
                "error=\"%s\"\n",
                committed, saw_pending_decode, pumps, stats->loaded,
                stats->unsupported, stats->skipped_limit,
                navigation.page.images.failure_count, navigation.last_error);
    }
    if (ready) fetch_trace_end();
    if (installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_visible_lazy_queue_continues_after_first_pair(void)
{
    static const char html[] =
        "<!doctype html><title>Lazy image queue</title>"
        "<style>html,body{margin:0}img{display:block;width:24px;height:24px}"
        "</style><body><img id=first loading=lazy src=/hero.svg>"
        "<img id=second loading=lazy src=/tail.svg>"
        "<img id=third loading=lazy src=/hero.svg>"
        "<img id=fourth loading=lazy src=/tail.svg></body>";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 4)
        && deferred_document_images_replay_begin();
    if (ready) {
        navigation_enable_external_resources(
            &navigation, 4, 64 * 1024, 16 * 1024,
            4, 64 * 1024, 16 * 1024, 128 * 1024, 1000);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool committed = ready && navigation_commit_static_html(
        &navigation, generation, "https://deferred-images.test/page",
        html, sizeof(html) - 1u, 480, NULL, NULL, true);
    bool first_pair = committed
        && navigation.page.deferred_image_count == 4
        && navigation_run_background_resources(&navigation)
        && navigation.page.deferred_image_batch_count == 2;
    size_t first_publish_pumps = 0;
    while (first_pair && navigation.page.images.stats.loaded == 0
           && first_publish_pumps++ < 8u) {
        if (!navigation_run_background_resources(&navigation)) break;
    }
    first_pair = first_pair && navigation.page.images.stats.loaded == 1;
    size_t pumps = 0;
    while (first_pair
           && navigation_background_resources_pending(&navigation)
           && pumps++ < 24u) {
        if (!navigation_run_background_resources(&navigation)) break;
    }
    lxb_dom_node_t *root = ready
        ? lxb_dom_interface_node(navigation.page.document.html) : NULL;
    bool ok = first_pair
        && !navigation_background_resources_pending(&navigation)
        && image_resource_available(images_find_node(
               &navigation.page.images, test_find_id(root, "first")))
        && image_resource_available(images_find_node(
               &navigation.page.images, test_find_id(root, "second")))
        && image_resource_available(images_find_node(
               &navigation.page.images, test_find_id(root, "third")))
        && image_resource_available(images_find_node(
               &navigation.page.images, test_find_id(root, "fourth")));
    if (ready) fetch_trace_end();
    if (installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_focused_deferred_image_follows_active_pair(void)
{
    static const char html[] =
        "<!doctype html><title>Focused lazy image</title>"
        "<style>html,body{margin:0}img{display:block;width:24px;height:24px}"
        "</style><body><img id=first loading=lazy src=/hero.svg>"
        "<img id=second loading=lazy src=/tail.svg>"
        "<img id=third loading=lazy src=/hero.svg>"
        "<img id=fourth loading=lazy src=/tail.svg></body>";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 4)
        && deferred_document_images_replay_begin();
    if (ready) {
        navigation_enable_external_resources(
            &navigation, 4, 64 * 1024, 16 * 1024,
            4, 64 * 1024, 16 * 1024, 128 * 1024, 1000);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool committed = ready && navigation_commit_static_html(
        &navigation, generation, "https://deferred-images.test/page",
        html, sizeof(html) - 1u, 480, NULL, NULL, true);
    bool first_published = committed
        && navigation.page.deferred_image_count == 4
        && navigation_run_background_resources(&navigation)
        && navigation.page.deferred_image_job != NULL
        && navigation.page.deferred_image_batch_count == 2;
    size_t first_publish_pumps = 0;
    while (first_published && navigation.page.images.stats.loaded == 0
           && first_publish_pumps++ < 8u) {
        if (!navigation_run_background_resources(&navigation)) break;
    }
    first_published = first_published
        && navigation.page.images.stats.loaded == 1
        && navigation.page.deferred_image_job != NULL;
    lxb_dom_node_t *second = first_published
        ? test_find_id(
              lxb_dom_interface_node(navigation.page.document.html), "second")
        : NULL;
    lxb_dom_node_t *third = first_published
        ? test_find_id(
              lxb_dom_interface_node(navigation.page.document.html), "third")
        : NULL;
    lxb_dom_node_t *fourth = first_published
        ? test_find_id(
              lxb_dom_interface_node(navigation.page.document.html), "fourth")
        : NULL;
    lxb_dom_node_t *first = first_published
        ? test_find_id(
              lxb_dom_interface_node(navigation.page.document.html), "first")
        : NULL;
    bool prioritized = first_published && second != NULL && third != NULL
        && fourth != NULL && first != NULL
        && navigation_prioritize_deferred_image(&navigation, fourth);
    bool reprioritized = prioritized
        && navigation_prioritize_deferred_image(&navigation, third);
    bool ok = reprioritized
        && navigation.page.deferred_image_job != NULL
        && navigation.page.deferred_image_batch_count == 2
        && navigation.page.deferred_image_cursor == 0
        && navigation.page.deferred_image_targets[0].node == first
        && navigation.page.deferred_image_targets[1].node == second
        && navigation.page.deferred_image_targets[2].node == third
        && navigation.page.deferred_image_targets[3].node == fourth
        && navigation.page.images.stats.loaded == 1
        && image_resource_available(images_find_node(
               &navigation.page.images, first));
    if (ready) fetch_trace_end();
    if (installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_deferred_image_focus_rotation_preserves_order(void)
{
    static const char html[] =
        "<!doctype html><title>Stable focused order</title>"
        "<style>html,body{margin:0}img{display:block;width:24px;height:24px}"
        "</style><body><img id=first loading=lazy src=/one.svg>"
        "<img id=second loading=lazy src=/two.svg>"
        "<img id=third loading=lazy src=/three.svg>"
        "<img id=fourth loading=lazy src=/four.svg></body>";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_enable_external_resources(
            &navigation, 4, 64 * 1024, 16 * 1024,
            4, 64 * 1024, 16 * 1024, 128 * 1024, 1000);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool committed = ready && navigation_commit_static_html(
        &navigation, generation, "https://stable-order.test/page",
        html, sizeof(html) - 1u, 480, NULL, NULL, true);
    lxb_dom_node_t *root = committed
        ? lxb_dom_interface_node(navigation.page.document.html) : NULL;
    lxb_dom_node_t *first = root == NULL
        ? NULL : test_find_id(root, "first");
    lxb_dom_node_t *second = root == NULL
        ? NULL : test_find_id(root, "second");
    lxb_dom_node_t *third = root == NULL
        ? NULL : test_find_id(root, "third");
    lxb_dom_node_t *fourth = root == NULL
        ? NULL : test_find_id(root, "fourth");
    bool initial = committed && first != NULL && second != NULL
        && third != NULL && fourth != NULL
        && navigation.page.deferred_image_count == 4
        && navigation.page.deferred_image_cursor == 0
        && navigation.page.deferred_image_targets[0].node == first
        && navigation.page.deferred_image_targets[1].node == second
        && navigation.page.deferred_image_targets[2].node == third
        && navigation.page.deferred_image_targets[3].node == fourth;
    bool promoted_second = initial
        && navigation_prioritize_deferred_image(&navigation, second)
        && navigation.page.deferred_image_targets[0].node == second
        && navigation.page.deferred_image_targets[1].node == first
        && navigation.page.deferred_image_targets[2].node == third
        && navigation.page.deferred_image_targets[3].node == fourth;
    /* Model the singular queue transition after item 2 commits. The image
       loader's completion mechanics are covered separately; this test pins
       only the ordering reducer so no transport timing can obscure it. */
    if (promoted_second) navigation.page.deferred_image_cursor = 1;
    bool promoted_third = promoted_second
        && navigation_prioritize_deferred_image(&navigation, third);
    bool ok = promoted_third
        && navigation.page.deferred_image_cursor == 1
        && navigation.page.deferred_image_targets[0].node == second
        && navigation.page.deferred_image_targets[1].node == third
        && navigation.page.deferred_image_targets[2].node == first
        && navigation.page.deferred_image_targets[3].node == fourth;
    if (installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_visible_lazy_pair_retries_only_failed_suffix(void)
{
    static const char html[] =
        "<!doctype html><title>Lazy image partial failure</title>"
        "<style>html,body{margin:0}img{display:block;width:24px;height:24px}"
        "</style><body><img loading=lazy src=/hero.svg>"
        "<img loading=lazy src=/tail.svg></body>";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 4)
        && deferred_document_images_partial_failure_replay_begin();
    if (ready) {
        navigation_enable_external_resources(
            &navigation, 2, 32 * 1024, 16 * 1024,
            2, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool committed = ready && navigation_commit_static_html(
        &navigation, generation, "https://deferred-images.test/page",
        html, sizeof(html) - 1u, 480, NULL, NULL, true);
    bool first_published = false;
    bool suffix_failed = false;
    size_t pumps = 0;
    while (committed && navigation_background_resources_pending(&navigation)
           && pumps++ < 24u) {
        if (!navigation_run_background_resources(&navigation)) break;
        if (navigation.page.images.stats.loaded == 1
            && navigation.page.deferred_image_cursor == 0) {
            first_published = true;
        }
        if (navigation.page.deferred_image_cursor == 1
            && navigation.page.deferred_image_targets != NULL
            && navigation.page.deferred_image_targets[1].retry_count == 1) {
            suffix_failed = true;
            break;
        }
    }
    bool ok = first_published && suffix_failed
        && navigation.page.images.stats.loaded == 1
        && image_resource_available(images_find_node(
               &navigation.page.images,
               navigation.page.deferred_image_targets[0].node))
        && !image_resource_available(images_find_node(
               &navigation.page.images,
               navigation.page.deferred_image_targets[1].node));
    if (ready) fetch_trace_end();
    if (installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_failed_visible_image_retries_after_first_paint(void)
{
    static const char html[] =
        "<!doctype html><title>Retry visible image</title>"
        "<style>html,body{margin:0}img{display:block;width:24px;height:24px}"
        "#tail{margin-top:600px}</style>"
        "<body><img id=hero src=/hero.svg>"
        "<img id=tail src=/tail.svg></body>";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 4)
        && deferred_document_images_replay_begin();
    if (ready) {
        navigation_enable_external_resources(
            &navigation, 2, 32 * 1024, 16 * 1024,
            2, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
        fetch_inject_failure_once(FETCH_INJECT_TLS);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool committed = ready && navigation_commit_static_html(
        &navigation, generation, "https://deferred-images.test/page",
        html, sizeof(html) - 1u, 480, NULL, NULL, true);
    fetch_inject_failure_once(FETCH_INJECT_NONE);
    bool first_frame = committed && navigation.page.loaded
        && navigation.page.images.stats.loaded == 0
        && navigation.page.images.stats.failed == 1
        && navigation.page.deferred_image_count == 2
        && navigation_background_resources_pending(&navigation);
    size_t pumps = 0;
    while (first_frame
           && navigation_background_resources_pending(&navigation)
           && pumps++ < 40u) {
        if (!navigation_run_background_resources(&navigation)) break;
    }
    bool ok = first_frame && navigation.page.loaded
        && !navigation_background_resources_pending(&navigation)
        && navigation.page.images.stats.loaded == 2
        && navigation.performance.background_images_loaded == 2
        && navigation.performance.background_image_relayouts == 0
        && navigation.incremental_relayouts == 2
        && navigation.performance.background_image_failures == 0;
    if (ready) fetch_trace_end();
    if (installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool pause_resource_work(void *context, const char *phase,
                                size_t completed, unsigned boundary)
{
    (void) completed;
    if (!(boundary & TILEFINCH_COOPERATE_RESOURCE)
        || strcmp(phase, "background-resource") != 0) return true;
    ++*(unsigned *)context;
    return false;
}

static bool test_page_resource_turns(void)
{
    static const char html[] =
        "<!doctype html><style>@font-face{font-family:Test;"
        "src:url(/face.ttf) format(truetype),url(/other.ttf) format(truetype)}"
        "body{font-family:Test}</style><body>Visible";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession nav = {0};
    bool ok = installed && navigation_init(&nav, &budget, 4);
    if (ok) {
        navigation_enable_web_fonts(&nav, 2, 256 * 1024, 256 * 1024, MIB, 5000);
        uint64_t generation = navigation_begin(&nav);
        ok = navigation_commit_html(&nav, generation, "https://font-background.test/page",
            html, sizeof(html) - 1, 480, NULL, NULL, true);
    }
    unsigned paused = 0;
    TilefinchPlatformServices services = {.context = &paused, .cooperate_at = pause_resource_work};
    fetch_inject_failure_once(FETCH_INJECT_TLS);
    nav.page.image_continuation_pending = true;
    tilefinch_platform_set_services(&services);
    bool yielded = ok && navigation_run_background_resources(&nav)
        && !nav.performance.background_font_slices && !nav.performance.background_image_batches
        && nav.page.image_continuation_pending && !nav.page.external_fonts.attempted;
    tilefinch_platform_set_services(NULL);
    bool first = ok && navigation_run_background_resources(&nav)
        && nav.performance.background_font_slices == 1
        && !nav.performance.background_image_batches && nav.page.external_font_loader.request_id;
    uint64_t request = nav.page.external_font_loader.request_id;
    bool second = ok && navigation_run_background_resources(&nav)
        && nav.performance.background_font_slices == 1
        && nav.performance.background_image_batches == 1;
    fetch_inject_failure_once(FETCH_INJECT_NONE);
    (void) navigation_hold_network_work(&nav, "pause");
    FetchRequestProgress state = {0};
    bool released = !nav.page.external_font_loader.request_id
        && !fetch_scheduler_request_progress(nav.page.resource_scheduler, request, &state)
        && !navigation_background_resources_pending(&nav)
        && navigation_run_background_resources(&nav)
        && nav.performance.background_font_slices == 1;
    fetch_scheduler_domain_set_held(nav.page.fetch_domain, false);
    fetch_inject_failure_once(FETCH_INJECT_TLS);
    bool resumed = released && navigation_background_resources_pending(&nav)
        && navigation_run_background_resources(&nav)
        && nav.page.external_font_loader.request_id != 0
        && nav.page.external_font_loader.pending_source == 1
        && nav.page.external_fonts.attempted == 2;
    fetch_inject_failure_once(FETCH_INJECT_NONE);
    if (!yielded || paused != 1 || !first || !second || !resumed)
        fprintf(stderr, "resource scheduler: paused=%u yielded=%d font-only=%d "
                "image-only=%d released=%d resumed=%d\n",
                paused, yielded, first, second, released, resumed);
    if (installed) navigation_destroy(&nav);
    bool clean = !budget.current && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean && yielded && paused == 1 && first && second && resumed;
}

static bool test_web_fonts_begin_after_fallback_layout(void)
{
    static const char html[] =
        "<!doctype html><style>"
        "@font-face{font-family:DeferredFace;"
        "src:url(https://font-background.test/font.ttf) format(truetype)}"
        "body{font-family:DeferredFace,sans-serif}"
        "</style><body>fallback first</body>";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_enable_web_fonts(
            &navigation, 1, 256 * 1024, 256 * 1024, 1 * MIB, 1000);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool committed = ready && navigation_commit_html(
        &navigation, generation, "https://font-background.test/page",
        html, sizeof(html) - 1u, 480, NULL, NULL, true);
    FontFace *face = committed ? stylesheet_web_font_face(
        &navigation.page.stylesheet, 0, false) : NULL;
    size_t relayouts_before = navigation.performance.fast_relayouts
        + navigation.performance.full_relayouts;
    bool fallback_frame = committed && navigation.page.loaded
        && navigation.page.layout.count != 0 && face != NULL && !face->loaded
        && navigation.page.external_fonts.sources_discovered == 1
        && navigation.page.external_fonts.attempted == 0
        && fetch_scheduler_pending(navigation.page.resource_scheduler) == 0
        && navigation_background_resources_pending(&navigation);

    /* The deterministic transport fault must remain unconsumed by commit:
       the first idle slice only enqueues, and the next bounded pump settles
       it without invalidating the usable fallback layout. */
    fetch_inject_failure_once(FETCH_INJECT_TLS);
    bool enqueued = fallback_frame
        && navigation_run_background_resources(&navigation);
    bool pending_after_enqueue = enqueued
        && navigation.page.external_fonts.attempted == 1
        && navigation_background_resources_pending(&navigation);
    bool settled = pending_after_enqueue
        && navigation_run_background_resources(&navigation);
    fetch_inject_failure_once(FETCH_INJECT_NONE);
    size_t relayouts_after = navigation.performance.fast_relayouts
        + navigation.performance.full_relayouts;
    bool ok = settled && navigation.page.loaded && !face->loaded
        && !navigation_background_resources_pending(&navigation)
        && fetch_scheduler_pending(navigation.page.resource_scheduler) == 0
        && navigation.page.external_fonts.failed == 1
        && navigation.performance.background_font_slices == 2
        && navigation.performance.background_fonts_loaded == 0
        && navigation.performance.background_font_relayouts == 0
        && navigation.performance.background_font_failures == 1
        && relayouts_after == relayouts_before;
    if (!ok) {
        fprintf(stderr,
                "font-background ready=%d committed=%d fallback=%d "
                "enqueued=%d pending-after=%d settled=%d page=%d face=%d "
                "sources=%zu attempts=%zu failures=%zu scheduler=%zu "
                "pending=%d slices=%zu loaded=%zu relayouts=%zu "
                "background-failures=%zu layout-relayouts=%zu/%zu "
                "error=\"%s\"\n",
                ready, committed, fallback_frame, enqueued,
                pending_after_enqueue, settled, navigation.page.loaded,
                face != NULL && face->loaded,
                navigation.page.external_fonts.sources_discovered,
                navigation.page.external_fonts.attempted,
                navigation.page.external_fonts.failed,
                fetch_scheduler_pending(
                    navigation.page.resource_scheduler),
                navigation_background_resources_pending(&navigation),
                navigation.performance.background_font_slices,
                navigation.performance.background_fonts_loaded,
                navigation.performance.background_font_relayouts,
                navigation.performance.background_font_failures,
                relayouts_before, relayouts_after, navigation.last_error);
    }
    if (installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static lxb_dom_node_t *late_style_node(PocDocument *document)
{
    lxb_dom_node_t *node = document_body_node(document);
    for (node = node == NULL ? NULL : node->first_child; node != NULL;
         node = node->next) {
        size_t length = 0;
        const char *id = document_attribute(node, "id", &length);
        if (id != NULL && length == 4 && memcmp(id, "late", 4) == 0)
            return node;
    }
    return NULL;
}

/* A <style> in the body after the preview's stylesheet checkpoint is a pure
   suffix of the stylesheet inputs. Commit must append it to the preview's
   sheet rather than rebuild every sheet, and must admit it under the page's
   own Content-Security-Policy (the parser's document has already moved). */
static bool run_late_body_style(const char *fixture, const char *url,
                                const char *user_css,
                                uint32_t expected_color, bool expected_flex)
{
    Budget budget;
    budget_init(&budget, 24 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    ProgressivePreviewProbe probe = {0};
    char path[512], error[256] = {0};
    snprintf(path, sizeof(path), "%s%s", TILEFINCH_TEST_SOURCE_DIR, fixture);
    bool ready = lexbor_installed
        && navigation_init(&navigation, &budget, 4)
        && navigation_set_progressive_paint_hook(
               &navigation, capture_progressive_preview, &probe)
        && fetch_trace_replay_begin(path, error, sizeof(error));
    if (ready) {
        navigation_enable_external_resources(
            &navigation, 2, 32 * 1024, 16 * 1024,
            2, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
        navigation_set_stream_delivery(&navigation, 512, 0, 0, 0, 0, 0);
        if (user_css != NULL)
            ready = navigation_set_user_css(
                &navigation, user_css, strlen(user_css));
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    NavigationLoad *load = ready ? navigation_load_begin_url(
        &navigation, generation, url, 64 * 1024, 1000, 480,
        NULL, NULL, true) : NULL;
    NavigationLoadQuota quota = {
        .fetch = {
            .maximum_body_callbacks = 1,
            .maximum_body_bytes = 512,
            .maximum_time_us = 10000
        },
        .maximum_parser_body_bytes = 512,
        .maximum_parser_time_us = 10000
    };
    for (size_t i = 0; load != NULL && i < 256; i++) {
        if (navigation_load_status(load) != NAVIGATION_LOAD_PENDING) break;
        (void) navigation_load_pump(load, &quota);
    }
    bool loaded = load != NULL && finish_bounded(load, &quota);
    lxb_dom_node_t *late = loaded
        ? late_style_node(&navigation.page.document) : NULL;
    ComputedStyle style = {0};
    if (late != NULL)
        style = style_for_node(&navigation.page.stylesheet, late, NULL);
    bool late_applied = style.display == DISPLAY_FLEX;
    bool ok = loaded && late != NULL
        && navigation.performance.streaming_preview_paints == 1
        && navigation.performance.blocking_stylesheet_builds == 1
        && navigation.performance.blocking_stylesheet_commit_continuations
             == 1
        && navigation.performance.blocking_stylesheet_adoptions == 1
        /* The head rule survives the append, the body rule obeys CSP, and
           user CSS keeps its origin (these match a from-scratch build). */
        && style.color == expected_color
        && late_applied == expected_flex;
    if (!ok) {
        fprintf(stderr,
                "late-body-style %s loaded=%d late=%d paints=%zu builds=%zu "
                "commit-continuations=%zu adoptions=%zu color=%06x "
                "flex=%d error=\"%s\" replay=\"%s\"\n",
                fixture, loaded, late != NULL,
                navigation.performance.streaming_preview_paints,
                navigation.performance.blocking_stylesheet_builds,
                navigation.performance
                    .blocking_stylesheet_commit_continuations,
                navigation.performance.blocking_stylesheet_adoptions,
                (unsigned) style.color, late_applied,
                navigation.last_error, error);
    }
    navigation_load_destroy(load);
    if (ready) fetch_trace_end();
    if (lexbor_installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_commit_appends_late_body_style(void)
{
    /* The device always installs user CSS. It is a separate cascade origin
       that overrides author normal rules whether or not an author suffix is
       appended after it; a from-scratch build resolves the same values. */
    static const char user_css[] = "#late{display:block;color:#654321}";
    return run_late_body_style(
               "/fixtures/http-late-body-style",
               "https://late-style.test/document", NULL, 0x123456u, true)
        && run_late_body_style(
               "/fixtures/http-late-body-style",
               "https://late-style.test/document", user_css, 0x654321u,
               false)
        && run_late_body_style(
               "/fixtures/http-late-body-style-csp",
               "https://late-style-csp.test/document", NULL, 0x123456u,
               false);
}

static bool test_streaming_preview_precedes_eof(void)
{
    Budget budget;
    budget_init(&budget, 24 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    ProgressivePreviewProbe probe = {0};
    bool ready = lexbor_installed
        && navigation_init(&navigation, &budget, 4)
        && navigation_set_progressive_paint_hook(
               &navigation, capture_progressive_preview, &probe)
        && streaming_preview_replay_begin();
    if (ready) {
        navigation_enable_scripts(&navigation, 4 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 32 * 1024, 16 * 1024, 1000);
        navigation_enable_external_resources(
            &navigation, 2, 32 * 1024, 16 * 1024,
            2, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
        navigation_set_stream_delivery(
            &navigation, 64, 0, 0, 0, 0, 0);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    NavigationLoad *load = ready ? navigation_load_begin_url(
        &navigation, generation,
        "https://stream-preview.test/document", 4096, 1000, 480,
        NULL, NULL, true) : NULL;
    NavigationLoadQuota quota = {
        .fetch = {
            .maximum_body_callbacks = 1,
            .maximum_body_bytes = 64,
            .maximum_time_us = 10000
        },
        .maximum_parser_body_bytes = 64,
        .maximum_parser_time_us = 10000
    };
    bool painted_while_pending = false;
    for (size_t i = 0; load != NULL && i < 128; i++) {
        NavigationLoadStatus status = navigation_load_status(load);
        if (status != NAVIGATION_LOAD_PENDING) break;
        status = navigation_load_pump(load, &quota);
        if (probe.calls != 0 && status == NAVIGATION_LOAD_PENDING
            && !navigation.page.loaded) {
            painted_while_pending = true;
        }
    }
    bool loaded = load != NULL
        && finish_bounded(load, &quota);
    lxb_dom_node_t *body = loaded
        ? document_body_node(&navigation.page.document) : NULL;
    size_t script_ran_length = 0;
    const char *script_ran = body == NULL ? NULL : document_attribute(
        body, "data-script-ran", &script_ran_length);
    bool ok = loaded && painted_while_pending
        && probe.calls == 1 && probe.boxes != 0
        && !probe.script_ran_at_paint
        && script_ran != NULL && script_ran_length == 3
        && memcmp(script_ran, "yes", 3) == 0
        && !probe.candidate_loaded && !probe.tail_visible
        && navigation.performance.streaming_preview_checks >= 1
        && navigation.performance.streaming_preview_attempts == 1
        && navigation.performance.streaming_preview_paints == 1
        && navigation.performance.streaming_preview_pre_script_checks == 1
        && navigation.performance.streaming_preview_pre_script_paints == 1
        && navigation.performance.streaming_preview_empty_raster_skips == 0
        && navigation.performance.progressive_layout_attempts == 1
        && navigation.performance.blocking_stylesheet_builds == 1
        && navigation.performance
             .blocking_stylesheet_continuation_fallbacks == 0
        && navigation.performance.streaming_preview_source_bytes < 1531
        && navigation.performance.streaming_preview_node_count
             < navigation.page.document.node_count
        && navigation.performance.partial_layouts == 1
        && navigation.performance.partial_paints == 1
        && navigation.performance.blocking_script_sample_count == 2
        && navigation.performance.parser_script_compile_us > 0
        && navigation.performance.first_paint_us != 0
        && navigation.page.loaded
        && strcmp(navigation.page.document.title,
                  "Streaming preview") == 0;
    if (!ok) {
        fprintf(stderr,
                "stream-preview loaded=%d pending=%d calls=%zu boxes=%zu "
                "candidate-loaded=%d tail=%d script-at-paint=%d "
                "script-final=%.*s checks=%zu attempts=%zu "
                "paints=%zu source=%zu nodes=%zu/%zu partial=%zu/%zu "
                "samples=%zu compile=%llu pre-script=%zu/%zu "
                "style-cont=%zu/%zu visibility=%zu/%zu/%zu "
                "layout-attempts=%zu empty=%zu status=%d error=\"%s\"\n",
                loaded, painted_while_pending, probe.calls, probe.boxes,
                probe.candidate_loaded, probe.tail_visible,
                probe.script_ran_at_paint, (int) script_ran_length,
                script_ran == NULL ? "" : script_ran,
                navigation.performance.streaming_preview_checks,
                navigation.performance.streaming_preview_attempts,
                navigation.performance.streaming_preview_paints,
                navigation.performance.streaming_preview_source_bytes,
                navigation.performance.streaming_preview_node_count,
                navigation.page.document.node_count,
                navigation.performance.partial_layouts,
                navigation.performance.partial_paints,
                navigation.performance.blocking_script_sample_count,
                (unsigned long long)
                    navigation.performance.parser_script_compile_us,
                navigation.performance.streaming_preview_pre_script_paints,
                navigation.performance.streaming_preview_pre_script_checks,
                navigation.performance.blocking_stylesheet_continuations,
                navigation.performance
                    .blocking_stylesheet_continuation_fallbacks,
                navigation.performance.streaming_preview_visibility_skips,
                navigation.performance.streaming_preview_visibility_checks,
                navigation.performance.streaming_preview_visibility_nodes,
                navigation.performance.progressive_layout_attempts,
                navigation.performance.streaming_preview_empty_raster_skips,
                load == NULL ? -1 : (int) navigation_load_status(load),
                navigation.last_error);
        fprintf(stderr,
                "stream-preview-scripts discovered=%zu blocking=%zu "
                "attempted=%zu loaded=%zu failed=%zu skipped=%zu "
                "pressure=%zu bytes=%zu budget=%zu/%zu remaining=%zu\n",
                navigation.script_discovered,
                navigation.script_parser_blocking,
                navigation.script_attempted,
                navigation.script_loaded,
                navigation.script_failed,
                navigation.script_skipped_quota,
                navigation.script_skipped_pressure,
                navigation.script_bytes, budget.current, budget.limit,
                budget_remaining(&budget));
    }
    navigation_load_destroy(load);
    if (ready) fetch_trace_end();
    if (lexbor_installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

/* A parser-blocking script frees nodes the streaming preview already styled.
   The preview's layout cache becomes the page's at commit, so what the script
   freed must leave that cache when it happens: nothing else reports it. */
static bool test_streaming_preview_cache_follows_parser_frees(void)
{
    Budget budget;
    budget_init(&budget, 24 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    ProgressivePreviewProbe probe = {0};
    char error[256] = {0};
    bool ready = lexbor_installed
        && navigation_init(&navigation, &budget, 4)
        && navigation_set_progressive_paint_hook(
               &navigation, capture_progressive_preview, &probe)
        && fetch_trace_replay_begin(
               TILEFINCH_TEST_SOURCE_DIR
               "/fixtures/http-stream-preview-retire", error, sizeof(error));
    if (ready) {
        navigation_enable_scripts(&navigation, 4 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 32 * 1024, 16 * 1024, 1000);
        navigation_enable_external_resources(
            &navigation, 2, 32 * 1024, 16 * 1024,
            2, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
        navigation_set_stream_delivery(&navigation, 512, 0, 0, 0, 0, 0);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    NavigationLoad *load = ready ? navigation_load_begin_url(
        &navigation, generation, "https://stream-retire.test/document",
        64 * 1024, 1000, 480, NULL, NULL, true) : NULL;
    NavigationLoadQuota quota = {
        .fetch = {
            .maximum_body_callbacks = 1,
            .maximum_body_bytes = 512,
            .maximum_time_us = 10000
        },
        .maximum_parser_body_bytes = 512,
        .maximum_parser_time_us = 10000
    };
    for (size_t i = 0; load != NULL && i < 256; i++) {
        if (navigation_load_pump(load, &quota) != NAVIGATION_LOAD_PENDING)
            break;
    }
    /* A sanitizer build takes many slices over this commit. */
    bool loaded = false;
    for (size_t i = 0; load != NULL && !loaded && i < 4096; i++) {
        NavigationLoadStatus status = navigation_load_status(load);
        if (status != NAVIGATION_LOAD_READY_TO_FINISH
            && status != NAVIGATION_LOAD_FINALIZING) break;
        (void) navigation_load_finish(load, &quota);
        loaded = navigation_load_status(load) == NAVIGATION_LOAD_SUCCEEDED;
    }
    LayoutReuseStats stats = {0};
    if (loaded)
        layout_reuse_cache_stats(navigation.page.layout_reuse, &stats);
    bool ok = loaded && probe.calls != 0
        && navigation.page.layout_reuse != NULL
        && stats.retired_subtrees != 0;
    /* This relayout's invalidation reads every entry's node. */
    ok = ok
        && script_runtime_evaluate_diagnostic(
               navigation.page.runtime,
               "document.body.prepend(document.createElement('i'))",
               "<stream-retire>",
               &navigation.page.script_result)
        && script_runtime_consume_relayout(navigation.page.runtime)
        && navigation_relayout(&navigation)
        && navigation_complete_layout_sync(&navigation);
    if (!ok)
        fprintf(stderr,
                "stream-retire status=%d loaded=%d previews=%zu cache=%d "
                "retired=%zu error=\"%s\" trace=\"%s\"\n",
                load == NULL ? -1 : (int) navigation_load_status(load),
                loaded, probe.calls,
                navigation.page.layout_reuse != NULL, stats.retired_subtrees,
                navigation.last_error, error);
    navigation_load_destroy(load);
    if (ready) fetch_trace_end();
    if (lexbor_installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0;
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static size_t parser_checkpoint_reason_count(
    const NavigationPerformance *performance,
    NavigationParserCheckpointTestFault fault)
{
    if (performance == NULL) return 0;
    switch (fault) {
    case NAVIGATION_TEST_PARSER_CHECKPOINT_METADATA:
        return performance->parser_checkpoint_metadata_refusals;
    case NAVIGATION_TEST_PARSER_CHECKPOINT_FINGERPRINT:
        return performance->parser_checkpoint_fingerprint_refusals;
    case NAVIGATION_TEST_PARSER_CHECKPOINT_STYLESHEET:
        return performance->parser_checkpoint_stylesheet_refusals;
    case NAVIGATION_TEST_PARSER_CHECKPOINT_MUTATION:
        return performance->parser_checkpoint_mutation_refusals;
    case NAVIGATION_TEST_PARSER_CHECKPOINT_NONE:
    case NAVIGATION_TEST_PARSER_FEED_HARD_FAILURE:
    default:
        return 0;
    }
}

static bool test_parser_checkpoint_refusals_preserve_server_dom(void)
{
    static const NavigationParserCheckpointTestFault faults[] = {
        NAVIGATION_TEST_PARSER_CHECKPOINT_METADATA,
        NAVIGATION_TEST_PARSER_CHECKPOINT_FINGERPRINT,
        NAVIGATION_TEST_PARSER_CHECKPOINT_STYLESHEET,
        NAVIGATION_TEST_PARSER_CHECKPOINT_MUTATION
    };
    bool all_ok = true;
    for (size_t fault_index = 0;
         fault_index < sizeof(faults) / sizeof(faults[0]); fault_index++) {
        Budget budget;
        budget_init(&budget, 16 * MIB);
        bool installed = budget_install_lexbor(&budget);
        BrowserSession browser = {0};
        NavigationSession navigation = {0};
        bool browser_ready = installed
            && browser_session_init(&browser, &budget, 64 * 1024);
        bool ready = browser_ready
            && navigation_init(&navigation, &budget, 2)
            && parser_checkpoint_replay_begin();
        if (ready) {
            navigation_attach_browser_session(&navigation, &browser);
            navigation_enable_scripts(&navigation, 4 * MIB, 1000);
            navigation_enable_document_scripts(
                &navigation, 4, 64 * 1024, 64 * 1024, 1000);
            navigation_set_stream_delivery(
                &navigation, 37, 0, 0, 0, 0, 0);
            navigation_test_refuse_next_parser_checkpoint(
                faults[fault_index]);
        }
        uint64_t generation = ready ? navigation_begin(&navigation) : 0;
        bool loaded = ready && navigation_load_url(
            &navigation, generation, "https://checkpoint.test/document",
            4096, 1000, 480, NULL, NULL, true);
        lxb_dom_node_t *content = loaded ? test_find_id(
            lxb_dom_interface_node(navigation.page.document.html),
            "content") : NULL;
        lxb_dom_node_t *tail = loaded ? test_find_id(
            lxb_dom_interface_node(navigation.page.document.html),
            "tail") : NULL;
        lxb_dom_node_t *body = loaded
            ? document_body_node(&navigation.page.document) : NULL;
        size_t script_ran_length = 0;
        const char *script_ran = body == NULL ? NULL : document_attribute(
            body, "data-script-ran", &script_ran_length);
        bool ok = loaded && navigation.page.loaded
            && content != NULL && tail != NULL && script_ran == NULL
            && navigation.page.runtime == NULL
            && navigation.last_error[0] == '\0'
            && navigation.performance.optional_work_sheds == 1
            && navigation.performance.parser_checkpoint_soft_refusals == 1
            && parser_checkpoint_reason_count(
                   &navigation.performance, faults[fault_index]) == 1
            && strstr(navigation.page.script_result.summary,
                      "JavaScript stopped") != NULL;
        if (!ok) {
            fprintf(stderr,
                    "parser checkpoint fault=%d ready=%d loaded=%d page=%d "
                    "content=%p tail=%p script=%.*s runtime=%p sheds=%zu "
                    "soft=%zu reason=%zu summary=\"%s\" error=\"%s\"\n",
                    (int) faults[fault_index], ready ? 1 : 0,
                    loaded ? 1 : 0, navigation.page.loaded ? 1 : 0,
                    (void *) content, (void *) tail,
                    (int) script_ran_length,
                    script_ran == NULL ? "" : script_ran,
                    (void *) navigation.page.runtime,
                    navigation.performance.optional_work_sheds,
                    navigation.performance.parser_checkpoint_soft_refusals,
                    parser_checkpoint_reason_count(
                        &navigation.performance, faults[fault_index]),
                    navigation.page.script_result.summary,
                    navigation.last_error);
        }
        if (ready) fetch_trace_end();
        if (installed) navigation_destroy(&navigation);
        if (browser_ready) browser_session_destroy(&browser);
        bool clean = budget.current == 0
            && budget_active_allocations(&budget, NULL) == 0
            && budget_categories_reconcile(&budget);
        if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
        all_ok = all_ok && ok && clean;
    }

    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 2)
        && parser_checkpoint_replay_begin();
    if (ready) {
        navigation_set_stream_delivery(&navigation, 37, 0, 0, 0, 0, 0);
        navigation_test_refuse_next_parser_checkpoint(
            NAVIGATION_TEST_PARSER_FEED_HARD_FAILURE);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool loaded = ready && navigation_load_url(
        &navigation, generation, "https://checkpoint.test/document",
        4096, 1000, 480, NULL, NULL, true);
    bool hard_ok = ready && !loaded && !navigation.page.loaded
        && navigation.performance.parser_checkpoint_soft_refusals == 0
        && strstr(navigation.last_error,
                  "HTML parser rejected staged response body") != NULL;
    if (!hard_ok) {
        fprintf(stderr,
                "hard parser checkpoint ready=%d loaded=%d page=%d soft=%zu "
                "error=\"%s\"\n",
                ready ? 1 : 0, loaded ? 1 : 0,
                navigation.page.loaded ? 1 : 0,
                navigation.performance.parser_checkpoint_soft_refusals,
                navigation.last_error);
    }
    if (ready) fetch_trace_end();
    if (installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return all_ok && hard_ok && clean;
}

/* The three parser-stage breakers keep the server page usable. Case 0:
   a script that throws (its own exception: it neither counts nor resets)
   and three that run out of memory open the consecutive-failure breaker
   at the third. Case 1: the cumulative source-work bound. Case 2: the
   stage time bound, at the first script. */
static bool test_parser_script_stage_circuit_preserves_actions(void)
{
    bool all_ok = true;
    for (size_t work_case = 0; work_case < 3u; work_case++) {
        Budget budget;
        budget_init(&budget, 16 * MIB);
        bool installed = budget_install_lexbor(&budget);
        BrowserSession browser = {0};
        NavigationSession navigation = {0};
        bool browser_ready = installed
            && browser_session_init(&browser, &budget, 64 * 1024);
        bool ready = browser_ready
            && navigation_init(&navigation, &budget, 2)
            && parser_script_circuit_replay_begin(work_case == 1u);
        if (ready) {
            navigation_attach_browser_session(&navigation, &browser);
            navigation_enable_scripts(&navigation, 4 * MIB, 1000);
            navigation_enable_document_scripts(
                &navigation, 8, work_case == 1u ? 512u : 64 * 1024u,
                work_case == 1u ? 512u : 64 * 1024u, 1000);
            navigation_set_stream_delivery(
                &navigation, 43, 0, 0, 0, 0, 0);
        }
        uint64_t generation = ready ? navigation_begin(&navigation) : 0;
        const char *url = work_case == 1u
            ? "https://script-work-circuit.test/document"
            : "https://script-circuit.test/document";
        if (work_case == 1u) {
            navigation_test_set_parser_script_stage_work_limit(256u);
        } else if (work_case == 2u) {
            /* The whole parser-stage allowance (20 s). */
            navigation_test_set_parser_script_stage_elapsed_us(20000000u);
        }
        bool loaded = ready && navigation_load_url(
            &navigation, generation, url, 4096, 1000, 480,
            NULL, NULL, true);
        FetchTraceReplayStats replay_stats = {0};
        bool replay_stats_ready = ready
            && fetch_trace_replay_stats(&replay_stats);
        navigation_test_set_parser_script_stage_work_limit(0u);
        navigation_test_set_parser_script_stage_elapsed_us(0u);
        lxb_dom_node_t *root = loaded
            ? lxb_dom_interface_node(navigation.page.document.html) : NULL;
        lxb_dom_node_t *body = loaded
            ? document_body_node(&navigation.page.document) : NULL;
        lxb_dom_node_t *link = root == NULL
            ? NULL : test_find_id(root, "useful-link");
        lxb_dom_node_t *form = root == NULL
            ? NULL : test_find_id(root, "usable-form");
        size_t first_length = 0, second_length = 0, later_length = 0;
        const char *first = body == NULL ? NULL : document_attribute(
            body, work_case == 1u ? "data-first-ran" : "data-fourth-ran",
            &first_length);
        const char *second = body == NULL || work_case != 1u ? NULL
            : document_attribute(body, "data-second-ran", &second_length);
        const char *later = body == NULL ? NULL : document_attribute(
            body, work_case == 1u ? "data-third-ran" : "data-fifth-ran",
            &later_length);
        bool execution_state = work_case == 1u
            ? first != NULL && first_length == 3u
                /* The second script would cross the cumulative source cap,
                   so it is refused before compilation rather than allowing
                   one whole-file overshoot. */
                && second == NULL && second_length == 0u
                && later == NULL && navigation.script_failed == 0u
            : first == NULL && later == NULL
                && navigation.script_failed >= (work_case == 0u ? 3u : 1u);
        const char *expected_summary = work_case == 0u
            ? "repeated failures" : work_case == 1u
                ? "bounded parser work" : "parser time limit";
        bool ok = loaded && navigation.page.loaded
            && link != NULL && form != NULL
            && navigation.page.layout.link_count != 0u
            && navigation.page.layout.control_count != 0u
            && execution_state
            && navigation.page.runtime == NULL
            && navigation.page.script_degradation_observed
            && navigation.script_skipped_pressure != 0u
            && navigation.last_error[0] == '\0'
            && navigation.performance.optional_work_sheds == 1u
            && navigation.performance.parser_checkpoint_soft_refusals == 1u
            && navigation.performance.parser_checkpoint_script_refusals == 1u
            && navigation.performance.parser_script_stage_breakers == 1u
            && navigation.performance.parser_script_stage_work != 0u
            && navigation.performance.parser_script_stage_skipped != 0u
            /* The external script after the third failure has no replay
               record.  A mere soft failure could otherwise hide an
               accidental fetch, so pin the request ledger as well. */
            && (work_case != 0u
                || (replay_stats_ready
                    && replay_stats.request_count == 1u
                    && replay_stats.matched_request_count == 1u
                    && replay_stats.unmatched_request_count == 0u))
            && (work_case == 0u
                    ? navigation.performance
                          .parser_script_stage_failure_breakers == 1u
                        && navigation.performance
                               .parser_script_stage_work_breakers == 0u
                        && navigation.performance
                               .parser_script_author_exceptions == 1u
                        && navigation.script_failed == 4u
                        && strstr(navigation.page.script_result.error,
                                  "first expected failure") != NULL
                    : work_case == 1u
                        ? navigation.performance
                          .parser_script_stage_failure_breakers == 0u
                        && navigation.performance
                               .parser_script_stage_work_breakers == 1u
                        : navigation.performance
                              .parser_script_stage_time_breakers == 1u
                            && strstr(navigation.page.script_result.error,
                                      "first expected failure") != NULL)
            && strstr(navigation.page.script_result.summary,
                      "Limited page:") != NULL
            && strstr(navigation.page.script_result.summary,
                      expected_summary) != NULL;
        if (!ok) {
            fprintf(stderr,
                    "parser script circuit work=%zu ready=%d loaded=%d "
                    "page=%d link=%p form=%p links=%zu controls=%zu "
                    "first=%.*s second=%.*s later=%.*s failed=%zu "
                    "skipped=%zu runtime=%p degraded=%d sheds=%zu soft=%zu "
                    "script-refusals=%zu stage=%zu/%zu/%zu reasons=%zu/%zu/%zu "
                    "summary=\"%s\" script-error=\"%s\" error=\"%s\"\n",
                    work_case, ready ? 1 : 0, loaded ? 1 : 0,
                    navigation.page.loaded ? 1 : 0, (void *) link,
                    (void *) form, navigation.page.layout.link_count,
                    navigation.page.layout.control_count,
                    (int) first_length, first == NULL ? "" : first,
                    (int) second_length, second == NULL ? "" : second,
                    (int) later_length, later == NULL ? "" : later,
                    navigation.script_failed,
                    navigation.script_skipped_pressure,
                    (void *) navigation.page.runtime,
                    navigation.page.script_degradation_observed ? 1 : 0,
                    navigation.performance.optional_work_sheds,
                    navigation.performance.parser_checkpoint_soft_refusals,
                    navigation.performance.parser_checkpoint_script_refusals,
                    navigation.performance.parser_script_stage_work,
                    navigation.performance.parser_script_stage_skipped,
                    navigation.performance.parser_script_stage_breakers,
                    navigation.performance
                        .parser_script_stage_failure_breakers,
                    navigation.performance.parser_script_stage_time_breakers,
                    navigation.performance.parser_script_stage_work_breakers,
                    navigation.page.script_result.summary,
                    navigation.page.script_result.error,
                    navigation.last_error);
        }
        if (ready) fetch_trace_end();
        if (installed) navigation_destroy(&navigation);
        if (browser_ready) browser_session_destroy(&browser);
        bool clean = budget.current == 0
            && budget_active_allocations(&budget, NULL) == 0
            && budget_categories_reconcile(&budget);
        if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
        all_ok = all_ok && ok && clean;
    }

    /* CSP/policy refusals remain ordinary failed-script diagnostics, but
       author policy is not an execution failure. Three refused scripts must
       therefore leave the realm alive for a later nonce-authorized script. */
    {
        Budget budget;
        budget_init(&budget, 16 * MIB);
        bool installed = budget_install_lexbor(&budget);
        BrowserSession browser = {0};
        NavigationSession navigation = {0};
        bool browser_ready = installed
            && browser_session_init(&browser, &budget, 64 * 1024);
        bool ready = browser_ready
            && navigation_init(&navigation, &budget, 2)
            && parser_script_policy_refusal_replay_begin();
        if (ready) {
            navigation_attach_browser_session(&navigation, &browser);
            navigation_enable_scripts(&navigation, 4 * MIB, 1000);
            navigation_enable_document_scripts(
                &navigation, 8, 64 * 1024u, 64 * 1024u, 1000);
            navigation_set_stream_delivery(
                &navigation, 43, 0, 0, 0, 0, 0);
        }
        uint64_t generation = ready ? navigation_begin(&navigation) : 0;
        bool loaded = ready && navigation_load_url(
            &navigation, generation,
            "https://script-policy-refusal.test/document",
            4096, 1000, 480, NULL, NULL, true);
        lxb_dom_node_t *root = loaded
            ? lxb_dom_interface_node(navigation.page.document.html) : NULL;
        lxb_dom_node_t *body = loaded
            ? document_body_node(&navigation.page.document) : NULL;
        size_t allowed_length = 0, blocked_length = 0;
        const char *allowed = body == NULL ? NULL : document_attribute(
            body, "data-allowed-ran", &allowed_length);
        const char *blocked = body == NULL ? NULL : document_attribute(
            body, "data-blocked-one", &blocked_length);
        FetchTraceReplayStats replay_stats = {0};
        bool replay_stats_ready = ready
            && fetch_trace_replay_stats(&replay_stats);
        bool policy_ok = loaded && navigation.page.loaded
            && root != NULL && test_find_id(root, "useful-link") != NULL
            && allowed != NULL && allowed_length == 3u
            && blocked == NULL && blocked_length == 0u
            && navigation.script_failed >= 3u
            && navigation.page.runtime != NULL
            && navigation.page.script_degradation_observed
            && navigation.performance.parser_script_stage_breakers == 0u
            && navigation.performance
                   .parser_script_stage_failure_breakers == 0u
            && navigation.performance.optional_work_sheds == 0u
            && navigation.last_error[0] == '\0'
            && replay_stats_ready && replay_stats.request_count == 1u
            && replay_stats.matched_request_count == 1u
            && replay_stats.unmatched_request_count == 0u;
        if (!policy_ok) {
            fprintf(stderr,
                    "parser policy attribution ready=%d loaded=%d page=%d "
                    "allowed=%.*s blocked=%.*s failed=%zu runtime=%p "
                    "degraded=%d breaker=%zu/%zu sheds=%zu "
                    "requests=%zu/%zu/%zu error=\"%s\"\n",
                    ready ? 1 : 0, loaded ? 1 : 0,
                    navigation.page.loaded ? 1 : 0,
                    (int) allowed_length, allowed == NULL ? "" : allowed,
                    (int) blocked_length, blocked == NULL ? "" : blocked,
                    navigation.script_failed, (void *) navigation.page.runtime,
                    navigation.page.script_degradation_observed ? 1 : 0,
                    navigation.performance.parser_script_stage_breakers,
                    navigation.performance
                        .parser_script_stage_failure_breakers,
                    navigation.performance.optional_work_sheds,
                    replay_stats.request_count,
                    replay_stats.matched_request_count,
                    replay_stats.unmatched_request_count,
                    navigation.last_error);
        }
        if (ready) fetch_trace_end();
        if (installed) navigation_destroy(&navigation);
        if (browser_ready) browser_session_destroy(&browser);
        bool clean = budget.current == 0
            && budget_active_allocations(&budget, NULL) == 0
            && budget_categories_reconcile(&budget);
        if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
        all_ok = all_ok && policy_ok && clean;
    }

    /* Response-stage integrity mismatches are policy refusals too. They may
       diagnose each element as failed, but must not consume the consecutive
       author-execution failure budget and suppress a later valid script. */
    {
        Budget budget;
        budget_init(&budget, 16 * MIB);
        bool installed = budget_install_lexbor(&budget);
        BrowserSession browser = {0};
        NavigationSession navigation = {0};
        bool browser_ready = installed
            && browser_session_init(&browser, &budget, 64 * 1024);
        bool ready = browser_ready
            && navigation_init(&navigation, &budget, 2)
            && parser_script_sri_refusal_replay_begin();
        if (ready) {
            navigation_attach_browser_session(&navigation, &browser);
            navigation_enable_scripts(&navigation, 4 * MIB, 1000);
            navigation_enable_document_scripts(
                &navigation, 8, 64 * 1024u, 64 * 1024u, 1000);
            navigation_set_stream_delivery(
                &navigation, 43, 0, 0, 0, 0, 0);
        }
        uint64_t generation = ready ? navigation_begin(&navigation) : 0;
        bool loaded = ready && navigation_load_url(
            &navigation, generation,
            "https://script-sri-refusal.test/document",
            4096, 1000, 480, NULL, NULL, true);
        FetchTraceReplayStats replay_stats = {0};
        bool replay_stats_ready = ready
            && fetch_trace_replay_stats(&replay_stats);
        bool policy_ok = loaded && navigation.page.loaded
            && strcmp(navigation.page.script_result.summary,
                      "SCRIPT-PRELOAD-OK") == 0
            && navigation.script_failed >= 3u
            && navigation.script_loaded == 1u
            && navigation.page.runtime != NULL
            && navigation.page.script_degradation_observed
            && navigation.performance.parser_script_stage_breakers == 0u
            && navigation.performance
                   .parser_script_stage_failure_breakers == 0u
            && navigation.performance.optional_work_sheds == 0u
            && navigation.last_error[0] == '\0'
            && replay_stats_ready && replay_stats.request_count == 5u
            && replay_stats.matched_request_count == 5u
            && replay_stats.unmatched_request_count == 0u;
        if (!policy_ok) {
            fprintf(stderr,
                    "parser SRI attribution ready=%d loaded=%d page=%d "
                    "summary=\"%s\" loaded-scripts=%zu failed=%zu runtime=%p "
                    "degraded=%d breaker=%zu/%zu sheds=%zu "
                    "requests=%zu/%zu/%zu error=\"%s\"\n",
                    ready ? 1 : 0, loaded ? 1 : 0,
                    navigation.page.loaded ? 1 : 0,
                    navigation.page.script_result.summary,
                    navigation.script_loaded, navigation.script_failed,
                    (void *) navigation.page.runtime,
                    navigation.page.script_degradation_observed ? 1 : 0,
                    navigation.performance.parser_script_stage_breakers,
                    navigation.performance
                        .parser_script_stage_failure_breakers,
                    navigation.performance.optional_work_sheds,
                    replay_stats.request_count,
                    replay_stats.matched_request_count,
                    replay_stats.unmatched_request_count,
                    navigation.last_error);
        }
        if (ready) fetch_trace_end();
        if (installed) navigation_destroy(&navigation);
        if (browser_ready) browser_session_destroy(&browser);
        bool clean = budget.current == 0
            && budget_active_allocations(&budget, NULL) == 0
            && budget_categories_reconcile(&budget);
        if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
        all_ok = all_ok && policy_ok && clean;
    }

    /* An external body which is larger than the caller's narrowed remaining
       parser-work allowance is a typed exhaustion, whether it arrives from a
       raw-scanner preload/cache or directly from replay transport. It opens
       the work circuit before the following inline script can run. */
    {
        Budget budget;
        budget_init(&budget, 16 * MIB);
        bool installed = budget_install_lexbor(&budget);
        BrowserSession browser = {0};
        NavigationSession navigation = {0};
        bool browser_ready = installed
            && browser_session_init(&browser, &budget, 64 * 1024);
        bool ready = browser_ready
            && navigation_init(&navigation, &budget, 2)
            && parser_script_work_external_replay_begin();
        if (ready) {
            navigation_attach_browser_session(&navigation, &browser);
            navigation_enable_scripts(&navigation, 4 * MIB, 1000);
            navigation_enable_document_scripts(
                &navigation, 8, 512u, 512u, 1000);
            navigation_set_stream_delivery(
                &navigation, 43, 0, 0, 0, 0, 0);
        }
        uint64_t generation = ready ? navigation_begin(&navigation) : 0;
        navigation_test_set_parser_script_stage_work_limit(180u);
        bool loaded = ready && navigation_load_url(
            &navigation, generation,
            "https://script-work-external.test/document",
            4096, 1000, 480, NULL, NULL, true);
        navigation_test_set_parser_script_stage_work_limit(0u);
        lxb_dom_node_t *root = loaded
            ? lxb_dom_interface_node(navigation.page.document.html) : NULL;
        lxb_dom_node_t *body = loaded
            ? document_body_node(&navigation.page.document) : NULL;
        size_t first_length = 0, external_length = 0, tail_length = 0;
        const char *first = body == NULL ? NULL : document_attribute(
            body, "data-first-ran", &first_length);
        const char *external = body == NULL ? NULL : document_attribute(
            body, "data-external-ran", &external_length);
        const char *tail = body == NULL ? NULL : document_attribute(
            body, "data-tail-ran", &tail_length);
        FetchTraceReplayStats replay_stats = {0};
        bool replay_stats_ready = ready
            && fetch_trace_replay_stats(&replay_stats);
        bool work_ok = loaded && navigation.page.loaded
            && root != NULL && test_find_id(root, "useful-link") != NULL
            && first != NULL && first_length == 3u
            && external == NULL && external_length == 0u
            && tail == NULL && tail_length == 0u
            && navigation.page.runtime == NULL
            && navigation.page.script_degradation_observed
            && navigation.script_skipped_quota != 0u
            && navigation.performance.parser_script_stage_work == 135u
            && navigation.performance.parser_script_stage_breakers == 1u
            && navigation.performance.parser_script_stage_work_breakers == 1u
            && navigation.performance
                   .parser_script_stage_failure_breakers == 0u
            && navigation.performance.optional_work_sheds == 1u
            && navigation.last_error[0] == '\0'
            && strstr(navigation.page.script_result.summary,
                      "bounded parser work") != NULL
            && replay_stats_ready && replay_stats.request_count == 2u
            && replay_stats.matched_request_count == 2u
            && replay_stats.unmatched_request_count == 0u;
        if (!work_ok) {
            fprintf(stderr,
                    "parser external work ready=%d loaded=%d page=%d "
                    "first=%.*s external=%.*s tail=%.*s runtime=%p "
                    "degraded=%d skipped=%zu work=%zu breaker=%zu/%zu/%zu "
                    "sheds=%zu requests=%zu/%zu/%zu summary=\"%s\" "
                    "error=\"%s\"\n",
                    ready ? 1 : 0, loaded ? 1 : 0,
                    navigation.page.loaded ? 1 : 0,
                    (int) first_length, first == NULL ? "" : first,
                    (int) external_length,
                    external == NULL ? "" : external,
                    (int) tail_length, tail == NULL ? "" : tail,
                    (void *) navigation.page.runtime,
                    navigation.page.script_degradation_observed ? 1 : 0,
                    navigation.script_skipped_quota,
                    navigation.performance.parser_script_stage_work,
                    navigation.performance.parser_script_stage_breakers,
                    navigation.performance.parser_script_stage_work_breakers,
                    navigation.performance
                        .parser_script_stage_failure_breakers,
                    navigation.performance.optional_work_sheds,
                    replay_stats.request_count,
                    replay_stats.matched_request_count,
                    replay_stats.unmatched_request_count,
                    navigation.page.script_result.summary,
                    navigation.last_error);
        }
        if (ready) fetch_trace_end();
        if (installed) navigation_destroy(&navigation);
        if (browser_ready) browser_session_destroy(&browser);
        bool clean = budget.current == 0
            && budget_active_allocations(&budget, NULL) == 0
            && budget_categories_reconcile(&budget);
        if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
        all_ok = all_ok && work_ok && clean;
    }

    /* A response which exceeds the ordinary per-file ceiling skips that
       element only. It is not evidence that the navigation-wide parser-work
       budget is exhausted, so a later small script must still execute. */
    {
        Budget budget;
        budget_init(&budget, 16 * MIB);
        bool installed = budget_install_lexbor(&budget);
        BrowserSession browser = {0};
        NavigationSession navigation = {0};
        bool browser_ready = installed
            && browser_session_init(&browser, &budget, 64 * 1024);
        bool ready = browser_ready
            && navigation_init(&navigation, &budget, 2)
            && parser_script_file_overflow_replay_begin();
        if (ready) {
            navigation_attach_browser_session(&navigation, &browser);
            navigation_enable_scripts(&navigation, 4 * MIB, 1000);
            navigation_enable_document_scripts(
                &navigation, 8, 512u, 64u, 1000);
            navigation_set_stream_delivery(
                &navigation, 43, 0, 0, 0, 0, 0);
        }
        uint64_t generation = ready ? navigation_begin(&navigation) : 0;
        /* Equality is deliberately not cumulative narrowing: the first body
           exceeds the ordinary 64-byte file cap, while the following inline
           script still fits in the untouched 64-byte stage allowance. */
        navigation_test_set_parser_script_stage_work_limit(64u);
        bool loaded = ready && navigation_load_url(
            &navigation, generation,
            "https://script-file-overflow.test/document",
            4096, 1000, 480, NULL, NULL, true);
        navigation_test_set_parser_script_stage_work_limit(0u);
        lxb_dom_node_t *body = loaded
            ? document_body_node(&navigation.page.document) : NULL;
        size_t large_length = 0, small_length = 0;
        const char *large = body == NULL ? NULL : document_attribute(
            body, "data-large-ran", &large_length);
        const char *small = body == NULL ? NULL : document_attribute(
            body, "data-small-ran", &small_length);
        FetchTraceReplayStats replay_stats = {0};
        bool replay_stats_ready = ready
            && fetch_trace_replay_stats(&replay_stats);
        bool overflow_ok = loaded && navigation.page.loaded
            && large == NULL && large_length == 0u
            && small != NULL && small_length == 3u
            && navigation.page.runtime != NULL
            && navigation.script_skipped_quota != 0u
            && navigation.performance.parser_script_stage_breakers == 0u
            && navigation.performance.parser_script_stage_work_breakers == 0u
            && navigation.performance.optional_work_sheds == 0u
            && navigation.last_error[0] == '\0'
            && replay_stats_ready && replay_stats.request_count == 2u
            && replay_stats.matched_request_count == 2u
            && replay_stats.unmatched_request_count == 0u;
        if (!overflow_ok) {
            fprintf(stderr,
                    "parser file overflow ready=%d loaded=%d page=%d "
                    "large=%.*s small=%.*s runtime=%p skipped=%zu "
                    "breaker=%zu/%zu sheds=%zu requests=%zu/%zu/%zu "
                    "summary=\"%s\" error=\"%s\"\n",
                    ready ? 1 : 0, loaded ? 1 : 0,
                    navigation.page.loaded ? 1 : 0,
                    (int) large_length, large == NULL ? "" : large,
                    (int) small_length, small == NULL ? "" : small,
                    (void *) navigation.page.runtime,
                    navigation.script_skipped_quota,
                    navigation.performance.parser_script_stage_breakers,
                    navigation.performance.parser_script_stage_work_breakers,
                    navigation.performance.optional_work_sheds,
                    replay_stats.request_count,
                    replay_stats.matched_request_count,
                    replay_stats.unmatched_request_count,
                    navigation.page.script_result.summary,
                    navigation.last_error);
        }
        if (ready) fetch_trace_end();
        if (installed) navigation_destroy(&navigation);
        if (browser_ready) browser_session_destroy(&browser);
        bool clean = budget.current == 0
            && budget_active_allocations(&budget, NULL) == 0
            && budget_categories_reconcile(&budget);
        if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
        all_ok = all_ok && overflow_ok && clean;
    }

    /* A normal external-script failure near the cumulative work ceiling is
       not evidence that the response itself exhausted that ceiling. The
       missing replay record makes the request fail deterministically; the
       page may still shed optional scripting, but it must not report a work
       breaker or charge bytes it never retained. */
    {
        Budget budget;
        budget_init(&budget, 16 * MIB);
        bool installed = budget_install_lexbor(&budget);
        BrowserSession browser = {0};
        NavigationSession navigation = {0};
        bool browser_ready = installed
            && browser_session_init(&browser, &budget, 64 * 1024);
        bool ready = browser_ready
            && navigation_init(&navigation, &budget, 2)
            && parser_script_work_failure_replay_begin();
        if (ready) {
            navigation_attach_browser_session(&navigation, &browser);
            navigation_enable_scripts(&navigation, 4 * MIB, 1000);
            navigation_enable_document_scripts(
                &navigation, 8, 512u, 512u, 1000);
            navigation_set_stream_delivery(
                &navigation, 43, 0, 0, 0, 0, 0);
        }
        uint64_t generation = ready ? navigation_begin(&navigation) : 0;
        navigation_test_set_parser_script_stage_work_limit(180u);
        bool loaded = ready && navigation_load_url(
            &navigation, generation,
            "https://script-work-failure.test/document",
            4096, 1000, 480, NULL, NULL, true);
        navigation_test_set_parser_script_stage_work_limit(0u);
        lxb_dom_node_t *root = loaded
            ? lxb_dom_interface_node(navigation.page.document.html) : NULL;
        lxb_dom_node_t *body = loaded
            ? document_body_node(&navigation.page.document) : NULL;
        size_t first_length = 0;
        const char *first = body == NULL ? NULL : document_attribute(
            body, "data-first-ran", &first_length);
        FetchTraceReplayStats replay_stats = {0};
        bool replay_stats_ready = ready
            && fetch_trace_replay_stats(&replay_stats);
        bool attributed = loaded && navigation.page.loaded
            && root != NULL && test_find_id(root, "useful-link") != NULL
            && first != NULL && first_length == 3u
            && navigation.performance.parser_script_stage_work == 135u
            && navigation.performance.parser_script_stage_breakers == 0u
            && navigation.performance.parser_script_stage_work_breakers == 0u
            && navigation.performance.optional_work_sheds == 0u
            && navigation.last_error[0] == '\0'
            && replay_stats_ready && replay_stats.request_count == 2u
            && replay_stats.matched_request_count == 1u
            && replay_stats.unmatched_request_count == 1u;
        if (!attributed) {
            fprintf(stderr,
                    "parser work attribution ready=%d loaded=%d first=%.*s "
                    "work=%zu breaker=%zu/%zu sheds=%zu requests=%zu/%zu/%zu "
                    "error=\"%s\"\n",
                    ready ? 1 : 0, loaded ? 1 : 0,
                    (int) first_length, first == NULL ? "" : first,
                    navigation.performance.parser_script_stage_work,
                    navigation.performance.parser_script_stage_breakers,
                    navigation.performance.parser_script_stage_work_breakers,
                    navigation.performance.optional_work_sheds,
                    replay_stats.request_count,
                    replay_stats.matched_request_count,
                    replay_stats.unmatched_request_count,
                    navigation.last_error);
        }
        if (ready) fetch_trace_end();
        if (installed) navigation_destroy(&navigation);
        if (browser_ready) browser_session_destroy(&browser);
        bool clean = budget.current == 0
            && budget_active_allocations(&budget, NULL) == 0
            && budget_categories_reconcile(&budget);
        if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
        all_ok = all_ok && attributed && clean;
    }

    /* A healthy, small parser hydration remains live and receives the same
       lifecycle treatment as before the cumulative breaker. */
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    BrowserSession browser = {0};
    NavigationSession navigation = {0};
    bool browser_ready = installed
        && browser_session_init(&browser, &budget, 64 * 1024);
    bool ready = browser_ready && navigation_init(&navigation, &budget, 2)
        && parser_checkpoint_replay_begin();
    if (ready) {
        navigation_attach_browser_session(&navigation, &browser);
        navigation_enable_scripts(&navigation, 4 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 64 * 1024u, 64 * 1024u, 1000);
        navigation_set_stream_delivery(&navigation, 37, 0, 0, 0, 0, 0);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    /* The fixture's one 97-byte script sits one byte below this deterministic
       bound, pinning that exhaustion is cumulative rather than anticipatory. */
    navigation_test_set_parser_script_stage_work_limit(98u);
    bool loaded = ready && navigation_load_url(
        &navigation, generation, "https://checkpoint.test/document",
        4096, 1000, 480, NULL, NULL, true);
    navigation_test_set_parser_script_stage_work_limit(0u);
    lxb_dom_node_t *body = loaded
        ? document_body_node(&navigation.page.document) : NULL;
    size_t ran_length = 0;
    const char *ran = body == NULL ? NULL : document_attribute(
        body, "data-script-ran", &ran_length);
    bool healthy = loaded && navigation.page.loaded && ran != NULL
        && ran_length == 3u && navigation.page.runtime != NULL
        && !navigation.page.script_degradation_observed
        && navigation.performance.optional_work_sheds == 0u
        && navigation.performance.parser_checkpoint_soft_refusals == 0u
        && navigation.performance.parser_script_stage_work == 97u
        && navigation.performance.blocking_script_sample_count == 1u
        && navigation.performance.blocking_script_samples[0].host_callback_us
               != 0u
        && navigation.performance.parser_script_stage_us
               == navigation.performance.parser_script_execute_us
        && navigation.performance.parser_script_stage_breakers == 0u
        && strcmp(navigation.page.script_result.summary,
                  "checkpoint-script-ran") == 0;
    if (!healthy) {
        fprintf(stderr,
                "healthy parser hydration ready=%d loaded=%d page=%d "
                "ran=%.*s runtime=%p degraded=%d sheds=%zu soft=%zu "
                "stage-us=%llu execute-us=%llu callbacks=%zu/%llu "
                "summary=\"%s\" error=\"%s\"\n",
                ready ? 1 : 0, loaded ? 1 : 0,
                navigation.page.loaded ? 1 : 0,
                (int) ran_length, ran == NULL ? "" : ran,
                (void *) navigation.page.runtime,
                navigation.page.script_degradation_observed ? 1 : 0,
                navigation.performance.optional_work_sheds,
                navigation.performance.parser_checkpoint_soft_refusals,
                (unsigned long long)
                    navigation.performance.parser_script_stage_us,
                (unsigned long long)
                    navigation.performance.parser_script_execute_us,
                navigation.performance.blocking_script_sample_count,
                (unsigned long long)
                    navigation.performance.blocking_script_samples[0]
                        .host_callback_us,
                navigation.page.script_result.summary,
                navigation.last_error);
    }
    if (ready) fetch_trace_end();
    if (installed) navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return all_ok && healthy && clean;
}

static bool test_parser_transport_failures_do_not_retire_realm(void)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    BrowserSession browser = {0};
    NavigationSession navigation = {0};
    bool browser_ready = installed
        && browser_session_init(&browser, &budget, 64 * 1024);
    bool ready = browser_ready
        && navigation_init(&navigation, &budget, 2)
        && parser_script_transport_failures_replay_begin();
    if (ready) {
        navigation_attach_browser_session(&navigation, &browser);
        navigation_enable_scripts(&navigation, 4 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 8, 64 * 1024u, 64 * 1024u, 1000);
        navigation_set_stream_delivery(
            &navigation, 37, 0, 0, 0, 0, 0);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool loaded = ready && navigation_load_url(
        &navigation, generation,
        "https://script-transport-failures.test/document",
        4096, 1000, 480, NULL, NULL, true);
    bool ok = loaded && navigation.page.loaded
        && strcmp(navigation.page.script_result.summary,
                  "SCRIPT-PRELOAD-OK") == 0
        && navigation.page.runtime != NULL
        && navigation.performance.parser_script_stage_breakers == 0u
        && navigation.performance.parser_script_stage_failure_breakers == 0u
        && navigation.last_error[0] == '\0';
    if (!ok) {
        fprintf(stderr,
                "transport failures ready=%d loaded=%d page=%d evaluated=%zu "
                "runtime=%p failed=%zu breakers=%zu/%zu summary=\"%s\" "
                "error=\"%s\"\n",
                ready ? 1 : 0, loaded ? 1 : 0,
                navigation.page.loaded ? 1 : 0,
                navigation.page.script_result.scripts_evaluated,
                (void *) navigation.page.runtime, navigation.script_failed,
                navigation.performance.parser_script_stage_breakers,
                navigation.performance.parser_script_stage_failure_breakers,
                navigation.page.script_result.summary,
                navigation.last_error);
    }
    if (ready) fetch_trace_end();
    if (installed) navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

/* The parser-script stage limit and the script watchdog are wall-clock
   deadlines. The mutation-checkpoint test below checks that the stage limit,
   not the watchdog or the DOM-mutation bound, ends a hostile observer; on a
   loaded host a preempted parser met a spent stage on another path (the
   loop was stopped as "bounded DOM mutation work" with no stage breaker at
   245 ms of a 250 ms stage). It runs on a counting clock instead: every
   read of the platform monotonic clock advances it 100 us, so each
   deadline is a count of the engine's own clock reads and the outcome
   depends only on the code. */
static bool run_on_counting_clock(bool (*test)(void))
{
    TestCountingClock clock = {
        .now_ns = UINT64_C(1000000000), .step_ns = UINT64_C(100000)
    };
    TilefinchPlatformServices services = {
        .context = &clock, .monotonic_time_ns = test_counting_clock_ns
    };
    tilefinch_platform_set_services(&services);
    bool passed = test();
    tilefinch_platform_set_services(NULL);
    return passed;
}

static bool test_parser_script_stage_watchdog_and_failure_reset(void)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    BrowserSession browser = {0};
    NavigationSession navigation = {0};
    bool browser_ready = installed
        && browser_session_init(&browser, &budget, 64 * 1024);
    bool ready = browser_ready
        && navigation_init(&navigation, &budget, 2)
        && parser_script_time_circuit_replay_begin();
    if (ready) {
        navigation_attach_browser_session(&navigation, &browser);
        navigation_enable_scripts(&navigation, 4 * MIB, 1500);
        navigation_enable_document_scripts(
            &navigation, 8, 64 * 1024u, 64 * 1024u, 1500);
        navigation_set_stream_delivery(
            &navigation, 43, 0, 0, 0, 0, 0);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    navigation_test_set_parser_script_stage_time_limit_us(25000u);
    /* The watchdog stops the first hostile script near the deadline, but the
       measured callback can land a few microseconds below it on a fast host.
       Attribute the configured stage slice deterministically so that the
       breaker opens on that script rather than after a later script runs. */
    navigation_test_set_parser_script_stage_elapsed_us(25000u);
    uint64_t started_us = tilefinch_platform_monotonic_time_us();
    bool loaded = ready && navigation_load_url(
        &navigation, generation,
        "https://script-time-circuit.test/document",
        4096, 1500, 480, NULL, NULL, true);
    uint64_t finished_us = tilefinch_platform_monotonic_time_us();
    navigation_test_set_parser_script_stage_time_limit_us(0u);
    navigation_test_set_parser_script_stage_elapsed_us(0u);
    uint64_t wall_us = finished_us >= started_us
        ? finished_us - started_us : UINT64_MAX;
    lxb_dom_node_t *root = loaded
        ? lxb_dom_interface_node(navigation.page.document.html) : NULL;
    lxb_dom_node_t *body = loaded
        ? document_body_node(&navigation.page.document) : NULL;
    size_t later_length = 0;
    const char *later = body == NULL ? NULL : document_attribute(
        body, "data-tail-ran", &later_length);
    bool watchdog_ok = loaded && navigation.page.loaded
        && root != NULL && test_find_id(root, "useful-link") != NULL
        && later == NULL && later_length == 0u
        && navigation.page.runtime == NULL
        && navigation.page.script_degradation_observed
        && navigation.performance.parser_script_stage_time_breakers == 1u
        && navigation.performance.parser_script_stage_breakers == 1u
        && navigation.performance.parser_script_stage_skipped != 0u
        && navigation.last_error[0] == '\0'
        /* A broken cumulative cap waits for the configured 1.5-second
           per-script watchdog. Leave ample sanitizer/CI variance while
           proving that path cannot be reached. */
        && wall_us < UINT64_C(750000);
    if (!watchdog_ok) {
        fprintf(stderr,
                "parser watchdog ready=%d loaded=%d page=%d wall=%llu "
                "stage-us=%llu breakers=%zu/%zu skipped=%zu later=%.*s "
                "runtime=%p summary=\"%s\" error=\"%s\"\n",
                ready ? 1 : 0, loaded ? 1 : 0,
                navigation.page.loaded ? 1 : 0,
                (unsigned long long) wall_us,
                (unsigned long long)
                    navigation.performance.parser_script_stage_us,
                navigation.performance.parser_script_stage_breakers,
                navigation.performance.parser_script_stage_time_breakers,
                navigation.performance.parser_script_stage_skipped,
                (int) later_length, later == NULL ? "" : later,
                (void *) navigation.page.runtime,
                navigation.page.script_result.summary,
                navigation.last_error);
    }
    if (ready) fetch_trace_end();
    if (installed) navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;

    /* A raw-scanner preload is settled before the ordinary script fetch.
       Transport wait is not author evaluation time and must not consume the
       parser execution breaker; the following healthy script still runs. */
    budget_init(&budget, 16 * MIB);
    installed = budget_install_lexbor(&budget);
    memset(&browser, 0, sizeof(browser));
    memset(&navigation, 0, sizeof(navigation));
    browser_ready = installed
        && browser_session_init(&browser, &budget, 64 * 1024);
    ready = browser_ready && navigation_init(&navigation, &budget, 2)
        && parser_script_preload_time_replay_begin();
    if (ready) {
        navigation_attach_browser_session(&navigation, &browser);
        navigation_enable_scripts(&navigation, 4 * MIB, 1500);
        navigation_enable_document_scripts(
            &navigation, 8, 64 * 1024u, 64 * 1024u, 1500);
        navigation_set_stream_delivery(
            &navigation, 43, 0, 0, 0, 0, 0);
    }
    generation = ready ? navigation_begin(&navigation) : 0;
    /* 250 ms, as in the mutation-deadline test: under load the healthy
       later script alone could outlast a 25 ms stage and open the breaker
       this test says transport waits must not open. */
    navigation_test_set_parser_script_stage_time_limit_us(250000u);
    started_us = tilefinch_platform_monotonic_time_us();
    loaded = ready && navigation_load_url(
        &navigation, generation,
        "https://script-preload-time.test/document",
        4096, 1500, 480, NULL, NULL, true);
    finished_us = tilefinch_platform_monotonic_time_us();
    navigation_test_set_parser_script_stage_time_limit_us(0u);
    wall_us = finished_us >= started_us
        ? finished_us - started_us : UINT64_MAX;
    root = loaded
        ? lxb_dom_interface_node(navigation.page.document.html) : NULL;
    body = loaded ? document_body_node(&navigation.page.document) : NULL;
    later_length = 0;
    later = body == NULL ? NULL : document_attribute(
        body, "data-later-ran", &later_length);
    bool preload_ok = loaded && navigation.page.loaded
        && root != NULL && test_find_id(root, "useful-link") != NULL
        && later != NULL && later_length == 3u
        && navigation.page.runtime != NULL
        && navigation.performance.parser_script_stage_time_breakers == 0u
        && navigation.performance.parser_script_stage_breakers == 0u
        && navigation.preloads_deferred != 0u
        && navigation.last_error[0] == '\0'
        /* A preload wait that ignored the stage deadline would sit out the
           1.5-second script fetch timeout, so it cannot finish sooner. The
           healthy path pumps the replayed transport until the stage
           deadline; with the old 25 ms stage it took about 90 ms alone and
           over 800 ms under a 32-way parallel run, which the old 750 ms
           bound mistook for that regression. */
        && wall_us < UINT64_C(1500000);
    if (!preload_ok) {
        fprintf(stderr,
                "parser preload watchdog ready=%d loaded=%d wall=%llu "
                "breakers=%zu/%zu deferred=%zu later=%.*s runtime=%p "
                "summary=\"%s\" error=\"%s\"\n",
                ready ? 1 : 0, loaded ? 1 : 0,
                (unsigned long long) wall_us,
                navigation.performance.parser_script_stage_breakers,
                navigation.performance.parser_script_stage_time_breakers,
                navigation.preloads_deferred,
                (int) later_length, later == NULL ? "" : later,
                (void *) navigation.page.runtime,
                navigation.page.script_result.summary,
                navigation.last_error);
    }
    if (ready) fetch_trace_end();
    if (installed) navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    bool preload_clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed)
        preload_clean = budget_uninstall_lexbor(&budget) && preload_clean;

    /* Out-of-memory failures in pairs, each followed by a healthy script:
       the healthy script resets the consecutive count, so the breaker
       never opens and the tail still runs. */
    budget_init(&budget, 16 * MIB);
    installed = budget_install_lexbor(&budget);
    memset(&browser, 0, sizeof(browser));
    memset(&navigation, 0, sizeof(navigation));
    browser_ready = installed
        && browser_session_init(&browser, &budget, 64 * 1024);
    ready = browser_ready && navigation_init(&navigation, &budget, 2)
        && parser_script_failure_reset_replay_begin();
    if (ready) {
        navigation_attach_browser_session(&navigation, &browser);
        navigation_enable_scripts(&navigation, 4 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 8, 64 * 1024u, 64 * 1024u, 1000);
        navigation_set_stream_delivery(
            &navigation, 43, 0, 0, 0, 0, 0);
    }
    generation = ready ? navigation_begin(&navigation) : 0;
    loaded = ready && navigation_load_url(
        &navigation, generation,
        "https://script-failure-reset.test/document",
        4096, 1000, 480, NULL, NULL, true);
    body = loaded ? document_body_node(&navigation.page.document) : NULL;
    size_t reset_length = 0, tail_length = 0;
    const char *reset = body == NULL ? NULL : document_attribute(
        body, "data-reset-ran", &reset_length);
    const char *tail = body == NULL ? NULL : document_attribute(
        body, "data-tail-ran", &tail_length);
    bool reset_ok = loaded && navigation.page.loaded
        && reset != NULL && reset_length == 3u
        && tail != NULL && tail_length == 3u
        && navigation.page.runtime != NULL
        && navigation.script_failed == 4u
        && navigation.performance.parser_script_author_exceptions == 0u
        && navigation.performance.parser_script_stage_breakers == 0u
        && navigation.performance.parser_script_stage_failure_breakers == 0u
        && navigation.performance.optional_work_sheds == 0u
        && navigation.last_error[0] == '\0';
    if (!reset_ok) {
        fprintf(stderr,
                "parser failure reset ready=%d loaded=%d reset=%.*s "
                "tail=%.*s runtime=%p failed=%zu breaker=%zu/%zu "
                "degraded=%d error=\"%s\" author=%zu sheds=%zu\n",
                ready ? 1 : 0, loaded ? 1 : 0,
                (int) reset_length, reset == NULL ? "" : reset,
                (int) tail_length, tail == NULL ? "" : tail,
                (void *) navigation.page.runtime, navigation.script_failed,
                navigation.performance.parser_script_stage_breakers,
                navigation.performance.parser_script_stage_failure_breakers,
                navigation.page.script_degradation_observed ? 1 : 0,
                navigation.last_error,
                navigation.performance.parser_script_author_exceptions,
                navigation.performance.optional_work_sheds);
    }
    if (ready) fetch_trace_end();
    if (installed) navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    bool reset_clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed)
        reset_clean = budget_uninstall_lexbor(&budget) && reset_clean;
    return watchdog_ok && clean && preload_ok && preload_clean
        && reset_ok && reset_clean;
}

static bool parser_script_mutation_rebind(unsigned limit)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    BrowserSession browser = {0};
    NavigationSession navigation = {0};
    bool browser_ready = installed
        && browser_session_init(&browser, &budget, 64 * 1024);
    bool ready = browser_ready && navigation_init(&navigation, &budget, 2)
        && parser_script_mutation_rebind_replay_begin();
    if (ready) {
        navigation_attach_browser_session(&navigation, &browser);
        navigation_enable_scripts(&navigation, 4 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, limit, 64 * 1024u, 64 * 1024u, 1000);
        navigation_set_stream_delivery(&navigation, 37, 0, 0, 0, 0, 0);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool loaded = ready && navigation_load_url(
        &navigation, generation,
        "https://script-mutation-rebind.test/document",
        4096, 1000, 480, NULL, NULL, true);
    lxb_dom_node_t *root = loaded
        ? lxb_dom_interface_node(navigation.page.document.html) : NULL;
    lxb_dom_node_t *body = loaded
        ? document_body_node(&navigation.page.document) : NULL;
    size_t removed_length = 0, retyped_length = 0, tail_length = 0;
    size_t victim_ran_length = 0, retyped_ran_length = 0;
    const char *removed = body == NULL ? NULL : document_attribute(
        body, "data-removed", &removed_length);
    const char *retyped = body == NULL ? NULL : document_attribute(
        body, "data-retyped", &retyped_length);
    const char *tail = body == NULL ? NULL : document_attribute(
        body, "data-tail-ran", &tail_length);
    const char *victim_ran = body == NULL ? NULL : document_attribute(
        body, "data-victim-ran", &victim_ran_length);
    const char *retyped_ran = body == NULL ? NULL : document_attribute(
        body, "data-retyped-ran", &retyped_ran_length);
    lxb_dom_node_t *retyped_node = root == NULL
        ? NULL : test_find_id(root, "retyped");
    size_t type_length = 0;
    const char *type = retyped_node == NULL ? NULL : document_attribute(
        retyped_node, "type", &type_length);
    bool ok = loaded && navigation.page.loaded && root != NULL
        && test_find_id(root, "useful-link") != NULL
        && test_find_id(root, "victim") == NULL
        && removed != NULL && removed_length == 3u
        && retyped != NULL && retyped_length == 3u
        && retyped_node != NULL && type != NULL
        && type_length == sizeof("application/json") - 1u
        && memcmp(type, "application/json", type_length) == 0
        && victim_ran == NULL && victim_ran_length == 0u
        && retyped_ran == NULL && retyped_ran_length == 0u
        && (limit == 1 ? tail == NULL : tail != NULL && tail_length == 3u)
        && navigation.page.runtime != NULL
        && navigation.page.script_degradation_observed == (limit == 1)
        && navigation.last_error[0] == '\0';
    if (!ok) {
        fprintf(stderr,
                "parser mutation rebind ready=%d loaded=%d page=%d "
                "victim=%p removed=%.*s retyped=%.*s type=%.*s "
                "victim-ran=%.*s retyped-ran=%.*s tail=%.*s runtime=%p "
                "degraded=%d summary=\"%s\" error=\"%s\"\n",
                ready ? 1 : 0, loaded ? 1 : 0,
                navigation.page.loaded ? 1 : 0,
                root == NULL ? NULL : (void *) test_find_id(root, "victim"),
                (int) removed_length, removed == NULL ? "" : removed,
                (int) retyped_length, retyped == NULL ? "" : retyped,
                (int) type_length, type == NULL ? "" : type,
                (int) victim_ran_length,
                victim_ran == NULL ? "" : victim_ran,
                (int) retyped_ran_length,
                retyped_ran == NULL ? "" : retyped_ran,
                (int) tail_length, tail == NULL ? "" : tail,
                (void *) navigation.page.runtime,
                navigation.page.script_degradation_observed ? 1 : 0,
                navigation.page.script_result.summary,
                navigation.last_error);
    }
    if (ready) fetch_trace_end();
    if (installed) navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_parser_script_mutation_rebinds_live_node(void)
{
    /* Even after the first script consumes the last execution slot, its
       observer may still detach or retype later parser-created scripts. */
    return parser_script_mutation_rebind(8) && parser_script_mutation_rebind(1);
}

static bool test_failed_external_parser_source_counts_as_work(void)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    BrowserSession browser = {0};
    NavigationSession navigation = {0};
    bool browser_ready = installed
        && browser_session_init(&browser, &budget, 64 * 1024);
    bool ready = browser_ready && navigation_init(&navigation, &budget, 2)
        && parser_script_work_failed_body_replay_begin();
    if (ready) {
        navigation_attach_browser_session(&navigation, &browser);
        navigation_enable_scripts(&navigation, 4 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 8, 512u, 512u, 1000);
        navigation_set_stream_delivery(&navigation, 37, 0, 0, 0, 0, 0);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    navigation_test_set_parser_script_stage_work_limit(190u);
    bool loaded = ready && navigation_load_url(
        &navigation, generation,
        "https://script-work-failed-body.test/document",
        4096, 1000, 480, NULL, NULL, true);
    navigation_test_set_parser_script_stage_work_limit(0u);
    lxb_dom_node_t *root = loaded
        ? lxb_dom_interface_node(navigation.page.document.html) : NULL;
    lxb_dom_node_t *body = loaded
        ? document_body_node(&navigation.page.document) : NULL;
    size_t first_length = 0, tail_length = 0;
    const char *first = body == NULL ? NULL : document_attribute(
        body, "data-first-ran", &first_length);
    const char *tail = body == NULL ? NULL : document_attribute(
        body, "data-tail-ran", &tail_length);
    bool ok = loaded && navigation.page.loaded && root != NULL
        && test_find_id(root, "useful-link") != NULL
        && first != NULL && first_length == 3u
        && tail == NULL && tail_length == 0u
        && navigation.performance.parser_script_stage_work == 154u
        && navigation.performance.parser_script_stage_breakers == 1u
        && navigation.performance.parser_script_stage_work_breakers == 1u
        && navigation.page.script_degradation_observed
        && navigation.page.runtime == NULL
        && navigation.last_error[0] == '\0';
    if (!ok) {
        fprintf(stderr,
                "failed parser source work ready=%d loaded=%d page=%d "
                "first=%.*s tail=%.*s work=%zu breakers=%zu/%zu "
                "runtime=%p degraded=%d summary=\"%s\" error=\"%s\"\n",
                ready ? 1 : 0, loaded ? 1 : 0,
                navigation.page.loaded ? 1 : 0,
                (int) first_length, first == NULL ? "" : first,
                (int) tail_length, tail == NULL ? "" : tail,
                navigation.performance.parser_script_stage_work,
                navigation.performance.parser_script_stage_breakers,
                navigation.performance.parser_script_stage_work_breakers,
                (void *) navigation.page.runtime,
                navigation.page.script_degradation_observed ? 1 : 0,
                navigation.page.script_result.summary,
                navigation.last_error);
    }
    if (ready) fetch_trace_end();
    if (installed) navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

/* A parser-blocking classic script may import() a module before the
   document script pipeline starts. chatgpt.com's inline bootstrap does, and
   its rejection made the startup watchdog reload every first visit. */
static bool test_parser_classic_script_import(void)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    BrowserSession browser = {0};
    NavigationSession navigation = {0};
    bool browser_ready = installed
        && browser_session_init(&browser, &budget, 64 * 1024);
    bool ready = browser_ready && navigation_init(&navigation, &budget, 2)
        && parser_classic_import_replay_begin();
    if (ready) {
        navigation_attach_browser_session(&navigation, &browser);
        navigation_enable_scripts(&navigation, 4 * MIB, 1500);
        navigation_enable_document_scripts(
            &navigation, 8, 64 * 1024u, 64 * 1024u, 1500);
        navigation_set_stream_delivery(&navigation, 64, 0, 0, 0, 0, 0);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool loaded = ready && navigation_load_url(
        &navigation, generation, "https://classic-import.test/document",
        64 * 1024, 1500, 480, NULL, NULL, true);
    for (size_t turn = 0; loaded && navigation.page.runtime != NULL
                          && turn < 16; turn++) {
        (void) navigation_advance_runtime(&navigation, 0, 32);
    }
    lxb_dom_node_t *body = loaded
        ? document_body_node(&navigation.page.document) : NULL;
    size_t length = 0;
    const char *value = body == NULL ? NULL : document_attribute(
        body, "data-import", &length);
    bool ok = loaded && value != NULL && length == 1u && value[0] == '7';
    if (!ok) {
        fprintf(stderr, "classic import ready=%d loaded=%d value=%.*s "
                "error=\"%s\"\n", ready ? 1 : 0, loaded ? 1 : 0,
                (int) length, value == NULL ? "" : value,
                navigation.last_error);
    }
    if (ready) fetch_trace_end();
    if (installed) navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

/* Frontends show how much of the parser-stage JavaScript allowance a load
   has spent (a page that exhausts it loses its JavaScript), and the PSP
   allowance is twenty seconds: chatgpt.com's conversation page needs ~10 s
   of parse-time script on the device. */
static bool test_parser_script_stage_clock(void)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    BrowserSession browser = {0};
    NavigationSession navigation = {0};
    bool browser_ready = installed
        && browser_session_init(&browser, &budget, 64 * 1024);
    bool ready = browser_ready && navigation_init(&navigation, &budget, 2)
        && parser_script_stage_clock_replay_begin();
    if (ready) {
        navigation_attach_browser_session(&navigation, &browser);
        navigation_enable_scripts(&navigation, 4 * MIB, 1500);
        navigation_enable_document_scripts(
            &navigation, 8, 64 * 1024u, 64 * 1024u, 1500);
        navigation_set_stream_delivery(&navigation, 64, 0, 0, 0, 0, 0);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    NavigationLoad *load = ready ? navigation_load_begin_url(
        &navigation, generation,
        "https://script-stage-clock.test/document", 64 * 1024, 1500, 480,
        NULL, NULL, true) : NULL;
    NavigationLoadQuota quota = {
        .fetch = {
            .maximum_body_callbacks = 1,
            .maximum_body_bytes = 64,
            .maximum_time_us = 10000
        },
        .maximum_parser_body_bytes = 64,
        .maximum_parser_time_us = 10000
    };
    uint64_t before_used = UINT64_MAX, most_used = 0, limit = 0;
    bool before_known = load != NULL
        && navigation_load_parser_script_time(load, &before_used, &limit);
    for (size_t i = 0; load != NULL && i < 256; i++) {
        if (navigation_load_status(load) != NAVIGATION_LOAD_PENDING) break;
        (void) navigation_load_pump(load, &quota);
        uint64_t used = 0, pump_limit = 0;
        if (navigation_load_parser_script_time(load, &used, &pump_limit)) {
            if (used > most_used) most_used = used;
            limit = pump_limit;
        }
    }
    bool loaded = load != NULL && finish_bounded(load, &quota);
    lxb_dom_node_t *body = loaded
        ? document_body_node(&navigation.page.document) : NULL;
    size_t second_length = 0;
    const char *second = body == NULL ? NULL : document_attribute(
        body, "data-second", &second_length);
    bool ok = loaded && second != NULL && second_length == 3u
        && (!before_known || before_used == 0u)
        && most_used != 0u && limit == UINT64_C(20000000);
    if (!ok) {
        fprintf(stderr,
                "stage clock ready=%d loaded=%d second=%.*s before=%llu "
                "most=%llu limit=%llu\n",
                ready ? 1 : 0, loaded ? 1 : 0, (int) second_length,
                second == NULL ? "" : second,
                (unsigned long long) before_used,
                (unsigned long long) most_used,
                (unsigned long long) limit);
    }
    if (load != NULL) navigation_load_destroy(load);
    if (ready) fetch_trace_end();
    if (installed) navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

/* A page opened only to play its video (the embed hop) gets twice the
   parser-stage JavaScript allowance: a player bundle that needs about the
   ordinary limit on a PSP must not lose all its JavaScript by a few
   hundred milliseconds. Each of the fixture's two scripts is attributed
   300 ms against a 250 ms test limit: an ordinary load stops before the
   second, the extended one runs it. The flag lasts one load. */
static bool parser_script_stage_extended_run(bool extended,
                                             bool *second_ran,
                                             uint64_t *limit_us)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    BrowserSession browser = {0};
    NavigationSession navigation = {0};
    bool browser_ready = installed
        && browser_session_init(&browser, &budget, 64 * 1024);
    bool ready = browser_ready && navigation_init(&navigation, &budget, 2)
        && parser_script_stage_clock_replay_begin();
    if (ready) {
        navigation_attach_browser_session(&navigation, &browser);
        navigation_enable_scripts(&navigation, 4 * MIB, 1500);
        navigation_enable_document_scripts(
            &navigation, 8, 64 * 1024u, 64 * 1024u, 1500);
        navigation.parser_script_stage_extended_next = extended;
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    NavigationLoad *load = ready ? navigation_load_begin_url(
        &navigation, generation,
        "https://script-stage-clock.test/document", 64 * 1024, 1500, 480,
        NULL, NULL, true) : NULL;
    uint64_t used = 0;
    *limit_us = 0;
    bool consumed = load != NULL
        && !navigation.parser_script_stage_extended_next
        && navigation_load_parser_script_time(load, &used, limit_us);
    /* Keep the accounting deterministic, but leave enough real execution
       time for the fixture's busy loop under sanitizers. A 25 ms deadline
       could interrupt the first script before the injected time is charged. */
    navigation_test_set_parser_script_stage_time_limit_us(250000u);
    navigation_test_set_parser_script_stage_elapsed_us(300000u);
    NavigationLoadQuota quota = {
        .fetch = {
            .maximum_body_callbacks = 1,
            .maximum_body_bytes = 64 * 1024,
            .maximum_time_us = 100000
        },
        .maximum_parser_body_bytes = 64 * 1024,
        .maximum_parser_time_us = 100000
    };
    for (size_t i = 0; load != NULL && i < 256; i++) {
        if (navigation_load_status(load) != NAVIGATION_LOAD_PENDING) break;
        (void) navigation_load_pump(load, &quota);
    }
    bool loaded = load != NULL && finish_bounded(load, &quota);
    navigation_test_set_parser_script_stage_time_limit_us(0u);
    navigation_test_set_parser_script_stage_elapsed_us(0u);
    lxb_dom_node_t *body = loaded
        ? document_body_node(&navigation.page.document) : NULL;
    size_t first_length = 0, second_length = 0;
    const char *first = body == NULL ? NULL : document_attribute(
        body, "data-first", &first_length);
    const char *second = body == NULL ? NULL : document_attribute(
        body, "data-second", &second_length);
    *second_ran = second != NULL && second_length == 3u;
    bool ok = consumed && loaded && first != NULL && first_length == 3u;
    if (!ok)
        fprintf(stderr, "stage extended=%d consumed=%d loaded=%d first=%d\n",
                extended ? 1 : 0, consumed ? 1 : 0, loaded ? 1 : 0,
                first != NULL ? 1 : 0);
    if (load != NULL) navigation_load_destroy(load);
    /* The next load is ordinary again. */
    ok = ok && !navigation.parser_script_stage_extended_next;
    if (ready) fetch_trace_end();
    if (installed) navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_parser_script_stage_extended_for_player_page(void)
{
    bool ordinary_second = true, extended_second = false;
    uint64_t ordinary_limit = 0, extended_limit = 0;
    bool ok = parser_script_stage_extended_run(
                  false, &ordinary_second, &ordinary_limit)
        && parser_script_stage_extended_run(
               true, &extended_second, &extended_limit);
    ok = ok && !ordinary_second && extended_second
        && ordinary_limit == UINT64_C(20000000)
        && extended_limit == UINT64_C(40000000);
    if (!ok)
        fprintf(stderr, "stage extended ordinary=%d/%llu extended=%d/%llu\n",
                ordinary_second ? 1 : 0,
                (unsigned long long) ordinary_limit,
                extended_second ? 1 : 0,
                (unsigned long long) extended_limit);
    return ok;
}

static bool test_body_attribute_is(lxb_dom_node_t *body, const char *name,
                                   const char *expected)
{
    size_t length = 0;
    const char *value = body == NULL ? NULL
        : document_attribute(body, name, &length);
    bool ok = value != NULL && length == strlen(expected)
        && memcmp(value, expected, length) == 0;
    if (!ok)
        fprintf(stderr, "body %s=\"%.*s\" expected \"%s\"\n", name,
                (int) length, value == NULL ? "" : value, expected);
    return ok;
}

/* Parser-inserted nodes reach MutationObserver however large the document
   is: an observer created by an inline script sees all 600 parsed parents
   before the next parser-blocking script runs (the earlier JS tree snapshot
   gave up past 512 parents and reported nothing), an observer on body sees
   its direct children, and nodes parsed after the last script arrive at the
   EOF checkpoint with their insertion-time siblings. Past the bounded
   journal and the bounded per-observer record queue, coalesced subtree roots
   still lead an addedNodes scan to every inserted node, for parser and
   script insertions alike, without dropping records. */
static bool test_parser_insertions_reach_mutation_observers(void)
{
    static const struct {
        const char *fixture;
        const char *url;
    } loads[] = {
        { "http-parser-mutation-records",
          "https://parser-mutation-records.test/document" },
        { "http-parser-mutation-overflow",
          "https://parser-mutation-overflow.test/document" },
    };
    bool all_ok = true;
    for (size_t load = 0; load < sizeof(loads) / sizeof(loads[0]); load++) {
        Budget budget;
        budget_init(&budget, 16 * MIB);
        bool installed = budget_install_lexbor(&budget);
        BrowserSession browser = {0};
        NavigationSession navigation = {0};
        bool browser_ready = installed
            && browser_session_init(&browser, &budget, 64 * 1024);
        bool ready = browser_ready
            && navigation_init(&navigation, &budget, 2)
            && parser_mutation_fixture_replay_begin(loads[load].fixture);
        if (ready) {
            navigation_attach_browser_session(&navigation, &browser);
            navigation_enable_scripts(&navigation, 4 * MIB, 2000);
            navigation_enable_document_scripts(
                &navigation, 8, 64 * 1024u, 64 * 1024u, 2000);
            navigation_set_stream_delivery(
                &navigation, 509, 0, 0, 0, 0, 0);
        }
        uint64_t generation = ready ? navigation_begin(&navigation) : 0;
        bool loaded = ready && navigation_load_url(
            &navigation, generation, loads[load].url,
            256 * 1024, 2000, 480, NULL, NULL, true);
        lxb_dom_node_t *body = loaded
            ? document_body_node(&navigation.page.document) : NULL;
        bool ok = loaded && navigation.page.loaded
            && navigation.page.runtime != NULL
            && !navigation.page.script_degradation_observed
            && navigation.last_error[0] == '\0';
        if (load == 0) {
            ok = test_body_attribute_is(body, "data-many-seen", "600") && ok;
            ok = test_body_attribute_is(body, "data-body-many-seen", "600")
                && ok;
            ok = test_body_attribute_is(
                     body, "data-tail-seen", "body:before-tail:null") && ok;
        } else {
            ok = test_body_attribute_is(body, "data-big", "400/400") && ok;
            ok = test_body_attribute_is(body, "data-js", "400") && ok;
            ok = test_body_attribute_is(body, "data-drops", "0") && ok;
            ok = test_body_attribute_is(body, "data-coalesced", "true") && ok;
        }
        if (!ok) {
            fprintf(stderr,
                    "parser insertion records fixture=%s ready=%d loaded=%d "
                    "degraded=%d summary=\"%s\" script-error=\"%s\" "
                    "error=\"%s\"\n",
                    loads[load].fixture, ready ? 1 : 0, loaded ? 1 : 0,
                    navigation.page.script_degradation_observed ? 1 : 0,
                    navigation.page.script_result.summary,
                    navigation.page.script_result.error,
                    navigation.last_error);
        }
        if (ready) fetch_trace_end();
        if (installed) navigation_destroy(&navigation);
        if (browser_ready) browser_session_destroy(&browser);
        bool clean = budget.current == 0
            && budget_active_allocations(&budget, NULL) == 0
            && budget_categories_reconcile(&budget);
        if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
        all_ok = all_ok && ok && clean;
    }
    return all_ok;
}

static bool test_parser_timers_progress_before_eof(void)
{
    Budget budget;
    budget_init(&budget, 16u * MIB);
    bool installed = budget_install_lexbor(&budget);
    BrowserSession browser = {0};
    NavigationSession navigation = {0};
    bool browser_ready = installed
        && browser_session_init(&browser, &budget, 64u * 1024u);
    char error[256] = {0};
    bool ready = browser_ready && navigation_init(&navigation, &budget, 2)
        && fetch_trace_replay_begin(TILEFINCH_TEST_SOURCE_DIR
            "/fixtures/http-parser-timer", error, sizeof(error));
    if (ready) {
        navigation_attach_browser_session(&navigation, &browser);
        navigation_enable_scripts(&navigation, 4u * MIB, 1500);
        navigation_enable_document_scripts(
            &navigation, 8u, 64u * 1024u, 64u * 1024u, 1500);
        navigation_set_stream_delivery(&navigation, 19u, 0, 0, 0, 0, 0);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool loaded = ready && navigation_load_url(&navigation, generation,
        "https://parser-timer.test/document", 4096u, 1500, 480,
        NULL, NULL, true);
    size_t length = 0;
    const char *value = loaded ? document_attribute(
        document_body_node(&navigation.page.document), "data-early", &length)
        : NULL;
    bool ok = loaded && value != NULL && length == 5u
        && memcmp(value, "early", 5u) == 0
        && !navigation.page.script_degradation_observed;
    if (!ok) fprintf(stderr, "parser timer ready=%d loaded=%d value=%.*s error=%s\n",
        ready, loaded, (int) length, value == NULL ? "" : value, error);
    if (ready) fetch_trace_end();
    if (installed) navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0;
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_parser_mutation_checkpoint_uses_stage_deadline(void)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    BrowserSession browser = {0};
    NavigationSession navigation = {0};
    bool browser_ready = installed
        && browser_session_init(&browser, &budget, 64 * 1024);
    bool ready = browser_ready && navigation_init(&navigation, &budget, 2)
        && parser_script_mutation_time_replay_begin();
    if (ready) {
        navigation_attach_browser_session(&navigation, &browser);
        navigation_enable_scripts(&navigation, 4 * MIB, 1500);
        navigation_enable_document_scripts(
            &navigation, 8, 64 * 1024u, 64 * 1024u, 1500);
        navigation_set_stream_delivery(&navigation, 37, 0, 0, 0, 0, 0);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    /* 250 ms, not 25: the stage limit is wall time, and on a loaded host the
       harmless first script alone was seen to take 22 ms of a 25 ms stage,
       so the hostile observer met a nearly spent stage and failed on
       another path. Ten times the room keeps the scenario the same. */
    navigation_test_set_parser_script_stage_time_limit_us(250000u);
    uint64_t started_us = tilefinch_platform_monotonic_time_us();
    bool loaded = ready && navigation_load_url(
        &navigation, generation,
        "https://script-mutation-time.test/document",
        4096, 1500, 480, NULL, NULL, true);
    uint64_t finished_us = tilefinch_platform_monotonic_time_us();
    navigation_test_set_parser_script_stage_time_limit_us(0u);
    uint64_t wall_us = finished_us >= started_us
        ? finished_us - started_us : UINT64_MAX;
    lxb_dom_node_t *root = loaded
        ? lxb_dom_interface_node(navigation.page.document.html) : NULL;
    lxb_dom_node_t *body = loaded
        ? document_body_node(&navigation.page.document) : NULL;
    size_t victim_length = 0, tail_length = 0;
    const char *victim = body == NULL ? NULL : document_attribute(
        body, "data-victim-ran", &victim_length);
    const char *tail = body == NULL ? NULL : document_attribute(
        body, "data-tail-ran", &tail_length);
    bool ok = loaded && navigation.page.loaded && root != NULL
        && test_find_id(root, "useful-link") != NULL
        && victim == NULL && victim_length == 0u
        && tail == NULL && tail_length == 0u
        && navigation.performance.parser_script_stage_time_breakers == 1u
        && navigation.performance.parser_script_stage_breakers == 1u
        && navigation.page.script_degradation_observed
        && navigation.page.runtime == NULL
        && navigation.last_error[0] == '\0'
        /* The 1.5-second script watchdog would end the loop no sooner. */
        && wall_us < UINT64_C(1500000);
    if (!ok) {
        fprintf(stderr,
                "parser mutation deadline ready=%d loaded=%d page=%d "
                "wall=%llu victim=%.*s tail=%.*s stage-us=%llu "
                "breakers=%zu/%zu runtime=%p degraded=%d summary=\"%s\" "
                "error=\"%s\"\n",
                ready ? 1 : 0, loaded ? 1 : 0,
                navigation.page.loaded ? 1 : 0,
                (unsigned long long) wall_us,
                (int) victim_length, victim == NULL ? "" : victim,
                (int) tail_length, tail == NULL ? "" : tail,
                (unsigned long long)
                    navigation.performance.parser_script_stage_us,
                navigation.performance.parser_script_stage_breakers,
                navigation.performance.parser_script_stage_time_breakers,
                (void *) navigation.page.runtime,
                navigation.page.script_degradation_observed ? 1 : 0,
                navigation.page.script_result.summary,
                navigation.last_error);
    }
    if (ready) fetch_trace_end();
    if (installed) navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_parser_mutation_checkpoint_uses_stage_deadline_counted(void)
{
    return run_on_counting_clock(
        test_parser_mutation_checkpoint_uses_stage_deadline);
}

static bool test_late_server_actions_refresh_hydration_snapshot(void)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    BrowserSession browser = {0};
    NavigationSession navigation = {0};
    bool browser_ready = installed
        && browser_session_init(&browser, &budget, 64 * 1024);
    bool ready = browser_ready && navigation_init(&navigation, &budget, 2)
        && parser_script_late_ssr_replay_begin();
    if (ready) {
        navigation_attach_browser_session(&navigation, &browser);
        navigation_enable_scripts(&navigation, 4 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 8, 64 * 1024u, 64 * 1024u, 1000);
        navigation_set_stream_delivery(&navigation, 37, 0, 0, 0, 0, 0);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool loaded = ready && navigation_load_url(
        &navigation, generation, "https://script-late-ssr.test/document",
        4096, 1000, 480, NULL, NULL, true);
    lxb_dom_node_t *root = loaded
        ? lxb_dom_interface_node(navigation.page.document.html) : NULL;
    lxb_dom_node_t *early = root == NULL
        ? NULL : test_find_id(root, "early-content");
    lxb_dom_node_t *link = root == NULL
        ? NULL : test_find_id(root, "late-link");
    lxb_dom_node_t *loading = root == NULL
        ? NULL : test_find_id(root, "loading");
    /* The late link adds only one element, one text node, and two text bytes:
       both old coarse refresh thresholds (8 nodes / 256 bytes) remain unmet. */
    bool ok = loaded && navigation.page.loaded && early != NULL
        && link != NULL && loading == NULL
        && navigation.page.layout.link_count != 0u
        && navigation.script_failed >= 1u
        && navigation.page.script_degradation_observed
        && navigation.last_error[0] == '\0';
    if (!ok) {
        fprintf(stderr,
                "late SSR snapshot ready=%d loaded=%d page=%d early=%p "
                "link=%p loading=%p links=%zu controls=%zu "
                "failed=%zu runtime=%p degraded=%d summary=\"%s\" "
                "error=\"%s\"\n",
                ready ? 1 : 0, loaded ? 1 : 0,
                navigation.page.loaded ? 1 : 0, (void *) early,
                (void *) link, (void *) loading,
                navigation.page.layout.link_count,
                navigation.page.layout.control_count,
                navigation.script_failed, (void *) navigation.page.runtime,
                navigation.page.script_degradation_observed ? 1 : 0,
                navigation.page.script_result.summary,
                navigation.last_error);
    }
    if (ready) fetch_trace_end();
    if (installed) navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_resource_scheduler_refusal_is_not_script_degradation(void)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    BrowserSession browser = {0};
    NavigationSession navigation = {0};
    bool browser_ready = installed
        && browser_session_init(&browser, &budget, 64 * 1024);
    bool ready = browser_ready
        && navigation_init(&navigation, &budget, 2)
        && resource_only_shed_replay_begin();
    if (ready) {
        navigation_attach_browser_session(&navigation, &browser);
        navigation_enable_external_resources(
            &navigation, 2, 32 * 1024, 16 * 1024,
            2, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
        navigation_set_reader_candidate_mode(&navigation, true);
        navigation_test_refuse_next_stream_scheduler_creation();
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    bool loaded = ready && navigation_load_url(
        &navigation, generation, "https://resource-only.test/document",
        4096, 1000, 480, NULL, NULL, true);
    bool ok = loaded && navigation.page.loaded
        && navigation.performance.optional_work_sheds == 1u
        && navigation.page.runtime == NULL
        && !navigation.scripts_enabled
        && !navigation.document_scripts_enabled
        && !navigation.page.script_degradation_observed
        && navigation_layout_is_visually_blank(&navigation.page.layout)
        && navigation.page.reader_analysis.prepared
        && navigation.page.reader_analysis.kind == READER_PAGE_ARTICLE;
    if (!ok) {
        fprintf(stderr,
                "resource-only shed ready=%d loaded=%d page=%d sheds=%zu "
                "runtime=%p scripts=%d/%d degraded=%d blank=%d "
                "reader=%d/%d error=\"%s\"\n",
                ready, loaded, navigation.page.loaded,
                navigation.performance.optional_work_sheds,
                (void *) navigation.page.runtime, navigation.scripts_enabled,
                navigation.document_scripts_enabled,
                navigation.page.script_degradation_observed,
                navigation_layout_is_visually_blank(&navigation.page.layout),
                navigation.page.reader_analysis.prepared,
                (int) navigation.page.reader_analysis.kind,
                navigation.last_error);
    }
    if (ready) fetch_trace_end();
    if (installed) navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_streaming_preview_pressure_preserves_final_commit_counted(void)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    ProgressivePreviewProbe probe = {0};
    bool ready = lexbor_installed
        && navigation_init(&navigation, &budget, 4)
        && navigation_set_progressive_paint_hook(
               &navigation, capture_progressive_preview, &probe)
        && streaming_preview_replay_begin();
    if (ready) {
        navigation_enable_scripts(&navigation, 3 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 32 * 1024, 16 * 1024, 1000);
        navigation_enable_external_resources(
            &navigation, 2, 32 * 1024, 16 * 1024,
            2, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
        navigation_set_stream_delivery(
            &navigation, 64, 0, 0, 0, 0, 0);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    NavigationLoad *load = ready ? navigation_load_begin_url(
        &navigation, generation,
        "https://stream-preview.test/document", 4096, 1000, 480,
        NULL, NULL, true) : NULL;
    NavigationLoadQuota quota = {
        .fetch = {
            .maximum_body_callbacks = 1,
            .maximum_body_bytes = 64,
            .maximum_time_us = 10000
        },
        .maximum_parser_body_bytes = 64,
        .maximum_parser_time_us = 10000
    };
    bool constrained = false;
    bool pressure_seen = false;
    for (size_t i = 0; load != NULL && i < 256; i++) {
        if (navigation_load_status(load) != NAVIGATION_LOAD_PENDING) break;
        if (!constrained
            && navigation.performance.blocking_stylesheet_prepare_pumps != 0
            && navigation.performance.streaming_preview_checks == 0) {
            budget.limit = budget.current + 512 * 1024;
            constrained = true;
        }
        (void) navigation_load_pump(load, &quota);
        if (navigation.performance.streaming_preview_pressure_skips != 0) {
            pressure_seen = true;
            budget.limit = 16 * MIB;
        }
    }
    budget.limit = 16 * MIB;
    bool loaded = load != NULL && finish_bounded(load, &quota);
    bool ok = loaded && constrained && pressure_seen
        && probe.calls == 0
        && navigation.performance.streaming_preview_pressure_skips == 1
        && navigation.performance.streaming_preview_paints == 0
        && navigation.performance.partial_paints == 0
        && budget.pressure[BUDGET_PRESSURE_SPECULATION].decisions == 1
        && navigation.page.loaded
        && strcmp(navigation.page.document.title,
                  "Streaming preview") == 0;
    if (!ok) {
        fprintf(stderr,
                "stream-preview-pressure loaded=%d constrained=%d "
                "pressure-seen=%d calls=%zu skips=%zu paints=%zu partial=%zu "
                "decisions=%zu current=%zu status=%d error=\"%s\"\n",
                loaded, constrained, pressure_seen,
                probe.calls,
                navigation.performance.streaming_preview_pressure_skips,
                navigation.performance.streaming_preview_paints,
                navigation.performance.partial_paints,
                budget.pressure[BUDGET_PRESSURE_SPECULATION].decisions,
                budget.current,
                load == NULL ? -1 : (int) navigation_load_status(load),
                navigation.last_error);
    }
    navigation_load_destroy(load);
    if (ready) fetch_trace_end();
    if (lexbor_installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_streaming_preview_pressure_preserves_final_commit(void)
{
    /* This verifies Budget pressure, not elapsed-time refusal. Host
       preemption must not shed optional work before the pressure injection. */
    return run_on_counting_clock(
        test_streaming_preview_pressure_preserves_final_commit_counted);
}

typedef struct {
    uint64_t frame_hash;
    size_t command_count;
    size_t node_box_count;
    size_t stylesheet_rule_count;
    size_t document_node_count;
    int layout_height;
    size_t continuation_count;
    size_t stylesheet_build_count;
} StreamingFinalSnapshot;

static uint64_t hash_frame_pixels(const uint16_t *pixels, size_t count)
{
    uint64_t hash = UINT64_C(1469598103934665603);
    for (size_t i = 0; i < count; i++) {
        hash ^= pixels[i] & 0xffu;
        hash *= UINT64_C(1099511628211);
        hash ^= pixels[i] >> 8;
        hash *= UINT64_C(1099511628211);
    }
    return hash;
}

static bool capture_streaming_final_snapshot(
    bool disable_continuation, StreamingFinalSnapshot *snapshot)
{
    enum { FRAME_WIDTH = 480, FRAME_HEIGHT = 272 };
    if (snapshot == NULL) return false;
    memset(snapshot, 0, sizeof(*snapshot));
    if (disable_continuation) {
        if (setenv("TILEFINCH_DISABLE_STYLESHEET_CONTINUATION", "1", 1)
            != 0) return false;
    } else if (unsetenv("TILEFINCH_DISABLE_STYLESHEET_CONTINUATION") != 0) {
        return false;
    }

    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    ProgressivePreviewProbe probe = {0};
    TileCache cache = {0};
    uint16_t *frame = NULL;
    bool ready = lexbor_installed
        && navigation_init(&navigation, &budget, 4)
        && navigation_set_progressive_paint_hook(
               &navigation, capture_progressive_preview, &probe)
        && streaming_preview_replay_begin();
    if (ready) {
        navigation_enable_scripts(&navigation, 3 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 32 * 1024, 16 * 1024, 1000);
        navigation_enable_external_resources(
            &navigation, 2, 32 * 1024, 16 * 1024,
            2, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
        navigation_set_stream_delivery(
            &navigation, 64, 0, 0, 0, 0, 0);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    NavigationLoad *load = ready ? navigation_load_begin_url(
        &navigation, generation,
        "https://stream-preview.test/document", 4096, 1000,
        FRAME_WIDTH, NULL, NULL, true) : NULL;
    NavigationLoadQuota quota = {
        .fetch = {
            .maximum_body_callbacks = 1,
            .maximum_body_bytes = 64,
            .maximum_time_us = 10000
        },
        .maximum_parser_body_bytes = 64,
        .maximum_parser_time_us = 10000
    };
    for (size_t i = 0; load != NULL && i < 128; i++) {
        NavigationLoadStatus status = navigation_load_status(load);
        if (status != NAVIGATION_LOAD_PENDING) break;
        (void) navigation_load_pump(load, &quota);
    }
    bool loaded = load != NULL && finish_bounded(load, &quota);
    size_t frame_pixels = (size_t) FRAME_WIDTH * FRAME_HEIGHT;
    frame = loaded
        ? budget_malloc(&budget, frame_pixels * sizeof(*frame)) : NULL;
    bool rendered = frame != NULL
        && tile_cache_init(&cache, &budget, &navigation.page.layout, 4)
        && tile_cache_set_frame(&cache, frame, frame_pixels)
        && tile_cache_render_frame(
               &cache, 0, FRAME_WIDTH, FRAME_HEIGHT, NULL);
    if (rendered) {
        snapshot->frame_hash = hash_frame_pixels(frame, frame_pixels);
        snapshot->command_count = navigation.page.layout.count;
        snapshot->node_box_count = navigation.page.layout.node_box_count;
        snapshot->stylesheet_rule_count = navigation.page.stylesheet.count;
        snapshot->document_node_count = navigation.page.document.node_count;
        snapshot->layout_height = navigation.page.layout.height;
        snapshot->continuation_count =
            navigation.performance.blocking_stylesheet_continuations;
        snapshot->stylesheet_build_count =
            navigation.performance.blocking_stylesheet_builds;
    }
    tile_cache_destroy(&cache);
    budget_free(&budget, frame);
    navigation_load_destroy(load);
    if (ready) fetch_trace_end();
    if (lexbor_installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return loaded && rendered && probe.calls == 1 && clean;
}

static bool test_streaming_preview_skips_inert_prefix_layout(void)
{
    Budget budget;
    budget_init(&budget, 24 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    ProgressivePreviewProbe probe = {0};
    bool navigation_initialized = lexbor_installed
        && navigation_init(&navigation, &budget, 4)
        && navigation_set_progressive_paint_hook(
               &navigation, capture_progressive_preview, &probe);
    bool replay_started = navigation_initialized
        && streaming_preview_empty_replay_begin();
    bool ready = replay_started;
    if (ready) {
        navigation_enable_scripts(&navigation, 3 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 32 * 1024, 16 * 1024, 1000);
        navigation_enable_external_resources(
            &navigation, 2, 32 * 1024, 16 * 1024,
            2, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
        navigation_set_stream_delivery(
            &navigation, 64, 0, 0, 0, 0, 0);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    NavigationLoad *load = ready ? navigation_load_begin_url(
        &navigation, generation,
        "https://stream-preview.test/document", 4096, 1000, 480,
        NULL, NULL, true) : NULL;
    NavigationLoadQuota quota = {
        .fetch = {
            .maximum_body_callbacks = 1,
            .maximum_body_bytes = 64,
            .maximum_time_us = 10000
        },
        .maximum_parser_body_bytes = 64,
        .maximum_parser_time_us = 10000
    };
    for (size_t i = 0; load != NULL && i < 128; i++) {
        if (navigation_load_status(load) != NAVIGATION_LOAD_PENDING) break;
        (void) navigation_load_pump(load, &quota);
    }
    bool loaded = load != NULL && finish_bounded(load, &quota);
    bool ok = loaded
        && navigation.performance.streaming_preview_visibility_checks != 0
        && navigation.performance.streaming_preview_visibility_skips != 0
        && navigation.performance.streaming_preview_visibility_nodes != 0
        && navigation.performance.progressive_layout_attempts == 0
        && navigation.performance.streaming_preview_attempts == 0
        && navigation.performance.streaming_preview_paints == 0
        && navigation.page.loaded;
    if (!ok) {
        fprintf(stderr,
                "empty-prefix lexbor=%d init=%d replay=%d generation=%llu "
                "loaded=%d cancelled=%d session-generation=%llu "
                "visibility=%zu/%zu/%zu "
                "layout-attempts=%zu preview=%zu/%zu status=%d error=\"%s\"\n",
                lexbor_installed, navigation_initialized, replay_started,
                (unsigned long long) generation,
                loaded, navigation.cancelled,
                (unsigned long long) navigation.generation,
                navigation.performance.streaming_preview_visibility_skips,
                navigation.performance.streaming_preview_visibility_checks,
                navigation.performance.streaming_preview_visibility_nodes,
                navigation.performance.progressive_layout_attempts,
                navigation.performance.streaming_preview_paints,
                navigation.performance.streaming_preview_attempts,
                load == NULL ? -1 : (int) navigation_load_status(load),
                navigation.last_error);
    }
    navigation_load_destroy(load);
    if (ready) fetch_trace_end();
    if (lexbor_installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

typedef struct {
    size_t paints;
    bool first_before_load;
    bool script_ran_at_first;
    /* Decline every preview, as the PSP compositor does a frame of one
       colour, and count the attempts. */
    bool decline;
    size_t declined;
} SlotPreviewProbe;

static bool capture_slot_preview(void *opaque, NavigationSession *candidate,
                                 const LayoutDocument *layout)
{
    SlotPreviewProbe *probe = opaque;
    if (probe == NULL || candidate == NULL) return false;
    if (layout == NULL) return true;
    if (probe->decline) {
        probe->declined++;
        return false;
    }
    if (probe->paints++ == 0) {
        probe->first_before_load = !candidate->page.loaded;
        for (size_t i = 0; i < layout->node_box_count; i++) {
            size_t length = 0;
            if (document_attribute(layout->node_boxes[i].node,
                                   "data-script-ran", &length) != NULL)
                probe->script_ran_at_first = true;
        }
    }
    return layout->count != 0;
}

/* One document of fixtures/http-preview-slot-screens, streamed 64 bytes at
   a time. True when it loaded, with *painted telling whether a streamed
   preview painted before the load finished (and before the deferred
   script ran). */
static bool run_slot_preview_case(const char *path, bool decline,
                                  bool *painted, size_t *declined)
{
    *painted = false;
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    SlotPreviewProbe probe = {.decline = decline};
    char error[256] = {0};
    bool ready = lexbor_installed
        && navigation_init(&navigation, &budget, 4)
        && navigation_set_progressive_paint_hook(
               &navigation, capture_slot_preview, &probe)
        && fetch_trace_replay_begin_response_keyed(
               TILEFINCH_TEST_SOURCE_DIR
                   "/fixtures/http-preview-slot-screens",
               error, sizeof(error));
    if (ready) {
        navigation_enable_scripts(&navigation, 3 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 32 * 1024, 16 * 1024, 1000);
        navigation_enable_external_resources(
            &navigation, 2, 32 * 1024, 16 * 1024,
            2, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
        navigation_set_stream_delivery(&navigation, 64, 0, 0, 0, 0, 0);
    }
    char url[128];
    snprintf(url, sizeof(url), "https://preview-slots.test%s", path);
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    NavigationLoad *load = ready ? navigation_load_begin_url(
        &navigation, generation, url, 65536, 1000, 480,
        NULL, NULL, true) : NULL;
    NavigationLoadQuota quota = {
        .fetch = {
            .maximum_body_callbacks = 1,
            .maximum_body_bytes = 64,
            .maximum_time_us = 10000
        },
        .maximum_parser_body_bytes = 64,
        .maximum_parser_time_us = 10000
    };
    for (size_t i = 0; load != NULL && i < 1024; i++) {
        if (navigation_load_status(load) != NAVIGATION_LOAD_PENDING) break;
        (void) navigation_load_pump(load, &quota);
    }
    /* The 640-story document takes more finish slices than
       finish_bounded allows. */
    for (size_t i = 0; load != NULL && i < 256
         && navigation_load_status(load) != NAVIGATION_LOAD_SUCCEEDED; i++) {
        NavigationLoadStatus status = navigation_load_status(load);
        if (status != NAVIGATION_LOAD_READY_TO_FINISH
            && status != NAVIGATION_LOAD_FINALIZING) break;
        (void) navigation_load_finish(load, &quota);
    }
    bool loaded = load != NULL
        && navigation_load_status(load) == NAVIGATION_LOAD_SUCCEEDED
        && navigation.page.loaded;
    size_t streamed = navigation.performance.streaming_preview_paints;
    *painted = streamed != 0 && probe.first_before_load
        && !probe.script_ran_at_first;
    if (declined != NULL) *declined = probe.declined;
    bool script_ran = navigation.page.document.html != NULL
        && document_attribute(
               lxb_dom_interface_node(lxb_html_document_body_element(
                   navigation.page.document.html)),
               "data-script-ran", &(size_t) {0}) != NULL;
    bool ok = loaded && (strcmp(path, "/masthead") != 0 || script_ran);
    if (!ok || getenv("TILEFINCH_TEST_VERBOSE") != NULL) {
        fprintf(stderr,
                "slot-preview %s loaded=%d script=%d paints=%zu streamed=%zu "
                "empty=%zu attempts=%zu first-before-load=%d "
                "script-at-first=%d declined=%zu error=\"%s\"\n",
                path, loaded, script_ran, probe.paints, streamed,
                navigation.performance.streaming_preview_empty_raster_skips,
                navigation.performance.streaming_preview_attempts,
                probe.first_before_load, probe.script_ran_at_first,
                probe.declined, navigation.last_error);
    }
    navigation_load_destroy(load);
    if (ready) fetch_trace_end();
    if (lexbor_installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

/* A first screen of image slots above the text paints as a streamed
   preview, before the deferred script runs (bbc.com/news showed the
   loading screen until 43 deferred scripts had run). First screens that
   would be blank until their images arrive, or whose only slot is a
   tracking pixel, still wait. */
static bool test_streaming_preview_slot_first_screen(void)
{
    static const struct {
        const char *path;
        bool paints;
    } cases[] = {
        /* Inline-SVG logo in a bordered masthead, a grey band, text below
           the screen, a deferred script. */
        { "/masthead", true },
        /* The same masthead with 640 stories below it. */
        { "/masthead-long", true },
        /* Image slots on grey placeholder boxes. */
        { "/placeholder-grid", true },
        /* A background image on a coloured block: an undecoded background
           image lays out no slot, and a fill alone is not content. */
        { "/colour-hero", false },
        /* A screen-sized image slot on the bare page background. */
        { "/hero", false },
        { "/lazy", false },
        /* A grid of image slots on the bare page background. */
        { "/grid", false },
        /* A background image with no background colour. */
        { "/background", false },
        /* The only other paint is visibility:hidden. */
        { "/hidden-band", false },
        /* A 1x1 tracking pixel above a grey band. */
        { "/pixel", false },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        bool painted = false;
        if (!run_slot_preview_case(cases[i].path, false, &painted, NULL))
            return false;
        if (painted != cases[i].paints) {
            fprintf(stderr, "slot-preview %s painted=%d, expected %d\n",
                    cases[i].path, painted, cases[i].paints);
            return false;
        }
    }
    /* A compositor that declines the slots-only screen (night mode turns
       the masthead and band one colour) must not get the same screen laid
       out again at every response chunk: the stream waits for more
       rendering elements as for an empty preview. */
    bool painted = false;
    size_t declined = 0;
    if (!run_slot_preview_case("/masthead-long", true, &painted, &declined))
        return false;
    if (declined == 0 || declined > 8) {
        fprintf(stderr, "slot-preview /masthead-long declined %zu times, "
                "expected 1 to 8\n", declined);
        return false;
    }
    return true;
}

static bool test_streaming_stylesheet_continuation_converges(void)
{
    StreamingFinalSnapshot continued = {0};
    StreamingFinalSnapshot rebuilt = {0};
    bool captured = capture_streaming_final_snapshot(false, &continued)
        && capture_streaming_final_snapshot(true, &rebuilt);
    (void) unsetenv("TILEFINCH_DISABLE_STYLESHEET_CONTINUATION");
    bool equivalent = captured
        && continued.stylesheet_build_count <= rebuilt.stylesheet_build_count
        && continued.frame_hash == rebuilt.frame_hash
        && continued.command_count == rebuilt.command_count
        && continued.node_box_count == rebuilt.node_box_count
        && continued.stylesheet_rule_count == rebuilt.stylesheet_rule_count
        && continued.document_node_count == rebuilt.document_node_count
        && continued.layout_height == rebuilt.layout_height;
    if (!equivalent) {
        fprintf(stderr,
                "stream convergence captured=%d hash=%llx/%llx "
                "commands=%zu/%zu boxes=%zu/%zu rules=%zu/%zu "
                "nodes=%zu/%zu height=%d/%d continuation=%zu/%zu "
                "builds=%zu/%zu\n",
                captured,
                (unsigned long long) continued.frame_hash,
                (unsigned long long) rebuilt.frame_hash,
                continued.command_count, rebuilt.command_count,
                continued.node_box_count, rebuilt.node_box_count,
                continued.stylesheet_rule_count,
                rebuilt.stylesheet_rule_count,
                continued.document_node_count, rebuilt.document_node_count,
                continued.layout_height, rebuilt.layout_height,
                continued.continuation_count, rebuilt.continuation_count,
                continued.stylesheet_build_count,
                rebuilt.stylesheet_build_count);
    }
    return equivalent;
}

static bool viewport_after_stylesheet_replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-viewport-after-stylesheet",
        error, sizeof(error));
}

static uint32_t layout_text_color(const LayoutDocument *layout,
                                  const char *text)
{
    size_t length = strlen(text);
    for (size_t i = 0; layout != NULL && i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (command->type == DRAW_TEXT && command->text_length == length
            && memcmp(command->text, text, length) == 0) {
            return command->color;
        }
    }
    return UINT32_MAX;
}

/* A parser-blocking script after a large external stylesheet. Its sheet
   is prepared across parser pumps, each bounded by the parser's time quota,
   instead of inside the one pump that feeds the script's end tag; the
   sheet is parsed in slices. The script and the committed page must see
   exactly the cascade the in-checkpoint build gives (the A/B switch). */
typedef struct {
    bool ok;
    char summary[128];
    uint32_t tail_color;
    size_t rules;
    size_t prepared;
    size_t abandoned;
    size_t prepare_pumps;
    size_t style_progress_advances;
    size_t pumps;
} SlicedStylesheetRun;

static SlicedStylesheetRun run_sliced_stylesheet_fixture(
    bool prepare, const char *fixture, const char *url, const char *text)
{
    SlicedStylesheetRun run = {0};
    if (!prepare) (void) setenv("TILEFINCH_DISABLE_STYLESHEET_PREPARE", "1", 1);
    Budget budget;
    budget_init(&budget, 32 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    char error[256] = {0};
    bool ready = lexbor_installed
        && navigation_init(&navigation, &budget, 4)
        && fetch_trace_replay_begin(
               fixture, error, sizeof(error));
    if (ready) {
        navigation_enable_scripts(&navigation, 3 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 32 * 1024, 16 * 1024, 1000);
        navigation_enable_external_resources(
            &navigation, 2, 256 * 1024, 128 * 1024,
            2, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    NavigationLoad *load = ready ? navigation_load_begin_url(
        &navigation, generation, url, 4096, 1000, 480, NULL, NULL, true)
        : NULL;
    /* A one-microsecond parser quota: every preparation pump takes one
       step, and a sliced parse one rule. */
    NavigationLoadQuota quota = {
        .fetch = {
            .maximum_body_callbacks = 1,
            .maximum_body_bytes = 512,
            .maximum_time_us = 1
        },
        .maximum_parser_body_bytes = 512,
        .maximum_parser_time_us = 1
    };
    for (size_t i = 0; load != NULL && i < 100000; i++) {
        if (navigation_load_status(load) != NAVIGATION_LOAD_PENDING) break;
        NavigationLoadMetrics before = {0}, after = {0};
        (void) navigation_load_metrics(load, &before);
        size_t prepared_before =
            navigation.performance.blocking_stylesheet_prepare_pumps;
        (void) navigation_load_pump(load, &quota);
        (void) navigation_load_metrics(load, &after);
        if (navigation.performance.blocking_stylesheet_prepare_pumps
                != prepared_before
            && after.body_bytes == before.body_bytes
            && after.stream.downloaded_bytes == before.stream.downloaded_bytes
            && after.progress_units != before.progress_units)
            run.style_progress_advances++;
        run.pumps++;
    }
    bool loaded = load != NULL && finish_bounded(load, &quota);
    run.ok = loaded && navigation.page.loaded;
    snprintf(run.summary, sizeof(run.summary), "%s",
             navigation.page.script_result.summary);
    run.tail_color = loaded
        ? layout_text_color(&navigation.page.layout, text)
        : UINT32_MAX;
    run.rules = navigation.page.stylesheet.count;
    run.prepared = navigation.performance.blocking_stylesheet_prepared;
    run.abandoned =
        navigation.performance.blocking_stylesheet_prepare_abandoned;
    run.prepare_pumps =
        navigation.performance.blocking_stylesheet_prepare_pumps;
    navigation_load_destroy(load);
    if (ready) fetch_trace_end();
    if (lexbor_installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    run.ok = run.ok && clean;
    (void) unsetenv("TILEFINCH_DISABLE_STYLESHEET_PREPARE");
    return run;
}

static SlicedStylesheetRun run_sliced_stylesheet_load(bool prepare)
{
    return run_sliced_stylesheet_fixture(
        prepare, TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-sliced-stylesheet",
        "https://sliced-sheet.test/document", "tail");
}

/* Two external sheets set the same property on the same element; the
   first is large enough to be parsed in slices. The second must still win
   (document order), for the parser-blocking script after both and for the
   committed page, exactly as with the in-checkpoint build. */
static bool test_sliced_stylesheet_keeps_document_order(void)
{
    static const char fixture[] =
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-sliced-stylesheet-order";
    static const char url[] = "https://sliced-order.test/document";
    SlicedStylesheetRun sliced =
        run_sliced_stylesheet_fixture(true, fixture, url, "probe");
    SlicedStylesheetRun whole =
        run_sliced_stylesheet_fixture(false, fixture, url, "probe");
    bool ok = sliced.ok && whole.ok
        && strcmp(sliced.summary, "probe:rgb(34, 34, 34)") == 0
        && strcmp(whole.summary, sliced.summary) == 0
        && sliced.tail_color == 0x222222u
        && whole.tail_color == 0x222222u
        && sliced.rules == whole.rules
        && sliced.abandoned == 0;
    if (!ok) {
        fprintf(stderr,
                "sliced-order ok=%d/%d summary=\"%s\"/\"%s\" "
                "color=%06x/%06x rules=%zu/%zu prepared=%zu abandoned=%zu "
                "prepare-pumps=%zu\n",
                sliced.ok, whole.ok, sliced.summary, whole.summary,
                (unsigned) sliced.tail_color, (unsigned) whole.tail_color,
                sliced.rules, whole.rules, sliced.prepared, sliced.abandoned,
                sliced.prepare_pumps);
    }
    return ok;
}

static bool test_parser_blocking_stylesheet_prepared_in_slices(void)
{
    SlicedStylesheetRun sliced = run_sliced_stylesheet_load(true);
    SlicedStylesheetRun whole = run_sliced_stylesheet_load(false);
    bool ok = sliced.ok && whole.ok
        && strcmp(sliced.summary, whole.summary) == 0
        && strcmp(sliced.summary,
                  "root:rgb(64, 80, 96) tail:rgb(16, 32, 48)") == 0
        && sliced.tail_color == whole.tail_color
        && sliced.tail_color == 0x102030u
        && sliced.rules == whole.rules
        && sliced.abandoned == 0
        && whole.prepared == 0 && whole.prepare_pumps == 0;
    if (!ok) {
        fprintf(stderr,
                "sliced-stylesheet ok=%d/%d summary=\"%s\"/\"%s\" "
                "tail=%06x/%06x rules=%zu/%zu prepared=%zu/%zu "
                "abandoned=%zu prepare-pumps=%zu/%zu pumps=%zu/%zu\n",
                sliced.ok, whole.ok, sliced.summary, whole.summary,
                (unsigned) sliced.tail_color, (unsigned) whole.tail_color,
                sliced.rules, whole.rules, sliced.prepared, whole.prepared,
                sliced.abandoned, sliced.prepare_pumps, whole.prepare_pumps,
                sliced.pumps, whole.pumps);
    }
    return ok;
}

/* A parser-blocking script before the first stylesheet compiles the
   streaming sheet against the legacy layout width; a <meta name=viewport>
   parsed later moves the viewport to the device width.  The committed
   page must answer media queries for the committed viewport rather than
   continue the stale prefix. */
static bool test_streaming_stylesheet_follows_late_viewport(void)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = lexbor_installed
        && navigation_init(&navigation, &budget, 4)
        && viewport_after_stylesheet_replay_begin();
    if (ready) {
        navigation_enable_scripts(&navigation, 3 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 32 * 1024, 16 * 1024, 1000);
        navigation_enable_external_resources(
            &navigation, 2, 32 * 1024, 16 * 1024,
            2, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
        navigation_set_stream_delivery(
            &navigation, 64, 0, 0, 0, 0, 0);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    NavigationLoad *load = ready ? navigation_load_begin_url(
        &navigation, generation,
        "https://viewport-order.test/document",
        4096, 1000, 480, NULL, NULL, true) : NULL;
    NavigationLoadQuota quota = {
        .fetch = {
            .maximum_body_callbacks = 1,
            .maximum_body_bytes = 64,
            .maximum_time_us = 10000
        },
        .maximum_parser_body_bytes = 64,
        .maximum_parser_time_us = 10000
    };
    for (size_t i = 0; load != NULL && i < 128; i++) {
        NavigationLoadStatus status = navigation_load_status(load);
        if (status != NAVIGATION_LOAD_PENDING) break;
        (void) navigation_load_pump(load, &quota);
    }
    bool loaded = load != NULL && finish_bounded(load, &quota);
    uint32_t color = loaded
        ? layout_text_color(&navigation.page.layout, "viewport")
        : UINT32_MAX;
    bool ok = loaded && navigation.page.loaded
        && navigation.viewport.css_width == 480
        && navigation.page.stylesheet.viewport_width == 480
        && navigation.performance.blocking_stylesheet_viewport_rebuilds == 0
        && navigation.performance.blocking_script_sample_count >= 1
        && color == 0x112233u
        && strcmp(navigation.page.script_result.summary, "viewport:480") == 0;
    if (!ok) {
        fprintf(stderr,
                "viewport-after-stylesheet loaded=%d page=%d viewport=%d "
                "sheet=%dx%d rebuilds=%zu samples=%zu color=%06x "
                "summary=\"%s\" status=%d error=\"%s\"\n",
                loaded, navigation.page.loaded,
                navigation.viewport.css_width,
                navigation.page.stylesheet.viewport_width,
                navigation.page.stylesheet.viewport_height,
                navigation.performance.blocking_stylesheet_viewport_rebuilds,
                navigation.performance.blocking_script_sample_count,
                (unsigned) color, navigation.page.script_result.summary,
                load == NULL ? -1 : (int) navigation_load_status(load),
                navigation.last_error);
    }
    navigation_load_destroy(load);
    if (ready) fetch_trace_end();
    if (lexbor_installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

/* How the parser-script stage stops in a script-refusal load. */
typedef enum {
    SCRIPT_REFUSAL_MUTATION,
    SCRIPT_REFUSAL_TIME
} ScriptRefusalKind;

typedef struct {
    uint64_t frame_hash;
    uint64_t layout_digest;
    size_t command_count;
    size_t node_box_count;
    size_t rules;
    int layout_height;
    int sheet_viewport_width;
    size_t adoptions;
    size_t commit_continuations;
    size_t mutation_refusals;
    size_t time_breakers;
    uint32_t probe_color;
    uint32_t tone_color;
} ScriptRefusalSnapshot;

/* Every draw command of the page, not only the first screen's pixels. */
static uint64_t script_refusal_layout_digest(const LayoutDocument *layout)
{
    uint64_t hash = UINT64_C(1469598103934665603);
    for (size_t i = 0; i < layout->count; i++) {
        const DrawCommand *c = &layout->commands[i];
        int64_t fields[] = {
            c->type, c->x, c->y, c->width, c->height, (int64_t) c->color,
            c->radius, c->font_size, c->font_weight, c->opacity_scale
        };
        const unsigned char *bytes = (const unsigned char *) fields;
        for (size_t b = 0; b < sizeof(fields); b++)
            hash = (hash ^ bytes[b]) * UINT64_C(1099511628211);
        for (size_t b = 0; c->type == DRAW_TEXT && c->text != NULL
             && b < c->text_length; b++)
            hash = (hash ^ (unsigned char) c->text[b])
                * UINT64_C(1099511628211);
    }
    return hash;
}

/* cnn.com's shape at a smaller scale: a <style> compiled at the legacy
   width by an early parser-blocking script, then a <meta name=viewport>,
   2,000 rules, a late <link>, a second parser-blocking script, and a body
   <style> after it. The parser-script stage stops at the second script,
   after its stylesheet checkpoint. */
static bool capture_script_refusal_load(ScriptRefusalKind kind,
                                        bool disable_continuation,
                                        ScriptRefusalSnapshot *snapshot)
{
    enum { FRAME_WIDTH = 480, FRAME_HEIGHT = 272 };
    memset(snapshot, 0, sizeof(*snapshot));
    if (disable_continuation
        ? setenv("TILEFINCH_DISABLE_STYLESHEET_CONTINUATION", "1", 1) != 0
        : unsetenv("TILEFINCH_DISABLE_STYLESHEET_CONTINUATION") != 0)
        return false;
    char error[256] = {0};
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    TileCache cache = {0};
    uint16_t *frame = NULL;
    bool ready = lexbor_installed
        && navigation_init(&navigation, &budget, 4)
        && fetch_trace_replay_begin(
               TILEFINCH_TEST_SOURCE_DIR
               "/fixtures/http-stream-sheet-script-refusal",
               error, sizeof(error));
    if (ready) {
        navigation_enable_scripts(&navigation, 3 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 32 * 1024, 16 * 1024, 1000);
        navigation_enable_external_resources(
            &navigation, 2, 256 * 1024, 16 * 1024,
            2, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
        navigation_set_stream_delivery(
            &navigation, 512, 0, 0, 0, 0, 0);
        if (kind == SCRIPT_REFUSAL_TIME) {
            /* Each author turn counts 10 ms against a 15 ms stage: the
               breaker trips after the second script's turn. */
            navigation_test_set_parser_script_stage_elapsed_us(10000u);
            navigation_test_set_parser_script_stage_time_limit_us(15000u);
        }
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    NavigationLoad *load = ready ? navigation_load_begin_url(
        &navigation, generation, "https://script-refusal.test/document",
        256 * 1024, 1000, FRAME_WIDTH, NULL, NULL, true) : NULL;
    NavigationLoadQuota quota = {
        .fetch = {
            .maximum_body_callbacks = 1,
            .maximum_body_bytes = 512,
            .maximum_time_us = 10000
        },
        .maximum_parser_body_bytes = 512,
        .maximum_parser_time_us = 10000
    };
    bool armed = false;
    for (size_t i = 0; load != NULL && i < 4096; i++) {
        if (navigation_load_status(load) != NAVIGATION_LOAD_PENDING) break;
        /* The second build is the sheet at the meta viewport's width,
           at the second script: that script's mutation checkpoint, the
           next one, is refused. */
        if (kind == SCRIPT_REFUSAL_MUTATION && !armed
            && navigation.performance.blocking_stylesheet_prepare_pumps != 0) {
            navigation_test_refuse_next_parser_checkpoint(
                NAVIGATION_TEST_PARSER_CHECKPOINT_MUTATION);
            armed = true;
        }
        (void) navigation_load_pump(load, &quota);
    }
    for (size_t i = 0; load != NULL && i < 256
         && navigation_load_status(load) != NAVIGATION_LOAD_SUCCEEDED; i++) {
        NavigationLoadStatus status = navigation_load_status(load);
        if (status != NAVIGATION_LOAD_READY_TO_FINISH
            && status != NAVIGATION_LOAD_FINALIZING) break;
        (void) navigation_load_finish(load, &quota);
    }
    navigation_test_refuse_next_parser_checkpoint(
        NAVIGATION_TEST_PARSER_CHECKPOINT_NONE);
    navigation_test_set_parser_script_stage_elapsed_us(0u);
    navigation_test_set_parser_script_stage_time_limit_us(0u);
    bool loaded = load != NULL
        && navigation_load_status(load) == NAVIGATION_LOAD_SUCCEEDED
        && navigation.page.loaded;
    size_t frame_pixels = (size_t) FRAME_WIDTH * FRAME_HEIGHT;
    frame = loaded
        ? budget_malloc(&budget, frame_pixels * sizeof(*frame)) : NULL;
    bool rendered = frame != NULL
        && tile_cache_init(&cache, &budget, &navigation.page.layout, 4)
        && tile_cache_set_frame(&cache, frame, frame_pixels)
        && tile_cache_render_frame(
               &cache, 0, FRAME_WIDTH, FRAME_HEIGHT, NULL);
    if (rendered) {
        const LayoutDocument *layout = &navigation.page.layout;
        const NavigationPerformance *performance = &navigation.performance;
        snapshot->frame_hash = hash_frame_pixels(frame, frame_pixels);
        snapshot->layout_digest = script_refusal_layout_digest(layout);
        snapshot->command_count = layout->count;
        snapshot->node_box_count = layout->node_box_count;
        snapshot->rules = navigation.page.stylesheet.count;
        snapshot->layout_height = layout->height;
        snapshot->sheet_viewport_width =
            navigation.page.stylesheet.viewport_width;
        snapshot->adoptions = performance->blocking_stylesheet_adoptions;
        snapshot->commit_continuations =
            performance->blocking_stylesheet_commit_continuations;
        snapshot->mutation_refusals =
            performance->parser_checkpoint_mutation_refusals;
        snapshot->time_breakers =
            performance->parser_script_stage_time_breakers;
        snapshot->probe_color = layout_text_color(layout, "probe");
        snapshot->tone_color = layout_text_color(layout, "tone");
    }
    if (!rendered)
        fprintf(stderr, "script refusal load kind=%d disabled=%d ready=%d "
                "loaded=%d status=%d error=\"%s\" trace=\"%s\"\n",
                (int) kind, disable_continuation, ready, loaded,
                load == NULL ? -1 : (int) navigation_load_status(load),
                navigation.last_error, error);
    tile_cache_destroy(&cache);
    budget_free(&budget, frame);
    navigation_load_destroy(load);
    if (ready) fetch_trace_end();
    if (lexbor_installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return rendered && clean;
}

/* A parser-script refusal after the streaming sheet compiled (cnn.com: a
   mutation checkpoint over its time limit) leaves that sheet to commit,
   which appends the body <style> that followed and adopts it instead of
   compiling every rule again. The page must be exactly the page a fresh
   commit-time compile gives (the continuation switched off: the stream
   then never appends, so commit builds the whole sheet). */
static bool test_streaming_sheet_survives_script_refusal(void)
{
    static const ScriptRefusalKind kinds[] = {
        SCRIPT_REFUSAL_MUTATION, SCRIPT_REFUSAL_TIME
    };
    bool all_ok = true;
    for (size_t k = 0; k < sizeof(kinds) / sizeof(kinds[0]); k++) {
        ScriptRefusalSnapshot adopted = {0}, fresh = {0};
        bool captured =
            capture_script_refusal_load(kinds[k], false, &adopted)
            && capture_script_refusal_load(kinds[k], true, &fresh);
        (void) unsetenv("TILEFINCH_DISABLE_STYLESHEET_CONTINUATION");
        bool refused = kinds[k] == SCRIPT_REFUSAL_MUTATION
            ? adopted.mutation_refusals == 1 && fresh.mutation_refusals == 1
            : adopted.time_breakers == 1 && fresh.time_breakers == 1;
        bool ok = captured && refused
            && adopted.frame_hash == fresh.frame_hash
            && adopted.layout_digest == fresh.layout_digest
            && adopted.command_count == fresh.command_count
            && adopted.node_box_count == fresh.node_box_count
            && adopted.rules == fresh.rules && adopted.rules > 2000
            && adopted.layout_height == fresh.layout_height
            && adopted.sheet_viewport_width == 480
            && fresh.sheet_viewport_width == 480
            && adopted.probe_color == 0x112233u
            && adopted.tone_color == 0xfedcbau;
        if (!ok) {
            fprintf(stderr,
                    "script refusal kind=%d captured=%d refused=%d "
                    "adoptions=%zu/%zu commit-appends=%zu/%zu "
                    "hash=%016llx/%016llx digest=%016llx/%016llx "
                    "commands=%zu/%zu boxes=%zu/%zu rules=%zu/%zu "
                    "height=%d/%d viewport=%d/%d probe=%06x tone=%06x\n",
                    (int) kinds[k], captured, refused,
                    adopted.adoptions, fresh.adoptions,
                    adopted.commit_continuations, fresh.commit_continuations,
                    (unsigned long long) adopted.frame_hash,
                    (unsigned long long) fresh.frame_hash,
                    (unsigned long long) adopted.layout_digest,
                    (unsigned long long) fresh.layout_digest,
                    adopted.command_count, fresh.command_count,
                    adopted.node_box_count, fresh.node_box_count,
                    adopted.rules, fresh.rules,
                    adopted.layout_height, fresh.layout_height,
                    adopted.sheet_viewport_width,
                    fresh.sheet_viewport_width,
                    (unsigned) adopted.probe_color,
                    (unsigned) adopted.tone_color);
        }
        all_ok = all_ok && ok;
    }
    return all_ok;
}

static bool test_streaming_preview_rejects_incomplete_external_css(void)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    ProgressivePreviewProbe probe = {0};
    bool ready = lexbor_installed
        && navigation_init(&navigation, &budget, 4)
        && navigation_set_progressive_paint_hook(
               &navigation, capture_progressive_preview, &probe)
        && streaming_preview_css_failure_replay_begin();
    if (ready) {
        navigation_enable_scripts(&navigation, 3 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 32 * 1024, 16 * 1024, 1000);
        navigation_enable_external_resources(
            &navigation, 2, 32 * 1024, 16 * 1024,
            2, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
        navigation_set_stream_delivery(
            &navigation, 64, 0, 0, 0, 0, 0);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    NavigationLoad *load = ready ? navigation_load_begin_url(
        &navigation, generation,
        "https://stream-preview.test/failure-document",
        4096, 1000, 480, NULL, NULL, true) : NULL;
    NavigationLoadQuota quota = {
        .fetch = {
            .maximum_body_callbacks = 1,
            .maximum_body_bytes = 64,
            .maximum_time_us = 10000
        },
        .maximum_parser_body_bytes = 64,
        .maximum_parser_time_us = 10000
    };
    for (size_t i = 0; load != NULL && i < 128; i++) {
        NavigationLoadStatus status = navigation_load_status(load);
        if (status != NAVIGATION_LOAD_PENDING) break;
        (void) navigation_load_pump(load, &quota);
    }
    bool loaded = load != NULL && finish_bounded(load, &quota);
    bool ok = loaded && probe.calls == 0
        && navigation.performance.streaming_preview_style_refresh_attempts
             == 1
        && navigation.performance.streaming_preview_style_refreshes == 0
        && navigation.performance.streaming_preview_style_refresh_failures
             == 1
        && navigation.performance.streaming_preview_paints == 0
        && navigation.performance.partial_paints == 0
        && navigation.page.loaded;
    if (!ok) {
        fprintf(stderr,
                "stream-preview-css-failure loaded=%d calls=%zu "
                "refresh=%zu/%zu failures=%zu paints=%zu partial=%zu "
                "status=%d error=\"%s\"\n",
                loaded, probe.calls,
                navigation.performance.streaming_preview_style_refreshes,
                navigation.performance.streaming_preview_style_refresh_attempts,
                navigation.performance.streaming_preview_style_refresh_failures,
                navigation.performance.streaming_preview_paints,
                navigation.performance.partial_paints,
                load == NULL ? -1 : (int) navigation_load_status(load),
                navigation.last_error);
    }
    navigation_load_destroy(load);
    if (ready) fetch_trace_end();
    if (lexbor_installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_streaming_preview_cancel_is_transient(void)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    ProgressivePreviewProbe probe = {0};
    bool ready = lexbor_installed
        && navigation_init(&navigation, &budget, 2)
        && navigation_set_progressive_paint_hook(
               &navigation, capture_progressive_preview, &probe)
        && streaming_preview_replay_begin();
    if (ready) {
        navigation_enable_scripts(&navigation, 3 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 32 * 1024, 16 * 1024, 1000);
        navigation_enable_external_resources(
            &navigation, 2, 32 * 1024, 16 * 1024,
            2, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
        navigation_set_stream_delivery(
            &navigation, 64, 0, 0, 0, 0, 0);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    NavigationLoad *load = ready ? navigation_load_begin_url(
        &navigation, generation,
        "https://stream-preview.test/document", 4096, 1000, 480,
        NULL, NULL, true) : NULL;
    NavigationLoadQuota quota = {
        .fetch = {
            .maximum_body_callbacks = 1,
            .maximum_body_bytes = 64,
            .maximum_time_us = 10000
        },
        .maximum_parser_body_bytes = 64,
        .maximum_parser_time_us = 10000
    };
    for (size_t i = 0; load != NULL && probe.calls == 0 && i < 128; i++) {
        if (navigation_load_pump(load, &quota)
            != NAVIGATION_LOAD_PENDING) break;
    }
    bool previewed = load != NULL && probe.calls == 1
        && navigation_load_status(load) == NAVIGATION_LOAD_PENDING
        && !navigation.page.loaded;
    if (previewed) {
        navigation_load_cancel(load, "test cancellation after preview");
    }
    bool ok = previewed
        && navigation_load_status(load) == NAVIGATION_LOAD_CANCELLED
        && !navigation.page.loaded
        && navigation.history_count == 0
        && navigation.performance.streaming_preview_paints == 1
        && navigation.performance.partial_paints == 1;
    navigation_load_destroy(load);
    if (ready) fetch_trace_end();
    if (lexbor_installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool finish_bounded(NavigationLoad *load,
                           const NavigationLoadQuota *quota)
{
    for (size_t i = 0; load != NULL && i < 8; i++) {
        NavigationLoadStatus status = navigation_load_status(load);
        if (status == NAVIGATION_LOAD_SUCCEEDED) return true;
        if (status != NAVIGATION_LOAD_READY_TO_FINISH
            && status != NAVIGATION_LOAD_FINALIZING) return false;
        if (navigation_load_finish(load, quota)) {
            return navigation_load_status(load)
                == NAVIGATION_LOAD_SUCCEEDED;
        }
    }
    return false;
}

static bool critical_ch_replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-critical-ch", error,
        sizeof(error));
}

static bool persisted_client_hint_replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-client-hint-persisted",
        error, sizeof(error));
}

static bool redirected_critical_ch_replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-critical-ch-redirect", error,
        sizeof(error));
}

static bool preload_stall_replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-preload-stall", error,
        sizeof(error));
}

static bool script_preload_replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-script-preload", error,
        sizeof(error));
}

static bool dynamic_style_stream_replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-dynamic-style-stream",
        error, sizeof(error));
}

static bool header_cookie_viewport_replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-header-cookie-viewport",
        error, sizeof(error));
}

static bool put_stylesheet_cache(BrowserSession *browser,
                                 const char *document_url, const char *url,
                                 const unsigned char *css, size_t length)
{
    if (browser == NULL || document_url == NULL || url == NULL
        || css == NULL || length == 0) return false;
    unsigned char *copy = budget_malloc(browser->budget, length);
    if (copy == NULL) return false;
    memcpy(copy, css, length);
    BrowserSharedBody *body = browser_shared_body_take(
        browser->budget, copy, length);
    if (body == NULL) {
        budget_free(browser->budget, copy);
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
        .final_same_origin = tilefinch_url_same_origin(document_url, url),
        .cors_validated = tilefinch_url_same_origin(document_url, url)
    };
    bool stored = browser_session_cache_put_http_shared_resource(
            browser, url, body, NULL, NULL, "text/css", "immutable", NULL,
            0, &context, &grant)
        && browser_session_cache_set_resource_response_provenance(
            browser, url, &context, url, "");
    browser_shared_body_release(body);
    return stored;
}

typedef struct {
    const char *document_url;
    const char *stylesheet_url;
    const char *html;
    const char *css;
    const char *response_referrer_policy;
    const char *stylesheet_request_referrer;
    const char *stylesheet_request_policy;
    bool non_user_navigation;
} ReferrerNavigationReplay;

static uint64_t referrer_navigation_body_hash(
    const char *data, size_t length)
{
    uint64_t value = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < length; i++) {
        value ^= (unsigned char) data[i];
        value *= UINT64_C(1099511628211);
    }
    return value;
}

static bool write_referrer_navigation_replay(
    char directory[128], const ReferrerNavigationReplay *fixture)
{
    if (fixture == NULL || fixture->document_url == NULL
        || fixture->stylesheet_url == NULL || fixture->html == NULL
        || fixture->css == NULL
        || fixture->response_referrer_policy == NULL
        || fixture->stylesheet_request_policy == NULL) return false;
    snprintf(directory, 128, "%s", "/tmp/tilefinch-nav-referrer-XXXXXX");
    if (mkdtemp(directory) == NULL) return false;
    char body_path[192], meta_path[192];
    bool ok = true;
    for (size_t i = 0; ok && i < 2; i++) {
        const char *body_data = i == 0 ? fixture->html : fixture->css;
        size_t body_length = strlen(body_data);
        ok = snprintf(body_path, sizeof(body_path), "%s/%04zu.body",
                      directory, i) > 0
            && snprintf(meta_path, sizeof(meta_path), "%s/%04zu.meta",
                        directory, i) > 0;
        FILE *body = ok ? fopen(body_path, "wb") : NULL;
        bool body_written = body != NULL
            && fwrite(body_data, 1, body_length, body) == body_length;
        bool body_closed = body != NULL && fclose(body) == 0;
        if (!body_written || !body_closed) {
            ok = false;
            break;
        }
        FILE *meta = fopen(meta_path, "wb");
        if (meta == NULL) {
            ok = false;
            break;
        }
        if (i == 0) {
            ok = fprintf(
                meta,
                "psp-http-trace=3\nmethod=GET\nurl=%s\nsuccess=1\n"
                "async-delay-pumps=0\nexternal-cancel=0\n"
                "transport-timeout=0\nerror=\nrequest-body-length=0\n"
                "request-body-hash=cbf29ce484222325\n"
                "request-cookie-bytes=0\nrequest-has-cf-clearance=0\n"
                "request-extra-header-bytes=0\n"
                "request-send-client-hints=0\n"
                "request-send-low-client-hints=1\n"
                "request-sec-fetch-user=%u\nrequest-upgrade-insecure=1\n"
                "status=200\nlength=%zu\neffective-url=%s\n"
                "content-type=text/html; charset=utf-8\netag=\n"
                "last-modified=\ncf-mitigated=\naccept-ch=\ncritical-ch=\n"
                "server=fixture\ncf-ray=\nresponse-header-count=2\n"
                "set-cookie-count=0\n"
                "response-header-0=content-type: text/html; charset=utf-8\n"
                "response-header-1=referrer-policy: %s\n",
                fixture->document_url, !fixture->non_user_navigation,
                body_length, fixture->document_url,
                fixture->response_referrer_policy) > 0;
        } else {
            ok = fprintf(
                meta,
                "psp-http-trace=10\ncookie-values=redacted\n"
                "method=GET\nurl=%s\nlogical-request-url=%s\nsuccess=1\n"
                "async-delay-pumps=0\nexternal-cancel=0\n"
                "transport-timeout=0\nredirect-origin-tainted=0\n"
                "error=\nrequest-body-length=0\n"
                "request-body-hash=cbf29ce484222325\n"
                "request-content-type=\nrequest-cookie-bytes=0\n"
                "request-has-cf-clearance=0\n"
                "request-extra-header-bytes=0\n"
                "request-extra-header-shape=\n"
                "request-allow-http-errors=0\n"
                "request-enforce-cors=0\n"
                "request-redirect-same-origin-only=0\n"
                "request-cors-cached-response-validated=0\n"
                "request-if-none-match=\nrequest-if-modified-since=\n"
                "request-referer=%s\nrequest-origin=\n"
                "request-accept=text/css,*/*;q=0.1\n"
                "request-sec-fetch-dest=style\n"
                "request-sec-fetch-mode=no-cors\n"
                "request-sec-fetch-site=cross-site\n"
                "request-send-client-hints=0\n"
                "request-client-hint-tokens=\n"
                "request-client-hint-origin=\n"
                "request-send-low-client-hints=0\n"
                "request-sec-fetch-user=0\nrequest-upgrade-insecure=0\n"
                "request-user-agent=" TILEFINCH_BROWSER_USER_AGENT "\n"
                "request-diagnostic-mobile-safari=0\n"
                "request-credentials=0\n"
                "request-credential-origin=%s\n"
                "request-initiator-url=%s\n"
                "request-referrer-source=%s\n"
                "request-referrer-policy=%s\n"
                "status=200\nlength=%zu\nresponse-body-hash=%016llx\n"
                "effective-url=%s\ncontent-type=text/css\netag=\n"
                "last-modified=\ncf-mitigated=\naccept-ch=\ncritical-ch=\n"
                "server=fixture\ncf-ray=\n"
                "response-referrer-policy-metadata-valid=1\n"
                "response-referrer-policy-present=0\n"
                "response-referrer-policy=\n"
                "response-security-headers-truncated=0\n"
                "response-header-count=2\n"
                "set-cookie-count=0\n"
                "response-header-0=content-type: text/css\n"
                "response-header-1=cache-control: max-age=3600\n",
                fixture->stylesheet_url, fixture->stylesheet_url,
                fixture->stylesheet_request_referrer == NULL
                    ? "" : fixture->stylesheet_request_referrer,
                fixture->document_url, fixture->document_url,
                fixture->document_url, fixture->stylesheet_request_policy,
                body_length,
                (unsigned long long) referrer_navigation_body_hash(
                    body_data, body_length),
                fixture->stylesheet_url) > 0;
        }
        ok = fclose(meta) == 0 && ok;
    }
    char clock_path[192];
    if (ok && snprintf(clock_path, sizeof(clock_path), "%s/trace.meta",
                       directory) > 0) {
        FILE *clock = fopen(clock_path, "wb");
        ok = clock != NULL
            && fprintf(clock,
                       "psp-http-trace-clock=1\norigin-ms=1000\n") > 0
            && fclose(clock) == 0;
    } else {
        ok = false;
    }
    return ok;
}

static void remove_referrer_navigation_replay(const char *directory)
{
    char path[192];
    for (size_t i = 0; i < 2; i++) {
        if (snprintf(path, sizeof(path), "%s/%04zu.body", directory, i)
                > 0) (void) unlink(path);
        if (snprintf(path, sizeof(path), "%s/%04zu.meta", directory, i)
                > 0) (void) unlink(path);
    }
    if (snprintf(path, sizeof(path), "%s/trace.meta", directory) > 0) {
        (void) unlink(path);
    }
    (void) rmdir(directory);
}

static bool test_parser_scripts_see_requested_fragment(void)
{
    ReferrerNavigationReplay fixture = {
        .document_url = "https://fragment.test/document",
        .stylesheet_url = "https://unused.test/style.css",
        .html = "<!doctype html><head><script>globalThis.initialHash=location.hash"
                "</script></head><body><p>Fragment navigation</p>",
        .css = "", .response_referrer_policy = "",
        .stylesheet_request_policy = ""
    };
    char directory[128] = {0}, error[256] = {0};
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 4)
        && write_referrer_navigation_replay(directory, &fixture)
        && fetch_trace_replay_begin(directory, error, sizeof(error));
    if (ready) {
        navigation_enable_scripts(&navigation, 4 * MIB, 1000);
        navigation_enable_document_scripts(&navigation, 4, 64 * 1024,
                                            32 * 1024, 1000);
    }
    bool loaded = ready && navigation_load_url(&navigation,
        navigation_begin(&navigation),
        "https://fragment.test/document#section=12/34.5/67.8",
        4096, 1000, 480, NULL, NULL, true);
    ScriptResult result = {0};
    bool ok = loaded && navigation.page.runtime != NULL
        && script_runtime_evaluate_diagnostic(navigation.page.runtime,
            "pocSummary=String(initialHash==='#section=12/34.5/67.8'"
            "&&location.hash===initialHash)", "<initial-fragment>", &result)
        && strcmp(result.summary, "true") == 0;
    if (!ok) fprintf(stderr, "initial fragment: loaded=%d summary=%s error=%s %s\n",
                     loaded, result.summary, result.error, navigation.last_error);
    if (ready) fetch_trace_end();
    if (installed) navigation_destroy(&navigation);
    ok = budget.current == 0 && ok;
    if (installed) ok = budget_uninstall_lexbor(&budget) && ok;
    if (directory[0]) remove_referrer_navigation_replay(directory);
    return ok;
}

/* Many stylesheet sources: body <style> blocks, each followed by a
   parser-blocking script that reads the computed style the blocks so far
   give one element (per-component templates do this). The ready sheet
   grows by continuation, a block at a time; every script and the
   committed page must see the cascade a whole-sheet build gives. */
typedef struct {
    bool ok;
    char summary[128];
    uint32_t probe_color;
    size_t builds;
    size_t continuations;
    size_t fallbacks;
    size_t abandoned;
    /* Preparations abandoned in a pump that left no ready sheet behind. */
    size_t abandoned_released;
} ManyStylesheetRun;

/* A head script builds the (empty) sheet before the first source. Block i
   of `styles` sets the probe to rgb(0, i >> 8, i & 255), counting from 1;
   a checking script follows every `per_script` blocks and the last. */
static char *many_stylesheet_document(size_t styles, size_t per_script)
{
    size_t capacity = 1024u + styles * 96u;
    char *html = malloc(capacity);
    if (html == NULL) return NULL;
    size_t used = (size_t) snprintf(
        html, capacity,
        "<!doctype html><title>Many styles</title><script>"
        "globalThis.seen=0;globalThis.wrong=0;"
        "globalThis.check=function(b){var c=getComputedStyle("
        "document.querySelector('.probe')).color;seen++;"
        "if(c!=='rgb(0, '+(b>>8)+', '+(b&255)+')')wrong++;"
        "pocSummary='seen='+seen+' wrong='+wrong+' last='+c}"
        "</script><body><p class=\"probe\">probe</p>");
    for (size_t i = 1; i <= styles && used < capacity; i++) {
        used += (size_t) snprintf(
            html + used, capacity - used,
            "<style>.probe{color:rgb(0,%zu,%zu)}</style>", i >> 8, i & 255u);
        if ((i % per_script == 0 || i == styles) && used < capacity)
            used += (size_t) snprintf(html + used, capacity - used,
                                      "<script>check(%zu)</script>", i);
    }
    if (used >= capacity) {
        free(html);
        return NULL;
    }
    return html;
}

static ManyStylesheetRun run_many_stylesheet_load(
    size_t styles, size_t per_script, bool prepare)
{
    ManyStylesheetRun run = {0};
    char *html = many_stylesheet_document(styles, per_script);
    ReferrerNavigationReplay fixture = {
        .document_url = "https://many-styles.test/document",
        .stylesheet_url = "https://unused.test/style.css",
        .html = html, .css = "", .response_referrer_policy = "",
        .stylesheet_request_policy = ""
    };
    if (!prepare) (void) setenv("TILEFINCH_DISABLE_STYLESHEET_PREPARE", "1", 1);
    char directory[128] = {0}, error[256] = {0};
    Budget budget;
    budget_init(&budget, 32 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = html != NULL && lexbor_installed
        && navigation_init(&navigation, &budget, 4)
        && write_referrer_navigation_replay(directory, &fixture)
        && fetch_trace_replay_begin(directory, error, sizeof(error));
    if (ready) {
        navigation_enable_scripts(&navigation, 3 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 1024, 256 * 1024, 64 * 1024, 1000);
        navigation_enable_external_resources(
            &navigation, 2, 256 * 1024, 128 * 1024,
            2, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    NavigationLoad *load = ready ? navigation_load_begin_url(
        &navigation, generation, fixture.document_url, 256 * 1024, 1000,
        480, NULL, NULL, true) : NULL;
    /* A one-microsecond parser quota: every preparation pump takes one
       step. */
    NavigationLoadQuota quota = {
        .fetch = {
            .maximum_body_callbacks = 1,
            .maximum_body_bytes = 512,
            .maximum_time_us = 1
        },
        .maximum_parser_body_bytes = 512,
        .maximum_parser_time_us = 1
    };
    for (size_t i = 0; load != NULL && i < 200000; i++) {
        if (navigation_load_status(load) != NAVIGATION_LOAD_PENDING) break;
        size_t abandoned_before =
            navigation.performance.blocking_stylesheet_prepare_abandoned;
        (void) navigation_load_pump(load, &quota);
        if (navigation.performance.blocking_stylesheet_prepare_abandoned
                != abandoned_before
            && !navigation_test_load_blocking_stylesheet_ready(load))
            run.abandoned_released++;
    }
    /* The commit itself is not under test: finish it in one go. */
    bool loaded = load != NULL && finish_bounded(load, NULL);
    run.ok = loaded && navigation.page.loaded;
    snprintf(run.summary, sizeof(run.summary), "%s",
             navigation.page.script_result.summary);
    run.probe_color = loaded
        ? layout_text_color(&navigation.page.layout, "probe") : UINT32_MAX;
    run.builds = navigation.performance.blocking_stylesheet_builds;
    run.continuations =
        navigation.performance.blocking_stylesheet_continuations;
    run.fallbacks =
        navigation.performance.blocking_stylesheet_continuation_fallbacks;
    run.abandoned =
        navigation.performance.blocking_stylesheet_prepare_abandoned;
    if (!run.ok)
        fprintf(stderr, "many-styles load: status=%d error=\"%s\" %s\n",
                load == NULL ? -1 : (int) navigation_load_status(load),
                navigation.last_error, error);
    navigation_load_destroy(load);
    if (ready) fetch_trace_end();
    if (lexbor_installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    run.ok = run.ok && clean;
    if (directory[0]) remove_referrer_navigation_replay(directory);
    free(html);
    (void) unsetenv("TILEFINCH_DISABLE_STYLESHEET_PREPARE");
    return run;
}

static void report_many_stylesheet_run(const char *name,
                                       const ManyStylesheetRun *run)
{
    fprintf(stderr,
            "%s ok=%d summary=\"%s\" color=%06x builds=%zu "
            "continuations=%zu fallbacks=%zu abandoned=%zu released=%zu\n",
            name, run->ok, run->summary, (unsigned) run->probe_color,
            run->builds, run->continuations, run->fallbacks, run->abandoned,
            run->abandoned_released);
}

/* A hundred sources, each followed by a script: the sheet grows by one
   continuation per script, not a rebuild per script past the first 64. */
static bool test_many_body_styles_continue_the_blocking_sheet(void)
{
    ManyStylesheetRun run = run_many_stylesheet_load(100, 1, true);
    bool ok = run.ok
        && strcmp(run.summary, "seen=100 wrong=0 last=rgb(0, 0, 100)") == 0
        && run.probe_color == 0x000064u
        && run.builds <= 2 && run.abandoned == 0 && run.fallbacks == 0
        && run.continuations >= 90;
    if (!ok) report_many_stylesheet_run("many-body-styles", &run);
    return ok;
}

/* Past the 512 sources the continuation tracks, each changed checkpoint
   rebuilds; the preparation that finds the overflow leaves the ready sheet
   to the checkpoint instead of destroying it. (A script after every four
   blocks: a document runs at most 256 scripts.) */
static bool test_stylesheet_overflow_keeps_the_ready_sheet(void)
{
    ManyStylesheetRun run = run_many_stylesheet_load(520, 4, true);
    bool ok = run.ok
        && strcmp(run.summary, "seen=130 wrong=0 last=rgb(0, 2, 8)") == 0
        && run.probe_color == 0x000208u
        && run.abandoned_released == 0
        && run.builds <= 2 + (520 - 512) / 4 && run.fallbacks == 0
        && run.continuations >= 120;
    if (!ok) report_many_stylesheet_run("stylesheet-overflow", &run);
    return ok;
}

/* More new sources at one checkpoint than one append takes: the prepared
   append takes them in runs; the checkpoint itself (preparation off)
   rebuilds. Both give the whole cascade. */
static bool test_long_stylesheet_suffix_keeps_the_cascade(void)
{
    ManyStylesheetRun prepared = run_many_stylesheet_load(70, 70, true);
    ManyStylesheetRun checkpoint = run_many_stylesheet_load(70, 70, false);
    static const char expected[] = "seen=1 wrong=0 last=rgb(0, 0, 70)";
    bool ok = prepared.ok && checkpoint.ok
        && strcmp(prepared.summary, expected) == 0
        && strcmp(checkpoint.summary, expected) == 0
        && prepared.probe_color == 0x000046u
        && checkpoint.probe_color == 0x000046u
        && prepared.builds == 1 && prepared.abandoned == 0
        && prepared.fallbacks == 0
        && checkpoint.builds <= 2;
    if (!ok) {
        report_many_stylesheet_run("long-suffix prepared", &prepared);
        report_many_stylesheet_run("long-suffix checkpoint", &checkpoint);
    }
    return ok;
}

/* The PSP stall watchdog's counter. Once the transport has delivered the
   document, progress_units stops while the parser works through it;
   parser_progress_units moves with every byte parsed and script run, so a
   watchdog fed both keeps the load alive where progress_units alone
   would cancel it. */
static bool test_parser_progress_moves_after_delivery(void)
{
    char html[2048];
    size_t used = (size_t) snprintf(
        html, sizeof(html),
        "<!doctype html><title>Parser progress</title>"
        "<script>globalThis.n=0</script><body>");
    for (size_t i = 0; i < 16 && used < sizeof(html); i++)
        used += (size_t) snprintf(html + used, sizeof(html) - used,
                                  "<script>n++</script><p>line</p>");
    if (used >= sizeof(html) - 64) return false;
    snprintf(html + used, sizeof(html) - used,
             "<script>pocSummary='n='+n</script>");
    ReferrerNavigationReplay fixture = {
        .document_url = "https://parser-progress.test/document",
        .stylesheet_url = "https://unused.test/style.css",
        .html = html, .css = "", .response_referrer_policy = "",
        .stylesheet_request_policy = ""
    };
    char directory[128] = {0}, error[256] = {0};
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool lexbor_installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = lexbor_installed
        && navigation_init(&navigation, &budget, 4)
        && write_referrer_navigation_replay(directory, &fixture)
        && fetch_trace_replay_begin(directory, error, sizeof(error));
    if (ready) {
        navigation_enable_scripts(&navigation, 3 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 64, 32 * 1024, 16 * 1024, 1000);
    }
    uint64_t generation = ready ? navigation_begin(&navigation) : 0;
    NavigationLoad *load = ready ? navigation_load_begin_url(
        &navigation, generation, fixture.document_url, 64 * 1024, 1000,
        480, NULL, NULL, true) : NULL;
    /* The transport delivers the whole document at once; the parser takes
       it 32 bytes a pump. */
    NavigationLoadQuota quota = {
        .fetch = {
            .maximum_body_callbacks = 64,
            .maximum_body_bytes = 64 * 1024,
            .maximum_time_us = 1000000
        },
        .maximum_parser_body_bytes = 32,
        .maximum_parser_time_us = 1000000
    };
    /* Three seconds of PSP time per pump. */
    const uint64_t pump_us = 3000000u;
    PspNavigationWatchdog combined, transport_only;
    uint64_t now_us = 1000u;
    NavigationLoadMetrics metrics = {0};
    (void) navigation_load_metrics(load, &metrics);
    psp_navigation_watchdog_start(
        &combined, now_us,
        metrics.progress_units + metrics.parser_progress_units);
    psp_navigation_watchdog_start(&transport_only, now_us,
                                  metrics.progress_units);
    bool combined_expired = false, transport_only_expired = false;
    bool parser_went_back = false;
    size_t frozen_pumps = 0, parser_moved = 0;
    for (size_t i = 0; load != NULL && i < 50; i++) {
        if (navigation_load_status(load) != NAVIGATION_LOAD_PENDING) break;
        NavigationLoadMetrics before = {0}, after = {0};
        (void) navigation_load_metrics(load, &before);
        (void) navigation_load_pump(load, &quota);
        (void) navigation_load_metrics(load, &after);
        now_us += pump_us;
        if (after.parser_progress_units < before.parser_progress_units)
            parser_went_back = true;
        if (after.response_received
            && after.progress_units == before.progress_units) {
            frozen_pumps++;
            if (after.parser_progress_units > before.parser_progress_units)
                parser_moved++;
        }
        combined_expired = psp_navigation_watchdog_expired(
            &combined, now_us,
            after.progress_units + after.parser_progress_units)
            || combined_expired;
        transport_only_expired = psp_navigation_watchdog_expired(
            &transport_only, now_us, after.progress_units)
            || transport_only_expired;
    }
    bool loaded = load != NULL && finish_bounded(load, &quota);
    bool ok = loaded && navigation.page.loaded
        && strcmp(navigation.page.script_result.summary, "n=16") == 0
        && !parser_went_back && frozen_pumps >= 12
        && parser_moved + 2 >= frozen_pumps
        && transport_only_expired && !combined_expired;
    if (!ok)
        fprintf(stderr,
                "parser-progress loaded=%d summary=\"%s\" frozen=%zu "
                "moved=%zu back=%d expired=%d/%d error=\"%s\"\n",
                loaded, navigation.page.script_result.summary, frozen_pumps,
                parser_moved, parser_went_back, combined_expired,
                transport_only_expired, navigation.last_error);
    navigation_load_destroy(load);
    if (ready) fetch_trace_end();
    if (lexbor_installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0
        && budget_active_allocations(&budget, NULL) == 0
        && budget_categories_reconcile(&budget);
    if (lexbor_installed) clean = budget_uninstall_lexbor(&budget) && clean;
    if (directory[0]) remove_referrer_navigation_replay(directory);
    return ok && clean;
}

/* The memory rule at commit for an inline script near the realm's limit:
   the realm is stopped when the heap refused an allocation and, collected,
   it can obtain under 2 MiB (docs/engineering/SCRIPT_MEMORY.md,
   "Exhaustion"). The page fills its heap to about 200 KiB short of the
   limit in steps that never reach it (performance.memory reports the limit
   and use), then ends its script one of four ways: filling the rest until
   the heap refuses (stopped), letting go of what it held and asking for
   more than the limit (refused with room left once collected: kept), and a
   thrown null or "out of memory" string with no refusal (both kept: the
   page's own errors, however little room is left). */
static bool test_commit_stop_rule_needs_refusal_and_little_room(void)
{
    static const char fill[] =
        "<body><p>kept</p><script>"
        "globalThis.hold=[];const left=()=>{const m=performance.memory;"
        "return m.jsHeapSizeLimit-m.usedJSHeapSize};"
        "for(let i=0;i<4096;i++){const r=left();if(r<=200*1024)break;"
        "hold.push('ab'.repeat(Math.min(8192,(r-160*1024)/4|0)))}"
        "globalThis.leftAtEnd=left();";
    static const char *const endings[] = {
        "for(;;)hold.push(new Array(4096).fill(0))",
        "hold.length=0;globalThis.big=new Array(1<<22).fill(0)",
        "throw null",
        "throw 'out of memory'",
    };
    static const bool retired[] = { true, false, false, false };
    bool all_ok = true;
    for (size_t mode = 0; mode < sizeof(endings) / sizeof(endings[0]);
         mode++) {
        Budget budget;
        budget_init(&budget, 16 * MIB);
        bool installed = budget_install_lexbor(&budget);
        NavigationSession navigation = {0};
        bool ready = installed && navigation_init(&navigation, &budget, 4);
        if (ready) {
            /* The device realm. Once collected, the kept ending must leave
               more than the 2 MiB rule beside the resident bootstrap
               (about 2 MiB itself): a 4 MiB realm left under one 4 KiB
               arena step to spare. */
            navigation_enable_scripts(&navigation, 5 * MIB, 1000);
            navigation_enable_document_scripts(&navigation, 4, 64 * 1024,
                                                32 * 1024, 1000);
            /* No memory-pressure growth: the 5 MiB limit is the limit. */
            navigation.fixed_script_memory_limits = true;
        }
        char html[1024];
        int length = snprintf(html, sizeof(html), "%s%s</script></body>",
                              fill, endings[mode]);
        bool loaded = ready && length > 0 && (size_t) length < sizeof(html)
            && navigation_commit_html(&navigation,
                   navigation_begin(&navigation), "https://stop-rule.test/",
                   html, (size_t) length, 480, NULL, NULL, true);
        bool kept = navigation.page.runtime != NULL;
        /* In the null and string cases the realm is near its limit, so
           only the missing refusal keeps it. */
        bool near_limit = !kept || mode == 1
            || script_runtime_heap_available(navigation.page.runtime)
                   < 256u * 1024u;
        bool ok = loaded && kept == !retired[mode] && near_limit
            && (!retired[mode]
                || navigation.page.script_stop.reason
                       == NAVIGATION_SCRIPT_STOP_MEMORY);
        if (!ok)
            fprintf(stderr, "commit stop rule mode=%zu loaded=%d kept=%d "
                    "near=%d available=%zu error=%s\n", mode, loaded, kept,
                    near_limit, kept ? script_runtime_heap_available(
                        navigation.page.runtime) : 0,
                    navigation.page.script_result.error);
        if (installed) navigation_destroy(&navigation);
        ok = ok && budget.current == 0;
        if (installed) ok = budget_uninstall_lexbor(&budget) && ok;
        all_ok = all_ok && ok;
    }
    return all_ok;
}

/* Startup memory on the device-sized realm: the heap a committed page with
   one trivial inline script holds once collected: the resident bootstrap
   (test probes included) and what the commit made. The stop-rule test
   above runs at 5 MiB for its policy, which leaves this unchecked; at
   4 MiB it caught such growth by accident. Measured at 2,100,776 bytes on
   2026-11-20 (main a3d2b75a). The bound adds 32 KiB, about 1.5%: growth
   that size in the eager bootstrap or in what a commit makes trips it,
   while a few KiB of layout or allocator movement does not. Raise it only
   for growth that is meant, and say why here. */
#define STARTUP_MEMORY_MEASURED_BYTES 2100776u
#define STARTUP_MEMORY_LIMIT_BYTES \
    (STARTUP_MEMORY_MEASURED_BYTES + 32u * 1024u)
static bool test_commit_startup_memory_is_bounded(void)
{
    static const char html[] =
        "<body><p>kept</p><script>globalThis.started=1</script></body>";
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_enable_scripts(&navigation, 5 * MIB, 1000);
        navigation_enable_document_scripts(&navigation, 4, 64 * 1024,
                                            32 * 1024, 1000);
        navigation.fixed_script_memory_limits = true;
    }
    bool loaded = ready && navigation_commit_html(
        &navigation, navigation_begin(&navigation),
        "https://startup-memory.test/", html, sizeof(html) - 1u, 480, NULL,
        NULL, true);
    ScriptRuntime *runtime = navigation.page.runtime;
    size_t used = 0;
    if (loaded && runtime != NULL) {
        (void) script_runtime_collect_and_trim(runtime);
        used = script_runtime_heap_used(runtime);
    }
    printf("startup memory: used=%zu limit=%u\n", used,
           (unsigned) STARTUP_MEMORY_LIMIT_BYTES);
    bool ok = loaded && runtime != NULL && used != 0
        && used <= STARTUP_MEMORY_LIMIT_BYTES;
    if (!ok)
        fprintf(stderr, "startup memory loaded=%d runtime=%d used=%zu "
                "limit=%u error=%s\n", loaded, runtime != NULL, used,
                (unsigned) STARTUP_MEMORY_LIMIT_BYTES,
                navigation.page.script_result.error);
    if (installed) navigation_destroy(&navigation);
    ok = ok && budget.current == 0;
    if (installed) ok = budget_uninstall_lexbor(&budget) && ok;
    return ok;
}

/* After a promoted candidate session is moved, the realm's node-retirement
   observer must point at the new session: relocation updates an observer
   that is bound and leaves an unbound one unbound (navigation_load.c; a stale
   observer read the freed candidate when the layout reuse cache it was
   bound beside had been dropped under memory pressure). */
static void count_retirement(void *opaque, const lxb_dom_node_t *root)
{
    (void) root;
    (*(int *) opaque)++;
}

static bool test_node_retirement_observer_relocates(void)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    bool installed = budget_install_lexbor(&budget);
    NavigationSession navigation = {0};
    bool ready = installed && navigation_init(&navigation, &budget, 4);
    if (ready) {
        navigation_enable_scripts(&navigation, 4 * MIB, 1000);
        navigation_enable_document_scripts(&navigation, 4, 64 * 1024,
                                            32 * 1024, 1000);
    }
    static const char html[] = "<body><div id=gone><p>a</p></div>"
        "<script>globalThis.ready=1</script></body>";
    bool loaded = ready && navigation_commit_html(&navigation,
        navigation_begin(&navigation), "https://retire.test/", html,
        sizeof(html) - 1u, 480, NULL, NULL, true);
    ScriptRuntime *runtime = loaded ? navigation.page.runtime : NULL;
    int stale = 0, moved = 0;
    bool ok = runtime != NULL;
    if (ok) {
        /* unbound: relocation binds nothing */
        script_runtime_set_node_retirement_callback(runtime, NULL, NULL);
        script_runtime_relocate_node_retirement_opaque(runtime, &moved);
        ok = runtime->bridge.node_retirement == NULL
            && runtime->bridge.node_retirement_opaque == NULL;
        script_runtime_set_node_retirement_callback(runtime, count_retirement,
                                                    &stale);
        script_runtime_relocate_node_retirement_opaque(runtime, &moved);
        ScriptResult result = {0};
        ok = ok && script_runtime_evaluate_diagnostic(runtime,
            "document.getElementById('gone').remove()", "remove", &result);
        /* The removed subtree is retired once its wrappers are collected;
           collect now rather than wait for incidental garbage to cross
           the GC threshold. */
        if (ok) (void) script_runtime_gc_probe_us(runtime);
        for (unsigned tick = 0; ok && tick < 8 && moved == 0; tick++) {
            ScriptResult advance = {0};
            (void) script_runtime_evaluate_diagnostic(runtime,
                "void 0", "tick", &advance);
            (void) script_runtime_advance(runtime, 16, 4, &advance);
        }
        ok = ok && moved >= 1 && stale == 0;
        if (!ok) fprintf(stderr, "retirement observer: moved=%d stale=%d\n",
                         moved, stale);
        script_runtime_set_node_retirement_callback(runtime, NULL, NULL);
    }
    if (installed) navigation_destroy(&navigation);
    bool clean = budget.current == 0 && budget_categories_reconcile(&budget);
    if (installed) clean = budget_uninstall_lexbor(&budget) && clean;
    return ok && clean;
}

static bool test_runtime_navigation_releases_large_incumbent(void)
{
    bool all_ok = true;
    for (unsigned mode = 0; mode < 3 && all_ok; mode++) {
        ReferrerNavigationReplay fixture = {
            .document_url = "https://replacement.test/next",
            .stylesheet_url = "https://unused.test/style.css",
            .html = "<title>Replacement</title><body><button>Continue</button>",
            .css = "", .response_referrer_policy = "",
            .stylesheet_request_policy = "", .non_user_navigation = true
        };
        char directory[128] = {0}, error[256] = {0};
        Budget budget;
        budget_init(&budget, 16 * MIB);
        bool installed = budget_install_lexbor(&budget);
        NavigationSession navigation = {0};
        bool ready = installed && navigation_init(&navigation, &budget, 4)
            && write_referrer_navigation_replay(directory, &fixture)
            && fetch_trace_replay_begin(directory, error, sizeof(error));
        if (ready) {
            navigation_enable_scripts(&navigation, 8 * MIB, 1000);
            navigation_enable_document_scripts(&navigation, 4, 64 * 1024,
                                                32 * 1024, 1000);
        }
        static const char incumbent[] =
            "<title>Incumbent</title><body><button>Back</button>"
            "<script>globalThis.ready=1</script>";
        ready = ready && navigation_commit_html(
            &navigation, navigation_begin(&navigation),
            "https://replacement.test/previous", incumbent,
            sizeof(incumbent) - 1, 480, NULL, NULL, true);
        ScriptResult result = {0};
        ready = ready && script_runtime_evaluate_diagnostic(
            navigation.page.runtime,
            mode == 1
                ? "globalThis.retained=new Uint8Array(5*1024*1024);"
                  "setTimeout(function(){location.href='https://replacement.test/missing'},0)"
                : "globalThis.retained=new Uint8Array(5*1024*1024);"
                  "setTimeout(function(){location.href='https://replacement.test/next'},0)",
            "<runtime-replacement>", &result)
            && script_runtime_heap_used(navigation.page.runtime) >= 4 * MIB;
        size_t original_limit = budget.limit;
        if (ready) {
            /* The incumbent fits; its successor's first layout context does
               not. Releasing only the realm makes the replacement fit. */
            budget.limit = budget.current + 128 * 1024u;
            navigation.defer_script_navigation = mode == 2;
        }
        bool advanced = ready && navigation_advance_runtime(&navigation, 1, 8);
        budget.limit = original_limit;
        all_ok = ready && (mode == 0
            ? advanced && navigation.page.loaded
                && strcmp(navigation.page.document.title, "Replacement") == 0
            : mode == 1
                ? !advanced && navigation.page.loaded
                    && navigation.page.runtime == NULL
                    && strcmp(navigation.page.document.title, "Incumbent") == 0
                : advanced && navigation.page.runtime != NULL
                    && script_runtime_has_pending_navigation(navigation.page.runtime)
                    && strcmp(navigation.page.document.title, "Incumbent") == 0);
        if (!all_ok) fprintf(stderr,
            "runtime replacement mode=%u ready=%u advanced=%u runtime=%u error=%s\n",
            mode, ready, advanced, navigation.page.runtime != NULL,
            navigation.last_error);
        fetch_trace_end();
        if (installed) navigation_destroy(&navigation);
        all_ok = budget.current == 0 && budget_categories_reconcile(&budget)
            && all_ok;
        if (installed) all_ok = budget_uninstall_lexbor(&budget) && all_ok;
        if (directory[0] != '\0') remove_referrer_navigation_replay(directory);
    }
    return all_ok;
}

static bool test_resumable_initial_layout_pressure(void)
{
    char *html = malloc(256u * 1024u);
    if (html == NULL) return false;
    size_t length = (size_t) sprintf(html, "<style>");
    for (unsigned i = 0; i < 1800; i++)
        length += (size_t) sprintf(html + length,
            ".optional-%u{color:#234567;background-color:#abcdef}", i);
    length += (size_t) sprintf(html + length, "</style><body class='");
    for (unsigned i = 0; i < 1800; i++)
        length += (size_t) sprintf(html + length, "optional-%u ", i);
    length += (size_t) sprintf(html + length,
        "'><h1>Useful document</h1><button>Continue</button>");
    for (unsigned i = 0; i < 300; i++)
        length += (size_t) sprintf(html + length, "<i></i>");
    bool all_ok = true;
    for (unsigned mode = 0; mode < 4 && all_ok; mode++) {
        ReferrerNavigationReplay fixture = {
            .document_url = "https://layout-pressure.test/document",
            .stylesheet_url = "https://unused.test/style.css",
            .html = html, .css = "", .response_referrer_policy = "",
            .stylesheet_request_policy = ""
        };
        char directory[128] = {0}, error[256] = {0};
        Budget budget;
        budget_init(&budget, 16 * MIB);
        bool installed = budget_install_lexbor(&budget);
        NavigationSession navigation = {0};
        bool ready = installed && navigation_init(&navigation, &budget, 4)
            && write_referrer_navigation_replay(directory, &fixture)
            && fetch_trace_replay_begin(directory, error, sizeof(error));
        static const char incumbent[] =
            "<title>Retained document</title><body><button>Back</button>";
        ready = ready && navigation_commit_static_html(
            &navigation, navigation_begin(&navigation),
            "https://layout-pressure.test/previous", incumbent,
            sizeof(incumbent) - 1, 480, NULL, NULL, true);
        InitialLayoutPressure pressure = {
            .budget = &budget, .mode = mode, .resumable = true
        };
        TilefinchPlatformServices services = {
            .context = &pressure, .cooperate = clamp_initial_layout_budget
        };
        if (ready) tilefinch_platform_set_services(&services);
        bool loaded = ready && navigation_load_url(
            &navigation, navigation_begin(&navigation), fixture.document_url,
            256u * 1024u, 1000, 480, NULL, NULL, true);
        tilefinch_platform_set_services(NULL);
        budget_clear_failure_injection(&budget);
        tilefinch_test_faults()->refuse_next_layout_context = false;
        budget.limit = 16 * MIB;
        all_ok = pressure.clamped && (mode == 0
            ? loaded && navigation.page.loaded
                && navigation.performance.stylesheet_pressure_fallbacks == 1
                && navigation.page.layout.control_count == 1
            : !loaded && navigation.page.loaded
                && strcmp(navigation.page.document.title, "Retained document") == 0
                && (mode != 2 || pressure.cancelled));
        if (!all_ok) fprintf(stderr,
            "resumable pressure mode=%u loaded=%d clamped=%d error=%s\n",
            mode, loaded, pressure.clamped, navigation.last_error);
        if (ready) fetch_trace_end();
        if (installed) navigation_destroy(&navigation);
        all_ok = budget.current == 0 && budget_categories_reconcile(&budget)
            && all_ok;
        if (installed) all_ok = budget_uninstall_lexbor(&budget) && all_ok;
        if (directory[0] != '\0') remove_referrer_navigation_replay(directory);
    }
    free(html);
    return all_ok;
}

static bool module_swap_replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-module-swap",
        error, sizeof(error));
}

static bool critical_side_effect_absent(BrowserSession *browser)
{
    char cookies[4096] = {0};
    return browser_session_cookie_get(
               browser, "https://critical.test/document", cookies,
               sizeof(cookies))
        && strstr(cookies, "parser_side_effect_count=") == NULL;
}

static bool prior_page_at(NavigationSession *navigation, const char *url)
{
    static const char html[] =
        "<!doctype html><title>Prior</title><body>retained</body>";
    uint64_t generation = navigation_begin(navigation);
    return navigation_commit_html(
        navigation, generation, url, html,
        sizeof(html) - 1, 480, NULL, NULL, true);
}

static bool prior_page(NavigationSession *navigation)
{
    return prior_page_at(navigation, "https://prior.test/#old");
}

/* Navigation tests retain a single executable and shared fixture lifetime;
   these ordered units follow document, transaction, and runtime boundaries. */
#include "suites/navigation_document.inc"
#include "suites/navigation_image_retarget.inc"
#include "suites/navigation_transactions.inc"
#include "suites/navigation_sheet_reads.inc"
#include "suites/navigation_style_scope.inc"
#include "suites/navigation_svg_retarget.inc"
#include "suites/navigation_streaming.inc"
#include "suites/navigation_stream_growth.inc"
#include "suites/navigation_runtime.inc"
#include "suites/navigation_runner.inc"

/* Bodies of the browser engine's validation probes
   (browser_engine_probes.h): creation stage times and the completion,
   font batch, activation and Basic history lines of a PSP validation
   log. */
#define TF_PROBE_BODIES 1
#include "browser_engine_probes.h"

void tf_probe_browser_engine_create_begin(TfProbeBrowserEngineCreate *create)
{
    *create = (TfProbeBrowserEngineCreate) {0};
    create->started_us = tilefinch_platform_monotonic_time_us();
}

void tf_probe_browser_engine_create_mark(
    const TfProbeBrowserEngineCreate *create, uint64_t *stage_us)
{
    *stage_us = tilefinch_platform_monotonic_time_us() - create->started_us;
}

void tf_probe_browser_engine_create_finished(
    BrowserEngine *engine, const TfProbeBrowserEngineCreate *create)
{
    engine->creation_metrics = create->metrics;
}

void tf_probe_browser_engine_layout_completion(
    const BrowserEngine *engine, int completion, uint64_t started_us,
    bool awaited)
{
    char completion_message[160];
    snprintf(completion_message, sizeof(completion_message),
             "tilefinch-layout-completion: result=%d elapsed=%lluus "
             "limit=%d height=%d awaited=%d",
             completion,
             (unsigned long long) (tilefinch_platform_monotonic_time_us()
                                   - started_us),
             engine->navigation.page.layout.content_limit_y,
             engine->navigation.page.layout.height,
             awaited);
    tilefinch_platform_log_message(completion_message);
}

void tf_probe_browser_engine_font_batch_skipped(
    const BrowserEngine *engine, unsigned faces, size_t publication_limit)
{
    char message[160];
    snprintf(message, sizeof(message),
             "tilefinch-font-batch: skipped faces=0x%02x work=%zu limit=%zu",
             faces,
             engine->navigation.page.layout.layout_work_units,
             publication_limit);
    if (!engine->font_publication_guarded)
        tilefinch_platform_log_message(message);
}

void tf_probe_browser_engine_font_batch(
    unsigned faces, bool adopted, uint64_t started_us)
{
    char message[128];
    snprintf(message, sizeof(message),
             "tilefinch-font-batch: faces=0x%02x adopted=%d relayout=%lluus",
             faces, adopted,
             (unsigned long long) (tilefinch_platform_monotonic_time_us() - started_us));
    tilefinch_platform_log_message(message);
}

void tf_probe_browser_engine_activation_phases(
    uint64_t began_us, uint64_t dispatched_us)
{
    char activation_phases[160];
    snprintf(activation_phases, sizeof(activation_phases),
        "tilefinch-activation-phases: dispatch=%lluus finish=%lluus",
        (unsigned long long) (dispatched_us - began_us),
        (unsigned long long) (tilefinch_platform_monotonic_time_us() - dispatched_us));
    tilefinch_platform_log_message(activation_phases);
}

void tf_probe_browser_engine_basic_history_band(
    const BrowserEngine *engine, bool restoring_basic, bool history_band,
    const NavigationEntry *history)
{
    if (!restoring_basic) return;
    const NavigationSession *navigation = &engine->navigation;
    const BrowserHistoryView *saved = &engine->navigation_work.restore;
    const PageViewState *restore = &saved->state;
    char line[192];
    snprintf(line, sizeof(line),
             "tilefinch-basic-history-band: eligible=%u limit=%d "
             "nodes=%u saved=%d raw=%d controls=%u visible=%u focus=%d",
             history_band ? 1u : 0u, navigation->page.layout.content_limit_y,
             (unsigned) navigation->page.reader_analysis.extracted_nodes,
             restore->scroll_y, history == NULL ? 0 : history->scroll_y,
             (unsigned) saved->control_count, restore->basic_focus_visible,
             restore->focus_kind);
    tilefinch_platform_log_message(line);
}

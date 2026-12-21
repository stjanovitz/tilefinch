/* The browser engine's validation probes (src/tf_probe.h). The bodies are
   in browser_engine_probes.c, which only PSP validation builds compile. */
#ifndef TILEFINCH_BROWSER_ENGINE_PROBES_H
#define TILEFINCH_BROWSER_ENGINE_PROBES_H

#include "tf_probe.h"
#include "browser_engine_internal.h"

/* browser_engine_create: when each stage of creation finished, measured
   from the start. The engine keeps the finished record for
   browser_engine_creation_metrics(). */
typedef struct {
    uint64_t started_us;
    BrowserEngineCreationMetrics metrics;
} TfProbeBrowserEngineCreate;

void tf_probe_browser_engine_create_begin(TfProbeBrowserEngineCreate *create);
void tf_probe_browser_engine_create_mark(
    const TfProbeBrowserEngineCreate *create, uint64_t *stage_us);
void tf_probe_browser_engine_create_finished(
    BrowserEngine *engine, const TfProbeBrowserEngineCreate *create);

/* One idle pump of the optional layout completion. */
void tf_probe_browser_engine_layout_completion(
    const BrowserEngine *engine, int completion, uint64_t started_us,
    bool awaited);

/* Web font publication: a batch the layout work limit refused, and a
   batch that was adopted or rolled back. */
void tf_probe_browser_engine_font_batch_skipped(
    const BrowserEngine *engine, unsigned faces, size_t publication_limit);
void tf_probe_browser_engine_font_batch(
    unsigned faces, bool adopted, uint64_t started_us);

/* An activation: the time to dispatch it and the time to finish input. */
void tf_probe_browser_engine_activation_phases(
    uint64_t began_us, uint64_t dispatched_us);

/* A presentation change that restores a history entry in Basic view:
   whether the limited band was eligible, and what it was decided from. */
void tf_probe_browser_engine_basic_history_band(
    const BrowserEngine *engine, bool restoring_basic, bool history_band,
    const NavigationEntry *history);

#endif

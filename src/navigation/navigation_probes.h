/* Navigation's validation probes (src/tf_probe.h): the reports its load,
   mutation, relayout, dispatch and page-lifecycle steps make in a
   validation log. The bodies are in navigation_probes.c, which only PSP
   validation builds compile. */
#ifndef TILEFINCH_NAVIGATION_PROBES_H
#define TILEFINCH_NAVIGATION_PROBES_H

#include "navigation/navigation_internal.h"
#include "tf_probe.h"

/* A load built its candidate: where the time went, and its images. */
void tf_probe_navigation_candidate_built(
    const NavigationLoad *load, const NavigationSession *candidate,
    bool built);

/* One finalize step of a load took `elapsed` microseconds. */
void tf_probe_navigation_finalize_step(const NavigationLoad *load,
                                       uint64_t elapsed);

/* The script mutation journal a relayout is about to consume. */
void tf_probe_navigation_mutation_journal(
    const ScriptMutationJournal *mutations, bool full_rebuild);

/* What preparing layout reuse invalidated by matched token. */
void tf_probe_navigation_layout_invalidate(
    const LayoutReuseStats *before, const LayoutReuseStats *after);

/* Appended style sources were adopted without a stylesheet rebuild. */
void tf_probe_navigation_style_append(
    size_t appended_sources, size_t preload_count, size_t appended_total,
    const Stylesheet *sheet, bool lists_valid, bool context_changed);

/* A pointer release: its script dispatch and its settle. */
void tf_probe_navigation_pointer_phases(unsigned phase,
                                        uint64_t pointer_started,
                                        uint64_t pointer_dispatched);

/* What one layout build took from, and stored in, the reuse cache. */
void tf_probe_navigation_layout_reuse(const LayoutReuseStats *before,
                                      const LayoutReuseStats *after);

/* The verdict on a realm whose heap refused an allocation. */
void tf_probe_navigation_script_memory_assess(
    ScriptRuntime *runtime, const char *where, bool stop,
    size_t new_refusals, size_t obtainable, const uint8_t *kept_low);

/* A page's script realms are being stopped for memory. */
void tf_probe_navigation_script_memory_stop(NavigationSession *session);

/* An incremental relayout of a large page finished its build. */
void tf_probe_navigation_large_page_relayout(
    const NavigationSession *session, bool built, uint64_t started,
    const LayoutDocument *next);

/* The stamps of one incremental relayout, in order. */
void tf_probe_navigation_relayout_phases(
    uint64_t started, uint64_t relayout_prepared, uint64_t relayout_built,
    uint64_t relayout_transferred, uint64_t relayout_damaged,
    uint64_t relayout_destroyed, uint64_t events_started,
    uint64_t events_done);

#endif

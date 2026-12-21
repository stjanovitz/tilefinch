/* Bodies of navigation's validation probes (navigation_probes.h). */
#define TF_PROBE_BODIES 1
#include "navigation/navigation_probes.h"

#include <stdio.h>

void tf_probe_navigation_candidate_built(
    const NavigationLoad *load, const NavigationSession *candidate,
    bool built)
{
    char phase_message[320];
    snprintf(phase_message, sizeof(phase_message),
        "tilefinch-candidate-phases: built=%d layout-pending=%d "
        "script=%lluus style=%lluus resource=%lluus layout=%lluus "
        "runtime=%lluus counter-rules=%zu nodes=%zu "
        "css-commit=%lluus adopted=%zu commit-appends=%zu\n",
        built, load->layout_job != NULL,
        (unsigned long long) candidate->performance.script_us,
        (unsigned long long) candidate->performance.style_us,
        (unsigned long long) candidate->performance.resource_us,
        (unsigned long long) candidate->performance.layout_us,
        (unsigned long long) candidate->performance.runtime_us,
        candidate->page.stylesheet.count,
        candidate->page.document.node_count,
        (unsigned long long)
            candidate->performance.stylesheet_resource_us,
        candidate->performance.blocking_stylesheet_adoptions,
        candidate->performance
            .blocking_stylesheet_commit_continuations);
    tilefinch_platform_log_message(phase_message);
    snprintf(phase_message, sizeof(phase_message),
        "tilefinch-candidate-images: deferred=%zu runtime=%d attempted=%zu loaded=%zu "
        "traverse=%lluus node-style=%lluus pseudo-style=%lluus drain=%lluus "
        "prefilter=%zu/%zu",
        candidate->page.deferred_image_count, candidate->page.runtime != NULL,
        candidate->page.images.stats.attempted, candidate->page.images.stats.loaded,
        (unsigned long long) candidate->page.images.stats.traversal_us,
        (unsigned long long) candidate->page.images.stats.node_style_resolve_us,
        (unsigned long long) candidate->page.images.stats.pseudo_style_resolve_us,
        (unsigned long long) candidate->page.images.stats.drain_us,
        candidate->page.images.stats.discovery_prefilter_skips,
        candidate->page.images.stats.discovery_prefilter_checks);
    tilefinch_platform_log_message(phase_message);
}

void tf_probe_navigation_finalize_step(const NavigationLoad *load,
                                       uint64_t elapsed)
{
    if (elapsed >= UINT64_C(100000)) {
        char message[160];
        snprintf(message, sizeof(message),
            "tilefinch-finalize-step: next=%u elapsed=%lluus layout-pending=%d",
            (unsigned) load->finalize_phase, (unsigned long long) elapsed,
            load->layout_job != NULL);
        tilefinch_platform_log_message(message);
    }
}

void tf_probe_navigation_mutation_journal(
    const ScriptMutationJournal *mutations, bool full_rebuild)
{
    if (mutations != NULL && mutations->count != 0) {
        char message[240];
        size_t used = (size_t) snprintf(message, sizeof(message),
            "tilefinch-mutation-journal: full=%d records=%zu overflow=%d",
            (int) full_rebuild, mutations->count, (int) mutations->overflowed);
        for (size_t i = 0; i < mutations->count && used < sizeof(message) - 40u; i++) {
            const ScriptMutationRecord *record = &mutations->records[i];
            size_t name_length = 0;
            const char *name = record->node == NULL ? NULL
                : document_element_name(record->node, &name_length);
            used += (size_t) snprintf(message + used, sizeof(message) - used,
                " %d:%.*s:%s:%d/%u", (int) record->kind, (int) (name_length > 8 ? 8 : name_length),
                name == NULL ? "" : name, record->attribute,
                (int) record->changed_tokens_exact, (unsigned) record->changed_token_count);
        }
        tilefinch_platform_log_message(message);
    }
}

void tf_probe_navigation_layout_invalidate(
    const LayoutReuseStats *before, const LayoutReuseStats *after)
{
    if (after->matched_token_invalidations != before->matched_token_invalidations
        || after->matched_token_fallbacks != before->matched_token_fallbacks) {
        char message[160];
        snprintf(message, sizeof(message),
                 "tilefinch-layout-invalidate: token=%zu/%zu dropped=%zu "
                 "affected=%zu",
                 after->matched_token_invalidations
                     - before->matched_token_invalidations,
                 after->matched_token_fallbacks - before->matched_token_fallbacks,
                 after->matched_token_dropped - before->matched_token_dropped,
                 after->matched_token_affected_rules
                     - before->matched_token_affected_rules);
        tilefinch_platform_log_message(message);
    }
}

void tf_probe_navigation_style_append(
    size_t appended_sources, size_t preload_count, size_t appended_total,
    const Stylesheet *sheet, bool lists_valid, bool context_changed)
{
    {
        char message[160];
        snprintf(message, sizeof(message),
                 "tilefinch-style-append: sources=%zu preloads=%zu "
                 "rules=%zu/%zu lists=%d context-changed=%d",
                 appended_sources, preload_count, appended_total,
                 sheet->count, (int) lists_valid, (int) context_changed);
        tilefinch_platform_log_message(message);
    }
}

void tf_probe_navigation_pointer_phases(unsigned phase,
                                        uint64_t pointer_started,
                                        uint64_t pointer_dispatched)
{
    if (phase == 5u) {
        char pointer_phases[160];
        snprintf(pointer_phases, sizeof(pointer_phases),
            "tilefinch-pointer-phases: script=%lluus settle=%lluus",
            (unsigned long long) (pointer_dispatched - pointer_started),
            (unsigned long long) (navigation_now_us() - pointer_dispatched));
        tilefinch_platform_log_message(pointer_phases);
    }
}

void tf_probe_navigation_layout_reuse(const LayoutReuseStats *before,
                                      const LayoutReuseStats *after)
{
    if (after->matched_hits != before->matched_hits
        || after->matched_stores != before->matched_stores) {
        char message[160];
        snprintf(message, sizeof(message),
                 "tilefinch-layout-reuse: styles=%zu/%zu matched=%zu/%zu/%zu "
                 "retained=%zu",
                 after->style_hits - before->style_hits,
                 after->style_misses - before->style_misses,
                 after->matched_hits - before->matched_hits,
                 after->matched_misses - before->matched_misses,
                 after->matched_stores - before->matched_stores,
                 after->retained_bytes);
        tilefinch_platform_log_message(message);
    }
}

void tf_probe_navigation_script_memory_assess(
    ScriptRuntime *runtime, const char *where, bool stop,
    size_t new_refusals, size_t obtainable, const uint8_t *kept_low)
{
    {
        char message[200];
        snprintf(message, sizeof(message),
                 "tilefinch-script-memory-assess: where=%s verdict=%s "
                 "refusals=%zu obtainable=%zu available=%zu used=%zu "
                 "kept-low=%u",
                 where, stop ? "stop" : "keep", new_refusals, obtainable,
                 script_runtime_heap_available(runtime),
                 script_runtime_heap_used(runtime), (unsigned) *kept_low);
        tilefinch_platform_log_message(message);
    }
}

void tf_probe_navigation_script_memory_stop(NavigationSession *session)
{
    {
        ScriptHeapGrowth growth;
        script_runtime_heap_growth(session->page.runtime, &growth);
        char message[320];
        snprintf(message, sizeof(message),
                 "tilefinch-script-memory-stop: limit=%zu floor=%zu "
                 "raises=%zu refusals=%zu refused=%zu reason=%u "
                 "budget-free=%zu obtainable=%zu error=\"%.80s\"",
                 growth.limit, growth.floor, growth.raises, growth.refusals,
                 growth.refused_bytes, (unsigned) growth.refused_reason,
                 budget_remaining(session->budget),
                 script_runtime_heap_obtainable(session->page.runtime),
                 session->page.script_result.error);
        tilefinch_platform_log_message(message);
    }
}

void tf_probe_navigation_large_page_relayout(
    const NavigationSession *session, bool built, uint64_t started,
    const LayoutDocument *next)
{
    if (session->page.document.node_count > 8192) {
        printf("tilefinch-large-page-relayout: built=%d elapsed=%lluus "
            "flow=%lluus spatial=%lluus commands=%zu\n", built,
            (unsigned long long) (navigation_now_us() - started),
            (unsigned long long) next->performance.flow_us,
            (unsigned long long) next->performance.spatial_index_us,
            next->count);
    }
}

void tf_probe_navigation_relayout_phases(
    uint64_t started, uint64_t relayout_prepared, uint64_t relayout_built,
    uint64_t relayout_transferred, uint64_t relayout_damaged,
    uint64_t relayout_destroyed, uint64_t events_started,
    uint64_t events_done)
{
    char relayout_phases[256];
    snprintf(relayout_phases, sizeof(relayout_phases),
        "tilefinch-relayout-phases: prepare=%lluus build=%lluus transfer=%lluus damage=%lluus destroy=%lluus attach=%lluus events=%lluus",
        (unsigned long long) (relayout_prepared - started),
        (unsigned long long) (relayout_built - relayout_prepared),
        (unsigned long long) (relayout_transferred - relayout_built),
        (unsigned long long) (relayout_damaged - relayout_transferred),
        (unsigned long long) (relayout_destroyed - relayout_damaged),
        (unsigned long long) (events_started - relayout_destroyed),
        (unsigned long long) (events_done - events_started));
    tilefinch_platform_log_message(relayout_phases);
}

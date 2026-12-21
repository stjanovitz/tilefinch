/* Bodies of layout's validation probes (layout_probes.h): the slice,
   checkpoint, cost and phase lines of a PSP validation log. */
#define TF_PROBE_BODIES 1
#include "layout_probes.h"

#include "tilefinch/platform.h"

#include <stdio.h>

void tf_probe_layout_safe_point_clock_check(LayoutContext *context)
{
    context->safe_point_clock_checks++;
}

void tf_probe_layout_safe_point_time_yield(LayoutContext *context)
{
    context->safe_point_time_yields++;
}

void tf_probe_layout_longest_slice(const LayoutContext *context,
                                   uint64_t elapsed_us)
{
    if (elapsed_us > UINT64_C(33000)) {
        size_t name_length = 0, id_length = 0;
        const char *name = document_element_name(context->slice_last_node,
                                                  &name_length);
        const char *id = document_attribute(context->slice_last_node,
                                            "id", &id_length);
        char message[192];
        snprintf(message, sizeof(message),
            "tilefinch-layout-slow-slice: elapsed=%lluus units=%zu total=%zu node=%.*s id=%.*s",
            (unsigned long long) elapsed_us, context->slice_units,
            context->layout->layout_work_units,
            (int) (name_length > 24u ? 24u : name_length), name == NULL ? "" : name,
            (int) (id_length > 40u ? 40u : id_length), id == NULL ? "" : id);
        tilefinch_platform_log_message(message);
    }
}

void tf_probe_layout_slice_finished(LayoutContext *context,
                                    uint64_t elapsed_us)
{
    /* Stall attribution: the nodes a long slice spans. */
    if (elapsed_us >= UINT64_C(60000)) {
        size_t first_length = 0, last_length = 0, first_class_length = 0;
        const char *first = document_element_name(
            context->slice_first_node, &first_length);
        const char *last = document_element_name(
            context->slice_last_node, &last_length);
        const char *first_class = document_attribute(
            context->slice_first_node, "class", &first_class_length);
        char message[192];
        snprintf(message, sizeof(message),
            "tilefinch-layout-stall: elapsed=%lluus units=%zu "
            "from=%.*s.%.*s to=%.*s",
            (unsigned long long) elapsed_us, context->slice_units,
            (int) (first_length > 16u ? 16u : first_length),
            first == NULL ? "" : first,
            (int) (first_class_length > 32u ? 32u : first_class_length),
            first_class == NULL ? "" : first_class,
            (int) (last_length > 16u ? 16u : last_length),
            last == NULL ? "" : last);
        tilefinch_platform_log_message(message);
    }
    context->slice_first_node = context->slice_last_node;
}

void tf_probe_layout_build_finished(const LayoutDocument *layout,
                                    const LayoutContext *context,
                                    uint64_t build_active_us)
{
    char checkpoint_message[256];
    static bool clock_calibrated;
    if (!clock_calibrated) {
        clock_calibrated = true;
        uint64_t start = tilefinch_platform_monotonic_time_us();
        for (unsigned i = 0; i < 1024; i++)
            (void) tilefinch_platform_monotonic_time_ns();
        snprintf(checkpoint_message, sizeof(checkpoint_message),
            "tilefinch-layout-clock: calls=1024 elapsed=%lluus",
            (unsigned long long) (tilefinch_platform_monotonic_time_us()
                                  - start));
        tilefinch_platform_log_message(checkpoint_message);
    }
    snprintf(checkpoint_message, sizeof(checkpoint_message),
        "tilefinch-layout-checkpoints: work=%zu yields=%zu clock-checks=%zu "
        "time-yields=%zu profiled=%u cooperate=%lluus max-slice=%lluus",
        layout->layout_work_units, layout->cooperative_yields,
        context->safe_point_clock_checks, context->safe_point_time_yields,
        layout->performance.flow_phase_transitions != 0 ? 1u : 0u,
        (unsigned long long) layout->performance.flow_phase_us[LAYOUT_FLOW_COOPERATE],
        (unsigned long long) layout->max_work_slice_us);
    tilefinch_platform_log_message(checkpoint_message);
    printf("tilefinch-layout-cost: total=%lluus flow=%lluus "
        "styles=%llu/%llu counters=%zu commands=%zu\n",
        (unsigned long long) build_active_us,
        (unsigned long long) layout->performance.flow_us,
        (unsigned long long) context->style_cache_hits,
        (unsigned long long) context->style_cache_misses,
        context->counter_entry_count, layout->count);
}

void tf_probe_layout_job_phase(int next_phase, uint64_t elapsed_us,
                               const LayoutDocument *layout,
                               const LayoutContext *context)
{
    if (elapsed_us >= UINT64_C(100000)) {
        char message[256];
        snprintf(message, sizeof(message),
            "tilefinch-layout-phase: next=%d elapsed=%lluus "
            "commands=%zu counters=%zu work=%zu yields=%zu styles=%llu bidi=%lluus",
            next_phase,
            (unsigned long long) elapsed_us, layout->count,
            context == NULL ? 0 : context->counter_entry_count,
            layout->layout_work_units, layout->cooperative_yields,
            (unsigned long long) (context == NULL ? 0 : context->style_cache_misses),
            (unsigned long long) layout->performance.bidi_us);
        tilefinch_platform_log_message(message);
        if (layout->performance.flow_phase_transitions != 0) {
            const uint64_t *flow = layout->performance.flow_phase_us;
            snprintf(message, sizeof(message),
                "tilefinch-layout-phase-flow: other=%lluus style=%lluus pseudo=%lluus "
                "intrinsic=%lluus margin=%lluus inline=%lluus cooperate=%lluus",
                (unsigned long long) flow[LAYOUT_FLOW_OTHER],
                (unsigned long long) flow[LAYOUT_FLOW_STYLE],
                (unsigned long long) flow[LAYOUT_FLOW_PSEUDO],
                (unsigned long long) flow[LAYOUT_FLOW_INTRINSIC],
                (unsigned long long) flow[LAYOUT_FLOW_MARGIN],
                (unsigned long long) flow[LAYOUT_FLOW_INLINE],
                (unsigned long long) flow[LAYOUT_FLOW_COOPERATE]);
            tilefinch_platform_log_message(message);
        }
    }
}

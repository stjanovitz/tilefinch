/* Layout's validation probes (src/tf_probe.h). The bodies are in
   layout_probes.c, which only PSP validation builds compile. */
#ifndef TILEFINCH_LAYOUT_PROBES_H
#define TILEFINCH_LAYOUT_PROBES_H

#include "tf_probe.h"
#include "layout_internal.h"

/* layout_cooperate: the clock was read at a safe point, and a slice ended
   on time rather than on its node quota. */
void tf_probe_layout_safe_point_clock_check(LayoutContext *context);
void tf_probe_layout_safe_point_time_yield(LayoutContext *context);

/* layout_finish_work_slice: a slice that is the build's longest so far,
   then every finished slice (the stall line, and where the next begins). */
void tf_probe_layout_longest_slice(const LayoutContext *context,
                                   uint64_t elapsed_us);
void tf_probe_layout_slice_finished(LayoutContext *context,
                                    uint64_t elapsed_us);

/* A finished build's checkpoint and cost lines. */
void tf_probe_layout_build_finished(const LayoutDocument *layout,
                                    const LayoutContext *context,
                                    uint64_t build_active_us);

/* One resumable phase of a build job; `next_phase` is the phase the job
   moved to. */
void tf_probe_layout_job_phase(int next_phase, uint64_t elapsed_us,
                               const LayoutDocument *layout,
                               const LayoutContext *context);

#endif

/* Probes: validation reports kept out of engine functions.
 *
 * A PSP validation build (TILEFINCH_PSP_VALIDATION_LOG) reports what the
 * engine did: counts, durations, the state at a decision. The formatting
 * of a report and its before-and-after arithmetic do not belong between
 * the lines of the function being reported on. A probe is the one line
 * that stays there:
 *
 *     TF_PROBE(layout_slice_finished(context, elapsed_us));
 *
 * In a validation build that line calls
 * tf_probe_layout_slice_finished(context, elapsed_us), which is defined in a
 * file only validation builds compile. In every other build the
 * preprocessor removes the line: there is no call, no argument is
 * evaluated or even compiled, and the binary is the same as if the line
 * had never been written.
 *
 * Rules:
 *
 * - A probe observes. Its body may read whatever it is handed and may
 *   write only validation state: its own records, a field that exists
 *   only in validation builds, the log. The engine does the same work
 *   whether or not the probe runs. A validation switch that changes what
 *   the engine does is a knob, not a probe, and does not use this header.
 *
 * - Arguments are values and pointers already in scope. They are not
 *   evaluated outside validation builds, so an argument must have no side
 *   effect, and arithmetic on them belongs in the probe body.
 *
 * - A report that compares a value from before a step with one from after
 *   it keeps the earlier value in a local that exists only in validation
 *   builds. A snapshot is one value read where the step begins, a clock
 *   or a counter, with no side effect; the subtraction is in the body:
 *
 *       TF_PROBE_SNAPSHOT(uint64_t, began_us, clock_now_us());
 *       ... the step ...
 *       TF_PROBE(image_finish(pending, began_us));
 *
 *   When more than one value is kept, a probe fills a probe local whose
 *   type is declared with the probe's prototype:
 *
 *       TF_PROBE_LOCAL(TfProbeImageFinish, finish);
 *       TF_PROBE(image_finish_begin(&finish, candidate));
 *       ... the step ...
 *       TF_PROBE(image_finish_end(&finish, pending));
 *
 * - A count needs no body. A counter or mark that exists only in
 *   validation builds, a field or a static that only they declare, is
 *   written where the counted thing happens:
 *
 *       TF_PROBE_ADD(backend->trace_resets, 1);
 *       TF_PROBE_SET(chained, true);
 *
 *   Both vanish with their arguments like any probe. They are for
 *   validation state only: engine state is never written through one.
 *
 * - A probe body is named tf_probe_<owner>_<event> and lives in one of two
 *   places. A probes unit, named for its owner with `_probes.c` appended,
 *   is a translation unit that CMake lists for validation builds only; its
 *   prototypes are in a header of the same name, which the owner's units
 *   include unconditionally (the prototypes name nothing a shipping build
 *   lacks, and a prototype emits no code). When a body needs a type or a
 *   static that is private to one unit, it lives in a probes seam, named
 *   for that unit with `_probes` appended and the `.inc` suffix, which the
 *   unit includes once, after the definitions the bodies use:
 *
 *       #include TF_PROBE_SEAM("test_tf_probe_seam.inc")
 *
 *   Outside validation builds TF_PROBE_SEAM names this header instead,
 *   whose include guard makes the line a no-op, so the seam's text is
 *   never read. A seam's first line is `TF_PROBE_SEAM_BODIES;`, which
 *   fails the build if the seam is ever included any other way.
 *
 * - Probe files define TF_PROBE_BODIES before including this header. A
 *   build that compiles one without validation logging fails here instead
 *   of linking report code into a shipping image.
 *
 * cmake/CheckValidationConditionals.cmake keeps the number of
 * TILEFINCH_PSP_VALIDATION_LOG conditionals in engine sources from
 * growing: a new report is a probe, not a new #ifdef block.
 */
#ifndef TILEFINCH_TF_PROBE_H
#define TILEFINCH_TF_PROBE_H

#ifdef TILEFINCH_PSP_VALIDATION_LOG
#define TF_PROBE(call) tf_probe_##call
#define TF_PROBE_LOCAL(type, name) type name
#define TF_PROBE_SNAPSHOT(type, name, value) type name = (value)
#define TF_PROBE_ADD(counter, amount) ((void) ((counter) += (amount)))
#define TF_PROBE_SET(mark, value) ((void) ((mark) = (value)))
#define TF_PROBE_SEAM(file) file
#define TF_PROBE_SEAM_BODIES _Static_assert(1, "a probe seam")
#else
#ifdef TF_PROBE_BODIES
#error "probe bodies are compiled only by PSP validation builds"
#endif
#define TF_PROBE(call) ((void) 0)
#define TF_PROBE_LOCAL(type, name) ((void) 0)
#define TF_PROBE_SNAPSHOT(type, name, value) ((void) 0)
#define TF_PROBE_ADD(counter, amount) ((void) 0)
#define TF_PROBE_SET(mark, value) ((void) 0)
#define TF_PROBE_SEAM(file) "tf_probe.h"
#define TF_PROBE_SEAM_BODIES _Static_assert( \
    0, "probe bodies are compiled only by PSP validation builds")
#endif

#endif

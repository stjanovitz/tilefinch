/* The probe macros (src/tf_probe.h) as every build but a PSP validation
   build sees them: the probe line is gone before compilation. Its
   arguments are neither evaluated nor compiled, a probe local and a
   snapshot declare nothing, and a probe seam is not read. tests/test_tf_probe_on.c is the
   same set of lines with validation logging on. */
#include "tf_probe.h"

#include <stdio.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, \
                #condition); \
        return 1; \
    } \
} while (0)

/* Read only with validation logging on; this unit must not see it. */
#include TF_PROBE_SEAM("test_tf_probe_seam.inc")

int tf_probe_test_on_run(void);

static int evaluated;

static int count_evaluation(void)
{
    evaluated++;
    return 1;
}

int main(void)
{
    int before = 0;
    /* A type and identifiers that exist nowhere: the line must not reach
       the compiler. */
    TF_PROBE_LOCAL(struct tf_probe_test_missing_type, missing);
    TF_PROBE(test_missing_function(&missing, count_evaluation(),
                                   tf_probe_test_missing_identifier));
    TF_PROBE(test_missing_function(before++));
    TF_PROBE_SNAPSHOT(struct tf_probe_test_missing_type, snapshot,
                      count_evaluation() + before++);
    TF_PROBE(test_missing_function(snapshot));
    TF_PROBE_ADD(tf_probe_test_missing_counter, count_evaluation());
    TF_PROBE_SET(tf_probe_test_missing_mark, before++);
    CHECK(evaluated == 0);
    CHECK(before == 0);
#ifdef TF_PROBE_TEST_SEAM_INCLUDED
    CHECK(!"a probe seam was read without validation logging");
#endif
    /* Probes compiled out still leave a statement: an unbraced branch
       keeps its shape. */
    if (before == 0)
        TF_PROBE(test_missing_function());
    else
        return 1;
    (void) count_evaluation;
    return tf_probe_test_on_run();
}

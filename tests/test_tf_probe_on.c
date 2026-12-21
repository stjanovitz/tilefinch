/* The probe macros (src/tf_probe.h) as a PSP validation build sees them:
   TF_PROBE(name(args)) calls tf_probe_name(args) once, a probe local and
   a snapshot are ordinary locals, and a probe seam is included. This unit defines the
   switch itself and includes nothing else from the engine, so the host
   test can link it beside tests/test_tf_probe.c. */
#define TILEFINCH_PSP_VALIDATION_LOG 1
#define TF_PROBE_BODIES 1
#include "tf_probe.h"

#include <stdio.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, \
                #condition); \
        return 1; \
    } \
} while (0)

typedef struct {
    int before;
} TfProbeTestSpan;

static int calls;
static int reported;

static void tf_probe_test_begin(TfProbeTestSpan *span, int value)
{
    calls++;
    span->before = value;
}

static void tf_probe_test_end(const TfProbeTestSpan *span, int value)
{
    calls++;
    reported = value - span->before;
}

static void tf_probe_test_mark(void)
{
    calls++;
}

static void tf_probe_test_since(int before, int value)
{
    calls++;
    reported = value - before;
}

/* Defines tf_probe_test_seam() and TF_PROBE_TEST_SEAM_INCLUDED. */
#include TF_PROBE_SEAM("test_tf_probe_seam.inc")

int tf_probe_test_on_run(void);

int tf_probe_test_on_run(void)
{
    int value = 3;
    TF_PROBE_LOCAL(TfProbeTestSpan, span);
    TF_PROBE(test_begin(&span, value));
    value += 4;
    TF_PROBE(test_end(&span, value));
    CHECK(calls == 2);
    CHECK(reported == 4);
    if (value == 7)
        TF_PROBE(test_mark());
    else
        return 1;
    CHECK(calls == 3);
    TF_PROBE_SNAPSHOT(int, earlier, value);
    value += 9;
    TF_PROBE(test_since(earlier, value));
    CHECK(calls == 4);
    CHECK(reported == 9);
    TF_PROBE_ADD(calls, 2);
    CHECK(calls == 6);
    TF_PROBE_SET(reported, 1);
    CHECK(reported == 1);
#ifndef TF_PROBE_TEST_SEAM_INCLUDED
    CHECK(!"the probe seam was not included");
#else
    CHECK(TF_PROBE(test_seam()) == 11);
#endif
    return 0;
}

/* Cache checkers (host only; every PSP build defines TILEFINCH_NO_TRACE and
   compiles none of this).

   TILEFINCH_TRACE_INVALIDATION_VERIFY=1 turns on a checker for each cache
   that serves style-derived values. A checker runs where its cache serves
   a stored value: it computes the value again with that cache (and the
   caches below it) out of the way, and compares. The layout reuse cache's
   checker (layout_reuse_verify.inc) reports by build period as
   `invalidation-verify`; the others count here, by cache, and report

     cache-verify-diff cache=ring node=html>body>div#a kind=style detail=color
     cache-verify cache=ring checked=N skipped=S mismatches=M

   (the first eight differences of each cache, and one summary line a cache
   at exit or at cache_verify_report()). `skipped` counts hits a checker
   could not judge: a resolution a cooperative cancel cut short, an answer
   that moves with the live boxes of a container-query probe pass, or a
   fresh var() expansion that ran into the substitution or the nesting
   bound (a cached value expanded outside the bound is the better answer;
   one expanded inside it and served outside is reported).

   A check also compares what a value depended on: a fresh resolution that
   consulted container geometry, or read a custom property, while the
   cached value says it did not is a difference (kind=deps).

   Checks do not nest: while one runs, every checker is off, so the fresh
   computation is not itself checked. Each check recomputes what it
   verifies, so a verifying run is for proving equality, never for timing. */
#ifndef TILEFINCH_CACHE_VERIFY_H
#define TILEFINCH_CACHE_VERIFY_H

#ifndef TILEFINCH_NO_TRACE
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "tilefinch/style.h"

typedef enum {
    /* getComputedStyle's retained ancestor styles (js_computed_style.c). */
    CACHE_VERIFY_RING,
    /* Its one-node memo. */
    CACHE_VERIFY_MEMO,
    /* Its used-geometry records. */
    CACHE_VERIFY_GEOMETRY,
    /* Whether an element's ancestors render, for transition snapshots. */
    CACHE_VERIFY_ANCESTORS,
    /* The container states' signature of one container generation. */
    CACHE_VERIFY_CONTAINER_SIGNATURE,
    /* var() lookups (style_sheet_variables.c): a layout build's table,
       and the lease getComputedStyle keeps across reads. */
    CACHE_VERIFY_VARIABLES,
    CACHE_VERIFY_VARIABLE_LEASE,
    /* Ancestor styles held for registered font-relative lengths. */
    CACHE_VERIFY_FONT_CHAIN,
    CACHE_VERIFY_CACHES
} CacheVerifyCache;

/* The switch, read once. */
bool cache_verify_switch(void);
/* The switch is on and no check is running. */
bool cache_verify_idle(void);

/* A fresh computation's bracket. Entering detaches what a resolution could
   be served from (the var() cache or lease and the retained matched-rule
   lists) and zeroes the dependency accumulators; leaving reports what the
   computation depended on and puts everything back, the accumulators and
   the var() bound mark included, so the resolution being checked goes on
   as if no check ran. */
typedef struct {
    struct StyleVariableCache *variable_cache;
    struct StyleVariableCacheLease *variable_cache_lease;
    struct StyleRetainedMatches *retained_matches;
    uint64_t saved_read_names;
    unsigned long long saved_bound;
    uint32_t saved_consults;
    unsigned saved_substitutions;
    bool saved_bound_cut;
    /* The sheet's rule-index and var() work counts: a check's own work is
       not the page's, and a test that bounds them holds with checkers on. */
    uint64_t saved_work[11];
    /* Filled by cache_verify_leave. */
    uint64_t read_names;
    bool consulted;
    /* The fresh value cannot be judged (see `skipped` above). */
    bool unusable;
} CacheVerifyFrame;

/* False, entering nothing, when checkers are off or one is running. */
bool cache_verify_enter(const Stylesheet *sheet, CacheVerifyFrame *frame);
void cache_verify_leave(const Stylesheet *sheet, CacheVerifyFrame *frame);
/* The bracket of a check that keeps the sheet's caches attached (the
   layout reuse cache's, which judges a build with the build's own var()
   table): stops other checkers meanwhile, and leaves everything else a
   resolution moves on the sheet as it found it: the dependency
   accumulators, the var() work bound and the work counts. Release fills
   `consulted` and `unusable`. */
void cache_verify_hold(const Stylesheet *sheet, CacheVerifyFrame *frame);
void cache_verify_release(const Stylesheet *sheet, CacheVerifyFrame *frame);

void cache_verify_checked(CacheVerifyCache cache);
void cache_verify_skipped(CacheVerifyCache cache);
/* Counts a difference and prints it (the first eight of each cache).
   `node` may be NULL; `kind` is one word; the rest formats `detail`. */
void cache_verify_mismatch(CacheVerifyCache cache, const lxb_dom_node_t *node,
                           const char *kind, const char *format, ...)
    __attribute__((format(printf, 4, 5)));
/* Prints the summary line of every cache that checked anything and zeroes
   the counts (also run at exit). Tests bracket their cases with it. */
void cache_verify_report(void);
/* Counts var() expansions cut at the substitution or the nesting bound, so
   a checker can tell a fresh expansion that ran into one. */
void cache_verify_note_bound(void);

/* Two computed styles, byte for byte, their borrowed strings by what they
   spell; and the names of the members that differ, comma-separated. */
bool cache_verify_styles_equal(const ComputedStyle *a,
                               const ComputedStyle *b);
void cache_verify_style_fields(const ComputedStyle *a,
                               const ComputedStyle *b, char *out,
                               size_t size);
/* `html>body>div#id.class>span:3` for a report. */
void cache_verify_path(const lxb_dom_node_t *node, char *out, size_t size);
#endif

#endif

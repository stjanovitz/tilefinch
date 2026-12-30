/* Deterministic performance work-budget and asymptotic scaling gates.
   "Counted, not timed": every assertion checks exact engine operation counts
   (TilefinchWorkTally, LayoutPerformance, SCRIPT_WORK_*, TilefinchTestFaults),
   never host wall-clock timings, so results are identical across Release,
   Debug, ASan, and loaded hosts. */

#include "tilefinch/browser_engine.h"
#include "tilefinch/budget.h"
#include "tilefinch/controller.h"
#include "tilefinch/js_runtime.h"
#include "tilefinch/layout.h"
#include "tilefinch/navigation.h"
#include "tilefinch/session.h"
#include "tilefinch/style.h"
#include "tilefinch/work_vector.h"
#include "tilefinch/platform.h"
#include "../src/layout_internal.h"
#include "../src/tilefinch_test_faults.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MIB (1024u * 1024u)

#define CHECK(cond) do {                                                     \
    if (!(cond)) {                                                           \
        fprintf(stderr, "PERF CHECK failed at %s:%d: %s\n",                  \
                __FILE__, __LINE__, #cond);                                  \
        return false;                                                        \
    }                                                                        \
} while (0)

static char g_html[1024u * 1024u];

static bool append_fmt(size_t *used, const char *fmt, size_t arg)
{
    if (*used >= sizeof(g_html)) return false;
    int n = snprintf(g_html + *used, sizeof(g_html) - *used, fmt, arg);
    if (n < 0 || (size_t) n >= sizeof(g_html) - *used) return false;
    *used += (size_t) n;
    return true;
}

static bool append_str(size_t *used, const char *text)
{
    size_t len = strlen(text);
    if (*used + len >= sizeof(g_html)) return false;
    memcpy(g_html + *used, text, len);
    *used += len;
    g_html[*used] = '\0';
    return true;
}

static void reset_host_work_counters(void)
{
    TilefinchTestFaults *f = tilefinch_test_faults();
    f->document_refresh_calls = 0;
    f->style_for_node_calls = 0;
    f->frame_tree_scans = 0;
}

static BrowserEngine *create_test_engine(void)
{
    BrowserDeviceProfile profile;
    browser_device_profile_psp3000(&profile);
    BrowserConfig config;
    browser_config_init(&config, &profile);
    if (!browser_config_apply_psp_app_defaults(&config)) return NULL;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    if (engine == NULL) {
        fprintf(stderr, "browser_engine_create failed: %s\n", error);
    }
    return engine;
}

static bool open_nav_page(Budget *budget, NavigationSession *nav,
                          const char *url, size_t html_len, bool with_scripts)
{
    memset(nav, 0, sizeof(*nav));
    budget_init(budget, 24u * MIB);
    if (!budget_install_lexbor(budget)) return false;
    if (!navigation_init(nav, budget, 2)) return false;
    nav->relayout_preview_threshold_us = UINT64_MAX;
    if (with_scripts) {
        navigation_enable_scripts(nav, 8u * MIB, 2000);
    }
    uint64_t generation = navigation_begin(nav);
    return navigation_commit_html(nav, generation, url, g_html, html_len,
                                  480, NULL, NULL, with_scripts)
        && navigation_complete_layout_sync(nav);
}

static bool close_nav_page(Budget *budget, NavigationSession *nav)
{
    navigation_destroy(nav);
    bool clean = budget->current == 0;
    if (!clean) {
        fprintf(stderr, "budget leak at teardown: %zu bytes remaining\n",
                budget->current);
    }
    return clean;
}

/* =========================================================================
   Part 1: Steady-State Interaction & Zero-Feature Work Budgets
   ========================================================================= */

/* 1. Scroll ticks on a tall styled page must do ZERO style cascades,
   ZERO DOM refreshes, ZERO frame tree scans, and ZERO relayouts. */
static bool test_scroll_tick_zero_work(void)
{
    size_t used = 0;
    CHECK(append_str(&used,
        "<!doctype html><style>body{margin:0;font:14px sans-serif}"
        ".row{padding:6px 8px;border-bottom:1px solid #ddd}</style><body>"));
    for (size_t i = 0; i < 400u; i++) {
        CHECK(append_fmt(&used, "<div class=row>Item %zu text line</div>", i));
    }
    CHECK(append_str(&used, "</body>"));

    BrowserEngine *engine = create_test_engine();
    if (engine == NULL) return false;
    bool ok = browser_engine_commit_html(
        engine, "https://perf-scroll.test/", g_html, used, true);
    NavigationSession *nav = ok ? browser_engine_navigation(engine) : NULL;
    ok = ok && nav != NULL && navigation_complete_layout_sync(nav)
        && browser_engine_render_frame(engine, NULL);
    if (!ok) {
        fprintf(stderr, "scroll-tick-zero-work: setup failed\n");
        (void) browser_engine_shutdown(engine);
        browser_engine_destroy(engine);
        return false;
    }

    reset_host_work_counters();
    TilefinchWorkCount layout_before = tilefinch_work_tally.layout_passes;
    TilefinchWorkCount style_before = tilefinch_work_tally.style_resolutions;
    uint64_t full_before = nav->performance.full_relayouts;
    uint64_t fast_before = nav->performance.fast_relayouts;

    for (int step = 0; ok && step < 20; step++) {
        bool scrolled = browser_engine_scroll_by(engine, 24);
        bool rendered = scrolled && browser_engine_render_frame(engine, NULL);
        ok = scrolled && rendered;
        if (!ok) {
            fprintf(stderr,
                    "scroll-tick-zero-work: step %d failed scrolled=%d "
                    "rendered=%d height=%d scroll_y=%d err='%s'\n",
                    step, scrolled ? 1 : 0, rendered ? 1 : 0,
                    nav->page.layout.height,
                    navigation_current(nav) ? navigation_current(nav)->scroll_y : -1,
                    browser_engine_last_error(engine) ? browser_engine_last_error(engine) : "");
        }
    }

    TilefinchTestFaults *f = tilefinch_test_faults();
    ok = ok && f->style_for_node_calls == 0
        && f->document_refresh_calls == 0
        && f->frame_tree_scans == 0
        && tilefinch_work_tally.layout_passes == layout_before
        && tilefinch_work_tally.style_resolutions == style_before
        && nav->performance.full_relayouts == full_before
        && nav->performance.fast_relayouts == fast_before;
    if (!ok) {
        fprintf(stderr,
                "scroll-tick-zero-work: style_for_node=%llu refresh=%llu "
                "frame_scans=%llu layout_passes=%llu style_res=%llu "
                "relayouts=%llu/%llu\n",
                f->style_for_node_calls, f->document_refresh_calls,
                f->frame_tree_scans,
                (unsigned long long) (tilefinch_work_tally.layout_passes - layout_before),
                (unsigned long long) (tilefinch_work_tally.style_resolutions - style_before),
                (unsigned long long) (nav->performance.full_relayouts - full_before),
                (unsigned long long) (nav->performance.fast_relayouts - fast_before));
    }
    bool clean = browser_engine_shutdown(engine);
    browser_engine_destroy(engine);
    printf("perf-budget scroll-tick-zero-work: %s\n", ok && clean ? "PASS" : "FAIL");
    return ok && clean;
}

/* 2. Moving focus across plain links on a 250-link page must not refresh the
   DOM, scan for frames, trigger full relayouts, or cascade the whole page. */
static bool test_focus_move_bounded_work(void)
{
    size_t used = 0;
    CHECK(append_str(&used,
        "<!doctype html><style>body{margin:0}a{display:block;height:18px}"
        "a:focus{color:#0044cc}</style><body>"));
    for (size_t i = 0; i < 250u; i++) {
        CHECK(append_fmt(&used, "<a href='#l%zu'>Link entry</a>", i));
    }
    CHECK(append_str(&used, "</body>"));

    BrowserEngine *engine = create_test_engine();
    if (engine == NULL) return false;
    bool ok = browser_engine_commit_html(
        engine, "https://perf-focus.test/", g_html, used, true);
    NavigationSession *nav = ok ? browser_engine_navigation(engine) : NULL;
    ok = ok && nav != NULL && navigation_complete_layout_sync(nav)
        && browser_engine_render_frame(engine, NULL);
    if (!ok) {
        fprintf(stderr, "focus-move-bounded-work: setup failed\n");
        (void) browser_engine_shutdown(engine);
        browser_engine_destroy(engine);
        return false;
    }

    reset_host_work_counters();
    uint64_t full_before = nav->performance.full_relayouts;
    TilefinchWorkCount layout_before = tilefinch_work_tally.layout_passes;

    for (int step = 0; ok && step < 10; step++) {
        bool moved = browser_engine_focus_move(engine, true);
        bool rendered = moved && browser_engine_render_frame(engine, NULL);
        ok = moved && rendered;
        if (!ok) {
            fprintf(stderr,
                    "focus-move-bounded-work: step %d failed moved=%d "
                    "rendered=%d err='%s'\n",
                    step, moved ? 1 : 0, rendered ? 1 : 0,
                    browser_engine_last_error(engine) ? browser_engine_last_error(engine) : "");
        }
    }

    TilefinchTestFaults *f = tilefinch_test_faults();
    /* Each focus step may inspect only the old/new focus targets (O(1)),
       never all 250 links in the document. */
    ok = ok && f->document_refresh_calls == 0
        && f->frame_tree_scans == 0
        && nav->performance.full_relayouts == full_before
        && tilefinch_work_tally.layout_passes == layout_before
        && f->style_for_node_calls <= 60u;
    if (!ok) {
        fprintf(stderr,
                "focus-move-bounded-work: style_for_node=%llu refresh=%llu "
                "frame_scans=%llu layout_passes=%llu full_relayouts=%llu\n",
                f->style_for_node_calls, f->document_refresh_calls,
                f->frame_tree_scans,
                (unsigned long long) (tilefinch_work_tally.layout_passes - layout_before),
                (unsigned long long) (nav->performance.full_relayouts - full_before));
    }
    bool clean = browser_engine_shutdown(engine);
    browser_engine_destroy(engine);
    printf("perf-budget focus-move-bounded-work: %s\n", ok && clean ? "PASS" : "FAIL");
    return ok && clean;
}

/* 3. Repeated in-place Text.data edits on a 300-node DOM must use incremental
   text mutation (0 document_refresh calls, 0 frame scans, O(1) restyles). */
static bool test_text_edit_no_document_refresh(void)
{
    size_t used = 0;
    CHECK(append_str(&used,
        "<!doctype html><style>body{margin:0}.item{height:16px}</style>"
        "<body><div id=target>hello</div>"));
    for (size_t i = 0; i < 300u; i++) {
        CHECK(append_fmt(&used, "<div class=item>Row %zu</div>", i));
    }
    CHECK(append_str(&used, "</body>"));

    Budget budget;
    NavigationSession nav;
    CHECK(open_nav_page(&budget, &nav, "https://perf-text.test/", used, true));
    LayoutReuseStats before, after;
    layout_reuse_cache_stats(nav.page.layout_reuse, &before);

    reset_host_work_counters();

    for (int i = 0; i < 20; i++) {
        char js[128];
        snprintf(js, sizeof(js),
                 "document.getElementById('target').firstChild.data='tick-%d';",
                 i);
        CHECK(script_runtime_evaluate_diagnostic(
            nav.page.runtime, js, "<text-edit>", &nav.page.script_result));
        if (script_runtime_consume_relayout(nav.page.runtime)) {
            CHECK(navigation_relayout(&nav)
                  && navigation_complete_layout_sync(&nav));
        }
    }

    TilefinchTestFaults *f = tilefinch_test_faults();
    /* 20 edits on 1 node must reuse retained styles for the 300 unrelated
       siblings (~1 cascade per edit instead of >= 6,000) and never call
       document_refresh(). */
    bool ok = f->document_refresh_calls == 0
        && f->frame_tree_scans == 0
        && f->style_for_node_calls <= 60u;
    if (!ok) {
        layout_reuse_cache_stats(nav.page.layout_reuse, &after);
        fprintf(stderr,
                "text-edit-no-document-refresh: refresh=%llu frame_scans=%llu "
                "style_for_node=%llu misses=%zu evictions=%zu\n",
                f->document_refresh_calls, f->frame_tree_scans,
                f->style_for_node_calls, after.style_misses - before.style_misses,
                after.style_evictions - before.style_evictions);
    }
    bool clean = close_nav_page(&budget, &nav);
    printf("perf-budget text-edit-no-document-refresh: %s (cascades=%llu)\n",
           ok && clean ? "PASS" : "FAIL", f->style_for_node_calls);
    return ok && clean;
}

/* 4. A 300-node plain ASCII page without iframes, custom properties, or bidi
   must pay zero tax in those feature subsystems. */
static bool test_plain_page_zero_feature_tax(void)
{
    size_t used = 0;
    CHECK(append_str(&used,
        "<!doctype html><style>body{margin:0}p{margin:2px 0}</style><body>"));
    for (size_t i = 0; i < 300u; i++) {
        CHECK(append_fmt(&used, "<p>Plain paragraph number %zu.</p>", i));
    }
    CHECK(append_str(&used, "</body>"));

    reset_host_work_counters();
    Budget budget;
    NavigationSession nav;
    CHECK(open_nav_page(&budget, &nav, "https://perf-plain.test/", used, true));
    CHECK(navigation_advance_runtime(&nav, 16, 4));

    TilefinchTestFaults *f = tilefinch_test_faults();
    bool ok = f->frame_tree_scans == 0
        && tilefinch_work_tally.style_variable_lookups == 0
        && nav.page.layout.performance.bidi_subtree_scans == 0;
    if (!ok) {
        fprintf(stderr,
                "plain-page-zero-feature-tax: frame_scans=%llu var_lookups=%llu "
                "bidi_scans=%llu\n",
                f->frame_tree_scans,
                (unsigned long long) tilefinch_work_tally.style_variable_lookups,
                (unsigned long long) nav.page.layout.performance.bidi_subtree_scans);
    }
    bool clean = close_nav_page(&budget, &nav);
    printf("perf-budget plain-page-zero-feature-tax: %s\n",
           ok && clean ? "PASS" : "FAIL");
    return ok && clean;
}

/* 5. Canvas 2D transform/draw loop must stay tightly bounded in JS heap
   allocations (catches regressions like per-call DOMMatrix creation). */
static bool test_canvas_2d_transform_bounded_allocs(void)
{
    size_t used = 0;
    CHECK(append_str(&used,
        "<!doctype html><body><canvas id=c width=128 height=128></canvas>"
        "</body>"));

    Budget budget;
    NavigationSession nav;
    CHECK(open_nav_page(&budget, &nav, "https://perf-canvas.test/", used, true));

    /* Warm up the Canvas 2D context and color spec cache once. */
    CHECK(script_runtime_evaluate_diagnostic(
        nav.page.runtime,
        "globalThis.ctx = document.getElementById('c').getContext('2d');"
        "ctx.fillStyle = '#336699'; ctx.fillRect(0, 0, 4, 4);",
        "<canvas-warm>", &nav.page.script_result));

    uint64_t before[SCRIPT_WORK_COUNT] = {0};
    uint64_t after[SCRIPT_WORK_COUNT] = {0};
    (void) script_runtime_work_counters(nav.page.runtime, before);

    CHECK(script_runtime_evaluate_diagnostic(
        nav.page.runtime,
        "for (let i = 0; i < 200; i++) {"
        "  ctx.save();"
        "  ctx.translate(1, 1);"
        "  ctx.scale(1.01, 1.01);"
        "  ctx.rotate(0.01);"
        "  ctx.fillStyle = '#336699';"
        "  ctx.fillRect(0, 0, 8, 8);"
        "  ctx.restore();"
        "}",
        "<canvas-loop>", &nav.page.script_result));

    (void) script_runtime_work_counters(nav.page.runtime, after);
    uint64_t alloc_delta = after[SCRIPT_WORK_ALLOCS] - before[SCRIPT_WORK_ALLOCS];
    /* 200 iterations x 7 calls = 1,400 calls. With direct 6-element affine
       math and colorSpecs cache, JS allocations stay low (~2-4 per iter);
       allocating DOMMatrix objects per transform would explode past 3,000. */
    bool ok = nav.page.script_result.success && alloc_delta <= 1600u;
    if (!ok) {
        fprintf(stderr,
                "canvas-2d-transform-bounded-allocs: success=%d allocs=%llu\n",
                nav.page.script_result.success ? 1 : 0,
                (unsigned long long) alloc_delta);
    }
    bool clean = close_nav_page(&budget, &nav);
    printf("perf-budget canvas-2d-transform-bounded-allocs: %s (allocs=%llu)\n",
           ok && clean ? "PASS" : "FAIL", (unsigned long long) alloc_delta);
    return ok && clean;
}

/* =========================================================================
   Part 2: Asymptotic N -> 10N Scaling Ratchets (Rejects O(N^2))
   ========================================================================= */

static bool measure_indexed_style_rules(size_t rule_count,
                                        uint64_t *candidates_out,
                                        uint64_t *matches_out)
{
    size_t used = 0;
    CHECK(append_str(&used, "<!doctype html><style>body{margin:0}"));
    for (size_t i = 0; i < rule_count; i++) {
        CHECK(append_fmt(&used, ".r%zu{color:#224466;padding-left:2px}", i));
    }
    CHECK(append_str(&used, "</style><body>"));
    for (size_t i = 0; i < 120u; i++) {
        CHECK(append_fmt(&used, "<div class=r%zu>Box</div>", i % 20u));
    }
    CHECK(append_str(&used, "</body>"));

    Budget budget;
    NavigationSession nav;
    CHECK(open_nav_page(&budget, &nav, "https://perf-rules.test/", used, false));
    *candidates_out = tilefinch_work_tally.style_rule_candidates;
    *matches_out = tilefinch_work_tally.selector_matches;
    return close_nav_page(&budget, &nav);
}

/* 6. Adding 10x unrelated class rules must not increase candidate checks or
   selector matches per element (indexed O(1) lookup, not O(R) linear scan). */
static bool test_scaling_indexed_style_rules(void)
{
    uint64_t cand_small = 0, match_small = 0;
    uint64_t cand_large = 0, match_large = 0;
    CHECK(measure_indexed_style_rules(100u, &cand_small, &match_small));
    CHECK(measure_indexed_style_rules(1000u, &cand_large, &match_large));

    uint64_t cand_base = cand_small == 0 ? 1 : cand_small;
    uint64_t match_base = match_small == 0 ? 1 : match_small;
    bool ok = cand_large <= cand_base * 3u + 32u
        && match_large <= match_base * 3u + 32u;
    if (!ok) {
        fprintf(stderr,
                "scaling-indexed-style-rules: cand %llu->%llu match %llu->%llu\n",
                (unsigned long long) cand_small, (unsigned long long) cand_large,
                (unsigned long long) match_small, (unsigned long long) match_large);
    }
    printf("perf-scaling indexed-style-rules: %s (cand %llu->%llu, match %llu->%llu)\n",
           ok ? "PASS" : "FAIL",
           (unsigned long long) cand_small, (unsigned long long) cand_large,
           (unsigned long long) match_small, (unsigned long long) match_large);
    return ok;
}

static bool measure_calc_var_quoted(size_t elem_count,
                                    uint64_t *lookups_out,
                                    uint64_t *hits_out)
{
    size_t used = 0;
    CHECK(append_str(&used,
        "<!doctype html><style>"
        ":root{--base:12px;--quoted:\"a:b;c(d)\";}"
        ".card{--pad:calc(var(--base) + 4px);padding-left:var(--pad);"
        "font-size:calc(var(--base) + 2px);}"
        "</style><body>"));
    for (size_t i = 0; i < elem_count; i++) {
        CHECK(append_fmt(&used, "<div class=card>Card %zu</div>", i));
    }
    CHECK(append_str(&used, "</body>"));

    Budget budget;
    NavigationSession nav;
    CHECK(open_nav_page(&budget, &nav, "https://perf-var.test/", used, false));
    *lookups_out = tilefinch_work_tally.style_variable_lookups;
    *hits_out = tilefinch_work_tally.style_variable_cache_hits;
    return close_nav_page(&budget, &nav);
}

/* 7. calc(var(...)) + custom properties with quoted values must scale linearly
   from 40 to 400 elements and reuse the variable cache. */
static bool test_scaling_calc_var_and_quoted_props(void)
{
    uint64_t lookups_small = 0, hits_small = 0;
    uint64_t lookups_large = 0, hits_large = 0;
    CHECK(measure_calc_var_quoted(40u, &lookups_small, &hits_small));
    CHECK(measure_calc_var_quoted(400u, &lookups_large, &hits_large));

    uint64_t base = lookups_small == 0 ? 1 : lookups_small;
    bool ok = lookups_small > 0
        && lookups_large <= base * 15u
        && hits_large > 0;
    if (!ok) {
        fprintf(stderr,
                "scaling-calc-var-quoted: lookups %llu->%llu hits %llu->%llu\n",
                (unsigned long long) lookups_small, (unsigned long long) lookups_large,
                (unsigned long long) hits_small, (unsigned long long) hits_large);
    }
    printf("perf-scaling calc-var-quoted: %s (lookups %llu->%llu, hits %llu->%llu)\n",
           ok ? "PASS" : "FAIL",
           (unsigned long long) lookups_small, (unsigned long long) lookups_large,
           (unsigned long long) hits_small, (unsigned long long) hits_large);
    return ok;
}

static bool measure_mutation_observers(size_t observer_count,
                                       uint64_t *visits_out,
                                       uint64_t *records_out)
{
    size_t used = 0;
    CHECK(append_str(&used, "<!doctype html><body><div id=host></div></body>"));

    Budget budget;
    NavigationSession nav;
    CHECK(open_nav_page(&budget, &nav, "https://perf-mo.test/", used, true));

    char setup[512];
    snprintf(setup, sizeof(setup),
             "const host = document.getElementById('host');"
             "globalThis.obs = []; globalThis.boxes = [];"
             "for (let i = 0; i < %zu; i++) {"
             "  const d = document.createElement('div');"
             "  host.appendChild(d);"
             "  const mo = new MutationObserver(() => {});"
             "  mo.observe(d, { attributes: true, childList: true });"
             "  obs.push(mo); boxes.push(d);"
             "}",
             observer_count);
    CHECK(script_runtime_evaluate_diagnostic(
        nav.page.runtime, setup, "<mo-setup>", &nav.page.script_result));

    uint64_t before[SCRIPT_WORK_COUNT] = {0};
    uint64_t after[SCRIPT_WORK_COUNT] = {0};
    (void) script_runtime_work_counters(nav.page.runtime, before);

    CHECK(script_runtime_evaluate_diagnostic(
        nav.page.runtime,
        "for (let k = 0; k < 20; k++) boxes[0].setAttribute('data-k', '' + k);",
        "<mo-mutate>", &nav.page.script_result));

    (void) script_runtime_work_counters(nav.page.runtime, after);
    *visits_out = after[SCRIPT_WORK_OBSERVER_VISITS]
        - before[SCRIPT_WORK_OBSERVER_VISITS];
    *records_out = after[SCRIPT_WORK_MUTATION_RECORDS]
        - before[SCRIPT_WORK_MUTATION_RECORDS];
    return close_nav_page(&budget, &nav);
}

/* 8. Routing 20 mutations on one target with 30 vs 300 MutationObservers on
   unrelated siblings must stay O(depth), not O(observers). */
static bool test_scaling_mutation_observers_linear(void)
{
    uint64_t visits_small = 0, rec_small = 0;
    uint64_t visits_large = 0, rec_large = 0;
    CHECK(measure_mutation_observers(30u, &visits_small, &rec_small));
    CHECK(measure_mutation_observers(300u, &visits_large, &rec_large));

    bool ok = rec_small == 20u && rec_large == 20u
        && visits_large <= visits_small * 2u + 10u;
    if (!ok) {
        fprintf(stderr,
                "scaling-mutation-observers: visits %llu->%llu records %llu->%llu\n",
                (unsigned long long) visits_small, (unsigned long long) visits_large,
                (unsigned long long) rec_small, (unsigned long long) rec_large);
    }
    printf("perf-scaling mutation-observers: %s (visits %llu->%llu)\n",
           ok ? "PASS" : "FAIL",
           (unsigned long long) visits_small, (unsigned long long) visits_large);
    return ok;
}

static bool measure_sibling_class_toggle(size_t sibling_count,
                                         uint64_t *misses_out)
{
    size_t used = 0;
    CHECK(append_str(&used,
        "<!doctype html><style>body{margin:0}"
        ".item{height:14px;color:#222}.item.on{color:#c00}</style><body>"));
    for (size_t i = 0; i < sibling_count; i++) {
        if (i == 0) {
            CHECK(append_str(&used, "<div id=hit class=item>Hit</div>"));
        } else {
            CHECK(append_fmt(&used, "<div class=item>Sib %zu</div>", i));
        }
    }
    CHECK(append_str(&used, "</body>"));

    Budget budget;
    NavigationSession nav;
    CHECK(open_nav_page(&budget, &nav, "https://perf-sib.test/", used, true));

    reset_host_work_counters();
    CHECK(script_runtime_evaluate_diagnostic(
        nav.page.runtime,
        "document.getElementById('hit').classList.add('on');",
        "<toggle>", &nav.page.script_result));
    if (script_runtime_consume_relayout(nav.page.runtime)) {
        CHECK(navigation_relayout(&nav)
              && navigation_complete_layout_sync(&nav));
    }
    *misses_out = tilefinch_test_faults()->style_for_node_calls;
    return close_nav_page(&budget, &nav);
}

/* 9. Toggling a non-structural class on 1 of 40 vs 400 siblings must stay O(1)
   in actual CSS cascades (never restyle all 400 siblings). */
static bool test_scaling_sibling_class_toggle(void)
{
    uint64_t cascades_small = 0, cascades_large = 0;
    CHECK(measure_sibling_class_toggle(40u, &cascades_small));
    CHECK(measure_sibling_class_toggle(400u, &cascades_large));

    uint64_t base = cascades_small == 0 ? 1 : cascades_small;
    bool ok = cascades_large <= base * 3u + 16u;
    if (!ok) {
        fprintf(stderr,
                "scaling-sibling-class-toggle: cascades %llu->%llu\n",
                (unsigned long long) cascades_small, (unsigned long long) cascades_large);
    }
    printf("perf-scaling sibling-class-toggle: %s (cascades %llu->%llu)\n",
           ok ? "PASS" : "FAIL",
           (unsigned long long) cascades_small, (unsigned long long) cascades_large);
    return ok;
}

static bool measure_layout_lists_and_floats(size_t item_count,
                                            uint64_t *markers_out,
                                            uint64_t *floats_out,
                                            uint64_t *inserts_out)
{
    size_t used = 0;
    CHECK(append_str(&used,
        "<!doctype html><style>body{margin:0;width:480px}"
        ".fl{float:left;width:40px;height:14px;border:1px solid #888}"
        ".cl{clear:both}ol{margin:0;padding-left:24px}</style><body>"));
    for (size_t i = 0; i < item_count / 4u; i++) {
        CHECK(append_str(&used, "<div class=fl>F</div><div class=cl></div>"));
    }
    CHECK(append_str(&used, "<ol>"));
    for (size_t i = 0; i < item_count; i++) {
        CHECK(append_fmt(&used, "<li>Item %zu</li>", i));
    }
    CHECK(append_str(&used, "</ol></body>"));

    Budget budget;
    NavigationSession nav;
    CHECK(open_nav_page(&budget, &nav, "https://perf-layout.test/", used, false));
    *markers_out = nav.page.layout.performance.list_marker_steps;
    *floats_out = nav.page.layout.performance.float_exclusion_probes;
    *inserts_out = nav.page.layout.performance.command_insert_visits;
    return close_nav_page(&budget, &nav);
}

/* 10. Ordered-list marker numbering, float probes, and command-insertion
   fixups must scale linearly (tested past the 64-box LAYOUT_BOUND_RUN size
   from 200 to 1000 items, 5x), never quadratically (~25x). */
static bool test_scaling_layout_lists_and_floats(void)
{
    uint64_t m_s = 0, f_s = 0, i_s = 0;
    uint64_t m_l = 0, f_l = 0, i_l = 0;
    CHECK(measure_layout_lists_and_floats(200u, &m_s, &f_s, &i_s));
    CHECK(measure_layout_lists_and_floats(1000u, &m_l, &f_l, &i_l));

    uint64_t m_base = m_s == 0 ? 1 : m_s;
    uint64_t f_base = f_s == 0 ? 1 : f_s;
    uint64_t i_base = i_s == 0 ? 1 : i_s;
    /* 5x item count -> linear is ~5x, quadratic would be ~25x. */
    bool ok = m_l <= m_base * 8u + 32u
        && f_l <= f_base * 8u + 32u
        && i_l <= i_base * 10u + 64u;
    if (!ok) {
        fprintf(stderr,
                "scaling-layout-lists-floats: markers %llu->%llu "
                "floats %llu->%llu inserts %llu->%llu\n",
                (unsigned long long) m_s, (unsigned long long) m_l,
                (unsigned long long) f_s, (unsigned long long) f_l,
                (unsigned long long) i_s, (unsigned long long) i_l);
    }
    printf("perf-scaling layout-lists-floats: %s (markers %llu->%llu, "
           "floats %llu->%llu, inserts %llu->%llu)\n",
           ok ? "PASS" : "FAIL",
           (unsigned long long) m_s, (unsigned long long) m_l,
           (unsigned long long) f_s, (unsigned long long) f_l,
           (unsigned long long) i_s, (unsigned long long) i_l);
    return ok;
}

static bool measure_motion_rules(size_t rule_count, uint64_t *matches_out)
{
    size_t used = 0;
    CHECK(append_str(&used,
        "<!doctype html><style>@keyframes fade{from{opacity:0}to{opacity:1}}"));
    for (size_t i = 0; i < rule_count; i++) {
        CHECK(append_fmt(&used,
            ".anim-%zu{transition:opacity 0.2s;animation:fade 0.5s}", i));
    }
    CHECK(append_str(&used, "</style><body><div id=plain>Plain</div></body>"));

    Budget budget;
    NavigationSession nav;
    CHECK(open_nav_page(&budget, &nav, "https://perf-motion.test/", used, true));

    TilefinchWorkCount before = tilefinch_work_tally.selector_matches;
    CHECK(script_runtime_evaluate_diagnostic(
        nav.page.runtime,
        "const p = document.getElementById('plain');"
        "for (let k = 0; k < 20; k++) {"
        "  const cs = getComputedStyle(p);"
        "  void cs.transitionDuration; void cs.animationName;"
        "}",
        "<motion-query>", &nav.page.script_result));
    *matches_out = tilefinch_work_tally.selector_matches - before;
    return close_nav_page(&budget, &nav);
}

/* 11. Querying transition/animation styles on a plain element must skip
   unrelated keyed motion rules in O(1) across 50 vs 500 rules. */
static bool test_scaling_motion_rules_keyed(void)
{
    uint64_t small = 0, large = 0;
    CHECK(measure_motion_rules(50u, &small));
    CHECK(measure_motion_rules(500u, &large));

    uint64_t base = small == 0 ? 1 : small;
    bool ok = large <= base * 3u + 16u;
    if (!ok) {
        fprintf(stderr, "scaling-motion-rules-keyed: matches %llu->%llu\n",
                (unsigned long long) small, (unsigned long long) large);
    }
    printf("perf-scaling motion-rules-keyed: %s (matches %llu->%llu)\n",
           ok ? "PASS" : "FAIL",
           (unsigned long long) small, (unsigned long long) large);
    return ok;
}

static bool measure_idb_transaction_queue(size_t half_count, bool replenish,
                                          uint64_t *units_out,
                                          uint64_t *allocs_out)
{
    size_t used = 0;
    CHECK(append_str(&used, "<!doctype html><body>idb</body>"));

    Budget budget;
    NavigationSession nav;
    CHECK(open_nav_page(&budget, &nav, "https://perf-idb.test/", used, true));

    char setup[1024];
    snprintf(setup, sizeof(setup),
             "globalThis.idbDone = false; globalThis.idbCompleted = 0;"
             "globalThis.idbDb = null;"
             "const openReq = indexedDB.open('perf-q-%zu', 1);"
             "openReq.onupgradeneeded = () => {"
             "  openReq.result.createObjectStore('a');"
             "  openReq.result.createObjectStore('b');"
             "};"
             "openReq.onsuccess = () => { globalThis.idbDb = openReq.result; };",
             half_count);
    CHECK(script_runtime_evaluate_diagnostic(
        nav.page.runtime, setup, "<idb-open>", &nav.page.script_result));
    for (int t = 0; t < 20; t++) {
        CHECK(navigation_advance_runtime(&nav, 16, 16));
    }

    uint64_t before[SCRIPT_WORK_COUNT] = {0};
    uint64_t after[SCRIPT_WORK_COUNT] = {0};
    (void) script_runtime_work_counters(nav.page.runtime, before);

    /* Queue half_count writers on 'a', one barrier writer on ['a','b'], and
       half_count readers on 'b'. Without waitingAll/waitingWrite sets, every
       'a' completion rescans all preceding 'a' writers for every 'b' reader
       (O(N^2) per completion / O(N^3) total). */
    snprintf(setup, sizeof(setup), replenish ?
             "(() => {"
             "  const db = globalThis.idbDb, N = %zu, total = 2*N+1;"
             "  let sent = 0, done = 0;"
             "  function send() {"
             "    const id = sent++;"
             "    db.transaction('a', 'readwrite').oncomplete = () => {"
             "      if (id !== done++) throw Error('out of order');"
             "      if (sent < total) send();"
             "      if (done === total) { idbCompleted = done; idbDone = true; }"
             "    };"
             "  }"
             "  while (sent < N) send();"
             "})()" :
             "(() => {"
             "  const db = globalThis.idbDb; const N = %zu;"
             "  let done = 0; const total = N * 2 + 1;"
             "  const mark = () => { if (++done === total) { globalThis.idbCompleted = done; globalThis.idbDone = true; } };"
             "  for (let i = 0; i < N; i++) { const tx = db.transaction('a', 'readwrite'); tx.oncomplete = mark; }"
             "  const barrier = db.transaction(['a', 'b'], 'readwrite'); barrier.oncomplete = mark;"
             "  for (let i = 0; i < N; i++) { const tx = db.transaction('b', 'readonly'); tx.oncomplete = mark; }"
             "})()",
             half_count);
    CHECK(script_runtime_evaluate_diagnostic(
        nav.page.runtime, setup, "<idb-queue>", &nav.page.script_result));
    for (int t = 0; t < 80; t++) {
        CHECK(navigation_advance_runtime(&nav, 16, 32));
        CHECK(script_runtime_evaluate_diagnostic(
            nav.page.runtime, "globalThis.pocSummary = globalThis.idbDone ? '1' : '0';",
            "<idb-poll>", &nav.page.script_result));
        if (nav.page.script_result.summary[0] == '1') break;
    }

    (void) script_runtime_work_counters(nav.page.runtime, after);
    CHECK(script_runtime_evaluate_diagnostic(
        nav.page.runtime,
        "globalThis.pocSummary = globalThis.idbDone ? String(globalThis.idbCompleted) : '0';",
        "<idb-check>", &nav.page.script_result));
    unsigned long completed = strtoul(nav.page.script_result.summary, NULL, 10);
    *units_out = after[SCRIPT_WORK_UNITS] - before[SCRIPT_WORK_UNITS];
    *allocs_out = after[SCRIPT_WORK_ALLOCS] - before[SCRIPT_WORK_ALLOCS];
    bool closed = close_nav_page(&budget, &nav);
    return closed && completed == half_count * 2u + 1u;
}

/* Exercise both a cross-store barrier and a replenished writer queue.
   Compare work and allocations as queue depth grows from 15 to 150. */
static bool test_scaling_indexeddb_transaction_queue(bool replenish)
{
    uint64_t units_s = 0, allocs_s = 0;
    uint64_t units_l = 0, allocs_l = 0;
    CHECK(measure_idb_transaction_queue(15u, replenish, &units_s, &allocs_s));
    CHECK(measure_idb_transaction_queue(150u, replenish, &units_l, &allocs_l));

    uint64_t u_base = units_s == 0 ? 1 : units_s;
    uint64_t a_base = allocs_s == 0 ? 1 : allocs_s;
    /* 10x transactions -> linear is ~10x; O(N^2) would be ~100x. */
    bool ok = units_l <= u_base * 22u + 1000u
        && allocs_l <= a_base * 22u + 1000u;
    if (!ok) {
        fprintf(stderr,
                "scaling-indexeddb-queue: units %llu->%llu allocs %llu->%llu\n",
                (unsigned long long) units_s, (unsigned long long) units_l,
                (unsigned long long) allocs_s, (unsigned long long) allocs_l);
    }
    printf("perf-scaling indexeddb-%s: %s (units %llu->%llu, allocs %llu->%llu)\n",
           replenish ? "replenished" : "transaction-queue",
           ok ? "PASS" : "FAIL",
           (unsigned long long) units_s, (unsigned long long) units_l,
           (unsigned long long) allocs_s, (unsigned long long) allocs_l);
    return ok;
}

/* 13. Intl.Segmenter ASCII word segmentation must avoid per-character RegExp
   allocations, and Intl.RelativeTimeFormat must resolve zh-Hant/pt-PT subtags. */
static bool test_intl_segmenter_ascii_and_rtf_subtags(void)
{
    size_t used = 0;
    CHECK(append_str(&used, "<!doctype html><body>intl</body>"));

    Budget budget;
    NavigationSession nav;
    CHECK(open_nav_page(&budget, &nav, "https://perf-intl.test/", used, true));

    /* Warm lazy Intl module and verify RelativeTimeFormat subtag resolution. */
    CHECK(script_runtime_evaluate_diagnostic(
        nav.page.runtime,
        "(() => {"
        "  const zhTw = new Intl.RelativeTimeFormat('zh-TW', {numeric:'auto'}).format(0, 'week');"
        "  const zhCn = new Intl.RelativeTimeFormat('zh-CN', {numeric:'auto'}).format(0, 'week');"
        "  const zhHant = new Intl.RelativeTimeFormat('zh-Hant', {numeric:'auto'}).format(0, 'week');"
        "  const zhHantTw = new Intl.RelativeTimeFormat('zh-Hant-TW', {numeric:'auto'}).format(0, 'week');"
        "  const zhExt = new Intl.RelativeTimeFormat('zh-TW-u-nu-latn', {numeric:'auto'}).format(0, 'week');"
        "  const ptPt = new Intl.RelativeTimeFormat('pt-PT', {numeric:'always'}).format(0, 'day');"
        "  const ptExt = new Intl.RelativeTimeFormat('pt-PT-u-nu-latn', {numeric:'always'}).format(0, 'day');"
        "  const ptBr = new Intl.RelativeTimeFormat('pt-BR', {numeric:'always'}).format(0, 'day');"
        "  globalThis.seg = new Intl.Segmenter('en', {granularity:'word'});"
        "  void [...seg.segment('warm up')];"
        "  globalThis.pocSummary = (zhTw !== zhCn && zhTw === zhHant && zhTw === zhHantTw && zhTw === zhExt"
        "    && ptPt === ptExt && ptPt !== ptBr) ? 'ok' : [zhTw,zhCn,zhHant,zhHantTw,zhExt,ptPt,ptExt,ptBr].join('|');"
        "})()",
        "<intl-warm>", &nav.page.script_result));
    bool rtf_ok = strcmp(nav.page.script_result.summary, "ok") == 0;
    if (!rtf_ok) {
        fprintf(stderr, "intl-rtf detail: summary='%s' err='%s'\n",
                nav.page.script_result.summary, nav.page.script_result.error);
    }

    uint64_t before[SCRIPT_WORK_COUNT] = {0};
    uint64_t after[SCRIPT_WORK_COUNT] = {0};
    (void) script_runtime_work_counters(nav.page.runtime, before);

    CHECK(script_runtime_evaluate_diagnostic(
        nav.page.runtime,
        "(() => {"
        "  const text = 'alpha beta gamma delta '.repeat(50);"
        "  let words = 0;"
        "  for (const s of seg.segment(text)) if (s.isWordLike) words++;"
        "  globalThis.pocSummary = String(words);"
        "})()",
        "<intl-seg>", &nav.page.script_result));
    (void) script_runtime_work_counters(nav.page.runtime, after);

    unsigned long words = strtoul(nav.page.script_result.summary, NULL, 10);
    uint64_t allocs = after[SCRIPT_WORK_ALLOCS] - before[SCRIPT_WORK_ALLOCS];
    /* 1,150 ASCII chars / 200 words: with ASCII fast path and hoisted regexes,
       JS allocations stay well below 20,000; 4 unhoisted Unicode-property
       regexes per char would allocate far more. */
    bool ok = rtf_ok && words == 200u && allocs <= 20000u;
    if (!ok) {
        fprintf(stderr,
                "intl-segmenter-ascii: rtf_ok=%d words=%lu allocs=%llu\n",
                rtf_ok ? 1 : 0, words, (unsigned long long) allocs);
    }
    bool clean = close_nav_page(&budget, &nav);
    printf("perf-budget intl-segmenter-ascii-and-rtf: %s (allocs=%llu)\n",
           ok && clean ? "PASS" : "FAIL", (unsigned long long) allocs);
    return ok && clean;
}

/* =========================================================================
   Part 3: Raster, Intrinsic Layout, Invalidation, SPA DOM, Pointer,
           EventSource, Cookie Jar & CSS Parser Work Budgets
   ========================================================================= */

static bool measure_top_viewport_raster_commands(size_t row_count,
                                                 uint64_t *cmds_out,
                                                 uint64_t *tiles_out)
{
    size_t used = 0;
    CHECK(append_str(&used,
        "<!doctype html><style>body{margin:0;font:14px sans-serif}"
        ".row{height:24px;border-bottom:1px solid #ccc;padding:2px 6px}"
        "</style><body>"));
    for (size_t i = 0; i < row_count; i++) {
        CHECK(append_fmt(&used, "<div class=row>Row %zu</div>", i));
    }
    CHECK(append_str(&used, "</body>"));

    BrowserEngine *engine = create_test_engine();
    if (engine == NULL) return false;
    bool ok = browser_engine_commit_html(
        engine, "https://perf-cull.test/", g_html, used, true);
    NavigationSession *nav = ok ? browser_engine_navigation(engine) : NULL;
    ok = ok && nav != NULL && navigation_complete_layout_sync(nav);
    TilefinchWorkCount cmds_before = tilefinch_work_tally.raster_commands;
    TilefinchWorkCount tiles_before = tilefinch_work_tally.raster_tiles;
    ok = ok && browser_engine_render_frame(engine, NULL);
    *cmds_out = tilefinch_work_tally.raster_commands - cmds_before;
    *tiles_out = tilefinch_work_tally.raster_tiles - tiles_before;
    bool clean = browser_engine_shutdown(engine);
    browser_engine_destroy(engine);
    return ok && clean;
}

/* 14. Painting the top viewport of a 100-row vs 1000-row page must cull
   offscreen commands via the spatial index (flat O(1) raster_commands). */
static bool test_raster_spatial_index_offscreen_culling(void)
{
    uint64_t cmds_s = 0, tiles_s = 0;
    uint64_t cmds_l = 0, tiles_l = 0;
    CHECK(measure_top_viewport_raster_commands(100u, &cmds_s, &tiles_s));
    CHECK(measure_top_viewport_raster_commands(1000u, &cmds_l, &tiles_l));

    uint64_t base = cmds_s == 0 ? 1 : cmds_s;
    bool ok = cmds_s > 0 && tiles_s > 0
        && cmds_l <= base * 2u + 32u
        && tiles_l <= tiles_s * 2u + 2u;
    if (!ok) {
        fprintf(stderr,
                "raster-spatial-culling: cmds %llu->%llu tiles %llu->%llu\n",
                (unsigned long long) cmds_s, (unsigned long long) cmds_l,
                (unsigned long long) tiles_s, (unsigned long long) tiles_l);
    }
    printf("perf-scaling raster-spatial-culling: %s (cmds %llu->%llu, tiles %llu->%llu)\n",
           ok ? "PASS" : "FAIL",
           (unsigned long long) cmds_s, (unsigned long long) cmds_l,
           (unsigned long long) tiles_s, (unsigned long long) tiles_l);
    return ok;
}

/* 15. Scrolling down and returning to already-painted tiles must reuse cached
   tiles and incur 0 glyph misses after ASCII warmup. */
static bool test_raster_scroll_return_tile_and_glyph_reuse(void)
{
    size_t used = 0;
    CHECK(append_str(&used,
        "<!doctype html><style>body{margin:0;font:14px sans-serif}"
        ".row{height:24px;padding:2px 6px}</style><body>"));
    for (size_t i = 0; i < 300u; i++) {
        CHECK(append_fmt(&used, "<div class=row>Item %zu abcdef</div>", i));
    }
    CHECK(append_str(&used, "</body>"));

    BrowserEngine *engine = create_test_engine();
    if (engine == NULL) return false;
    bool ok = browser_engine_commit_html(
        engine, "https://perf-tile-reuse.test/", g_html, used, true);
    NavigationSession *nav = ok ? browser_engine_navigation(engine) : NULL;
    ok = ok && nav != NULL && navigation_complete_layout_sync(nav)
        && browser_engine_render_frame(engine, NULL);
    /* Scroll down 4 steps to warm both the glyph cache and nearby tiles. */
    for (int i = 0; ok && i < 4; i++) {
        ok = browser_engine_scroll_by(engine, 48)
            && browser_engine_render_frame(engine, NULL);
    }
    TilefinchWorkCount tiles_before = tilefinch_work_tally.raster_tiles;
    TilefinchWorkCount glyphs_before = tilefinch_work_tally.glyph_misses;
    /* Scroll back up to already-visited coordinates. */
    for (int i = 0; ok && i < 4; i++) {
        ok = browser_engine_scroll_by(engine, -48)
            && browser_engine_render_frame(engine, NULL);
    }
    uint64_t tiles_delta = tilefinch_work_tally.raster_tiles - tiles_before;
    uint64_t glyphs_delta = tilefinch_work_tally.glyph_misses - glyphs_before;
    /* Every glyph is already cached, and tile cache covers ~192px scrollback
       without re-rasterizing the whole viewport on every step. */
    ok = ok && glyphs_delta == 0 && tiles_delta <= 4u;
    if (!ok) {
        fprintf(stderr,
                "raster-tile-glyph-reuse: tiles=%llu glyph_misses=%llu\n",
                (unsigned long long) tiles_delta,
                (unsigned long long) glyphs_delta);
    }
    bool clean = browser_engine_shutdown(engine);
    browser_engine_destroy(engine);
    printf("perf-budget raster-tile-glyph-reuse: %s (tiles=%llu, glyph_misses=%llu)\n",
           ok && clean ? "PASS" : "FAIL",
           (unsigned long long) tiles_delta,
           (unsigned long long) glyphs_delta);
    return ok && clean;
}

static bool measure_nested_flex(size_t depth,
                                uint64_t *intrinsic_out,
                                uint64_t *flex_basis_out,
                                uint64_t *cache_hits_out)
{
    size_t used = 0;
    CHECK(append_str(&used,
        "<!doctype html><style>body{margin:0}"
        ".wrap{display:inline-block}"
        ".fx{display:flex;flex-direction:row;gap:2px;padding:1px}"
        ".col{display:flex;flex-direction:column;flex:1 1 auto;min-width:0}"
        "</style><body><div class=wrap>"));
    for (size_t d = 0; d < depth; d++) {
        CHECK(append_str(&used, "<div class=fx><div class=col>"));
    }
    CHECK(append_str(&used, "<span>Leaf content text</span>"));
    for (size_t d = 0; d < depth; d++) {
        CHECK(append_str(&used, "</div><div class=col>Side</div></div>"));
    }
    CHECK(append_str(&used, "</div></body>"));

    Budget budget;
    NavigationSession nav;
    CHECK(open_nav_page(&budget, &nav, "https://perf-flex.test/", used, false));
    *intrinsic_out = nav.page.layout.performance.intrinsic_width_visits
        + nav.page.layout.performance.intrinsic_min_visits;
    *flex_basis_out = nav.page.layout.performance.flex_basis_requests;
    *cache_hits_out = nav.page.layout.performance.intrinsic_cache_hits;
    return close_nav_page(&budget, &nav);
}

/* 16. Deeply nested flex containers (depth 4 -> depth 10) must scale linearly
   via the intrinsic-width cache, never exponentially (2^6 = 64x). */
static bool test_scaling_nested_flex_intrinsic_cache(void)
{
    uint64_t iw_s = 0, fb_s = 0, hits_s = 0;
    uint64_t iw_l = 0, fb_l = 0, hits_l = 0;
    CHECK(measure_nested_flex(4u, &iw_s, &fb_s, &hits_s));
    CHECK(measure_nested_flex(10u, &iw_l, &fb_l, &hits_l));

    uint64_t iw_base = iw_s == 0 ? 1 : iw_s;
    uint64_t fb_base = fb_s == 0 ? 1 : fb_s;
    /* Depth 4 -> 10 (2.5x): linear is ~2.5-4x; exponential 2^D would be ~64x. */
    bool ok = iw_l <= iw_base * 8u + 32u
        && fb_l <= fb_base * 8u + 32u
        && hits_l > 0;
    if (!ok) {
        fprintf(stderr,
                "scaling-nested-flex: intrinsic %llu->%llu flex_basis %llu->%llu hits %llu->%llu\n",
                (unsigned long long) iw_s, (unsigned long long) iw_l,
                (unsigned long long) fb_s, (unsigned long long) fb_l,
                (unsigned long long) hits_s, (unsigned long long) hits_l);
    }
    printf("perf-scaling nested-flex-intrinsic: %s (intrinsic %llu->%llu, basis %llu->%llu, hits %llu)\n",
           ok ? "PASS" : "FAIL",
           (unsigned long long) iw_s, (unsigned long long) iw_l,
           (unsigned long long) fb_s, (unsigned long long) fb_l,
           (unsigned long long) hits_l);
    return ok;
}

static bool measure_grid_and_table(size_t rows,
                                   uint64_t *intrinsic_out,
                                   uint64_t *table_shift_out)
{
    size_t used = 0;
    CHECK(append_str(&used,
        "<!doctype html><style>body{margin:0;width:480px}"
        "table{width:100%;border-collapse:collapse}"
        "td{vertical-align:middle;padding:2px}"
        ".g{display:grid;grid-template-columns:1fr 2fr 1fr;gap:2px}"
        "</style><body><table>"));
    for (size_t i = 0; i < rows; i++) {
        CHECK(append_fmt(&used,
            "<tr><td>C%zu</td><td>Middle cell text</td><td>End</td></tr>", i));
    }
    CHECK(append_str(&used, "</table><div class=g>"));
    for (size_t i = 0; i < rows; i++) {
        CHECK(append_fmt(&used, "<div>G%zu</div><div>Body</div><div>R</div>", i));
    }
    CHECK(append_str(&used, "</div></body>"));

    Budget budget;
    NavigationSession nav;
    CHECK(open_nav_page(&budget, &nav, "https://perf-grid-table.test/", used, false));
    *intrinsic_out = nav.page.layout.performance.intrinsic_width_visits
        + nav.page.layout.performance.intrinsic_min_visits;
    *table_shift_out = nav.page.layout.performance.table_cell_shift_visits;
    return close_nav_page(&budget, &nav);
}

/* 17. Tables with vertical-align and 3-column CSS grids must scale linearly
   from 40 to 400 rows (10x), never quadratically (~100x). */
static bool test_scaling_grid_and_table_layout(void)
{
    uint64_t iw_s = 0, ts_s = 0;
    uint64_t iw_l = 0, ts_l = 0;
    CHECK(measure_grid_and_table(40u, &iw_s, &ts_s));
    CHECK(measure_grid_and_table(400u, &iw_l, &ts_l));

    uint64_t iw_base = iw_s == 0 ? 1 : iw_s;
    uint64_t ts_base = ts_s == 0 ? 1 : ts_s;
    bool ok = iw_l <= iw_base * 16u + 64u
        && ts_l <= ts_base * 16u + 64u;
    if (!ok) {
        fprintf(stderr,
                "scaling-grid-table: intrinsic %llu->%llu table_shift %llu->%llu\n",
                (unsigned long long) iw_s, (unsigned long long) iw_l,
                (unsigned long long) ts_s, (unsigned long long) ts_l);
    }
    printf("perf-scaling grid-and-table: %s (intrinsic %llu->%llu, shift %llu->%llu)\n",
           ok ? "PASS" : "FAIL",
           (unsigned long long) iw_s, (unsigned long long) iw_l,
           (unsigned long long) ts_s, (unsigned long long) ts_l);
    return ok;
}

/* 18. A page with a non-matching :has() rule and form-state rules (:checked /
   :invalid) must keep unrelated plain-node mutations O(1) in cascades. */
static bool test_invalidation_nonmatching_has_and_form_state(void)
{
    size_t used = 0;
    CHECK(append_str(&used,
        "<!doctype html><style>body{margin:0}"
        "section:has(.modal.open){background:#fee}"
        "input:checked + label{color:#080}"
        "input:invalid{border-color:#c00}"
        ".row{height:16px}.row.hi{color:#00a}</style><body>"
        "<form><input type=checkbox id=cb><label for=cb>Opt</label></form>"
        "<section id=sec><div id=t class=row>Target</div>"));
    for (size_t i = 0; i < 300u; i++) {
        CHECK(append_fmt(&used, "<div class=row>Plain %zu</div>", i));
    }
    CHECK(append_str(&used, "</section></body>"));

    Budget budget;
    NavigationSession nav;
    CHECK(open_nav_page(&budget, &nav, "https://perf-has-form.test/", used, true));

    reset_host_work_counters();
    CHECK(script_runtime_evaluate_diagnostic(
        nav.page.runtime,
        "const t = document.getElementById('t');"
        "t.classList.add('hi');"
        "const s = document.createElement('span');"
        "s.textContent = 'ok';"
        "t.appendChild(s);",
        "<has-form-mutate>", &nav.page.script_result));
    if (script_runtime_consume_relayout(nav.page.runtime)) {
        CHECK(navigation_relayout(&nav)
              && navigation_complete_layout_sync(&nav));
    }

    TilefinchTestFaults *f = tilefinch_test_faults();
    /* A full-document invalidation would cascade >= 300 nodes; element
       insertion may perform at most 1 batched document_refresh(). */
    bool ok = f->document_refresh_calls <= 1u
        && f->style_for_node_calls <= 30u;
    if (!ok) {
        fprintf(stderr,
                "invalidation-has-form: refresh=%llu cascades=%llu\n",
                f->document_refresh_calls, f->style_for_node_calls);
    }
    bool clean = close_nav_page(&budget, &nav);
    printf("perf-budget invalidation-nonmatching-has-form: %s (cascades=%llu)\n",
           ok && clean ? "PASS" : "FAIL", f->style_for_node_calls);
    return ok && clean;
}

/* 19. Repeated live-collection reads and getBoundingClientRect() calls with
   no intervening DOM mutations must reuse memoized collections and committed
   layout (0 extra layout passes, O(1) liveCollectionReads). */
static bool test_dom_live_collection_and_rect_caching(void)
{
    size_t used = 0;
    CHECK(append_str(&used,
        "<!doctype html><style>body{margin:0}.row{height:16px}</style>"
        "<body><div id=box>"));
    for (size_t i = 0; i < 200u; i++) {
        CHECK(append_fmt(&used, "<div class=row>R%zu</div>", i));
    }
    CHECK(append_str(&used, "</div></body>"));

    Budget budget;
    NavigationSession nav;
    CHECK(open_nav_page(&budget, &nav, "https://perf-dom-cache.test/", used, true));

    TilefinchWorkCount layouts_before = tilefinch_work_tally.layout_passes;
    CHECK(script_runtime_evaluate_diagnostic(
        nav.page.runtime,
        "(() => {"
        "  const stats = globalThis.__tilefinchRetentionStats;"
        "  const box = document.getElementById('box');"
        "  const byClass = document.getElementsByClassName('row');"
        "  const kids = box.children;"
        "  void byClass.length; void kids.length;"
        "  const before = stats.liveCollectionReads;"
        "  let sum = 0;"
        "  for (let i = 0; i < 50; i++) {"
        "    sum += byClass.length + kids.length;"
        "    sum += box.getBoundingClientRect().height;"
        "  }"
        "  const reads = stats.liveCollectionReads - before;"
        "  globalThis.pocSummary = reads + ':' + (sum > 0 ? 1 : 0);"
        "})()",
        "<dom-cache>", &nav.page.script_result));

    unsigned long reads = 9999;
    int sum_ok = 0;
    (void) sscanf(nav.page.script_result.summary, "%lu:%d", &reads, &sum_ok);
    uint64_t layout_delta = tilefinch_work_tally.layout_passes - layouts_before;
    bool ok = sum_ok == 1 && reads == 0 && layout_delta == 0;
    if (!ok) {
        fprintf(stderr,
                "dom-live-collection-rect-cache: reads=%lu sum_ok=%d layouts=%llu summary='%s'\n",
                reads, sum_ok, (unsigned long long) layout_delta,
                nav.page.script_result.summary);
    }
    bool clean = close_nav_page(&budget, &nav);
    printf("perf-budget dom-live-collection-and-rect-cache: %s (reads=%lu, layouts=%llu)\n",
           ok && clean ? "PASS" : "FAIL", reads,
           (unsigned long long) layout_delta);
    return ok && clean;
}

static bool measure_fragment_batch_insert(size_t count,
                                          uint64_t *units_out,
                                          uint64_t *allocs_out,
                                          uint64_t *cascades_out,
                                          uint64_t *refreshes_out)
{
    size_t used = 0;
    CHECK(append_str(&used,
        "<!doctype html><style>body{margin:0}.c{height:12px}</style>"
        "<body><div id=host></div></body>"));

    Budget budget;
    NavigationSession nav;
    CHECK(open_nav_page(&budget, &nav, "https://perf-frag.test/", used, true));

    reset_host_work_counters();
    uint64_t before[SCRIPT_WORK_COUNT] = {0};
    uint64_t after[SCRIPT_WORK_COUNT] = {0};
    (void) script_runtime_work_counters(nav.page.runtime, before);

    char js[384];
    snprintf(js, sizeof(js),
             "(() => {"
             "  const frag = document.createDocumentFragment();"
             "  for (let i = 0; i < %zu; i++) {"
             "    const d = document.createElement('div');"
             "    d.className = 'c'; d.textContent = 'n' + i;"
             "    frag.appendChild(d);"
             "  }"
             "  document.getElementById('host').appendChild(frag);"
             "})()",
             count);
    CHECK(script_runtime_evaluate_diagnostic(
        nav.page.runtime, js, "<frag-insert>", &nav.page.script_result));
    if (script_runtime_consume_relayout(nav.page.runtime)) {
        CHECK(navigation_relayout(&nav)
              && navigation_complete_layout_sync(&nav));
    }
    (void) script_runtime_work_counters(nav.page.runtime, after);
    TilefinchTestFaults *f = tilefinch_test_faults();
    *units_out = after[SCRIPT_WORK_UNITS] - before[SCRIPT_WORK_UNITS];
    *allocs_out = after[SCRIPT_WORK_ALLOCS] - before[SCRIPT_WORK_ALLOCS];
    *cascades_out = f->style_for_node_calls;
    *refreshes_out = f->document_refresh_calls;
    return close_nav_page(&budget, &nav);
}

/* 20. Batch-inserting 40 vs 400 elements via DocumentFragment + one relayout
   must scale linearly in script work, allocs, and cascades, with 0 refreshes. */
static bool test_scaling_fragment_batch_insertion(void)
{
    uint64_t u_s = 0, a_s = 0, c_s = 0, r_s = 0;
    uint64_t u_l = 0, a_l = 0, c_l = 0, r_l = 0;
    CHECK(measure_fragment_batch_insert(40u, &u_s, &a_s, &c_s, &r_s));
    CHECK(measure_fragment_batch_insert(400u, &u_l, &a_l, &c_l, &r_l));

    uint64_t u_base = u_s == 0 ? 1 : u_s;
    uint64_t a_base = a_s == 0 ? 1 : a_s;
    uint64_t c_base = c_s == 0 ? 1 : c_s;
    /* Batch-inserting 400 elements via DocumentFragment must trigger at most
       1 batched document_refresh() (never 400) and scale linearly. */
    bool ok = r_s <= 1u && r_l <= 1u
        && u_l <= u_base * 18u + 1000u
        && a_l <= a_base * 18u + 200u
        && c_l <= c_base * 16u + 64u;
    if (!ok) {
        fprintf(stderr,
                "scaling-fragment-insert: refresh %llu/%llu units %llu->%llu "
                "allocs %llu->%llu cascades %llu->%llu\n",
                (unsigned long long) r_s, (unsigned long long) r_l,
                (unsigned long long) u_s, (unsigned long long) u_l,
                (unsigned long long) a_s, (unsigned long long) a_l,
                (unsigned long long) c_s, (unsigned long long) c_l);
    }
    printf("perf-scaling fragment-batch-insert: %s (units %llu->%llu, allocs %llu->%llu, cascades %llu->%llu)\n",
           ok ? "PASS" : "FAIL",
           (unsigned long long) u_s, (unsigned long long) u_l,
           (unsigned long long) a_s, (unsigned long long) a_l,
           (unsigned long long) c_s, (unsigned long long) c_l);
    return ok;
}

/* 21. Pointer movement across a 400-node plain page (no :hover rules) must
   do 0 style cascades, 0 DOM refreshes, 0 relayouts, and 0 linear box scans. */
static bool test_pointer_move_zero_cascade_and_bounded_hit(void)
{
    size_t used = 0;
    CHECK(append_str(&used,
        "<!doctype html><style>body{margin:0}.row{height:20px}</style><body>"));
    for (size_t i = 0; i < 400u; i++) {
        CHECK(append_fmt(&used, "<div class=row>Row %zu</div>", i));
    }
    CHECK(append_str(&used, "</body>"));

    BrowserEngine *engine = create_test_engine();
    if (engine == NULL) return false;
    bool ok = browser_engine_commit_html(
        engine, "https://perf-pointer.test/", g_html, used, true);
    NavigationSession *nav = ok ? browser_engine_navigation(engine) : NULL;
    ok = ok && nav != NULL && navigation_complete_layout_sync(nav)
        && browser_engine_render_frame(engine, NULL);

    reset_host_work_counters();
    TilefinchTestFaults *f = tilefinch_test_faults();
    f->layout_node_box_scans = 0;
    TilefinchWorkCount layout_before = tilefinch_work_tally.layout_passes;

    for (int i = 0; ok && i < 20; i++) {
        bool activate = false, page_changed = false;
        ok = browser_engine_pointer_event(
            engine, CONTROLLER_POINTER_MOVE, 40 + (i * 15) % 360,
            10 + (i * 12) % 240, &activate, &page_changed);
    }

    uint64_t layout_delta = tilefinch_work_tally.layout_passes - layout_before;
    ok = ok && f->style_for_node_calls == 0
        && f->document_refresh_calls == 0
        && f->layout_node_box_scans == 0
        && layout_delta == 0;
    if (!ok) {
        fprintf(stderr,
                "pointer-move-zero-cascade: cascades=%llu refresh=%llu "
                "box_scans=%llu layouts=%llu\n",
                f->style_for_node_calls, f->document_refresh_calls,
                f->layout_node_box_scans, (unsigned long long) layout_delta);
    }
    bool clean = browser_engine_shutdown(engine);
    browser_engine_destroy(engine);
    printf("perf-budget pointer-move-zero-cascade: %s\n",
           ok && clean ? "PASS" : "FAIL");
    return ok && clean;
}

static bool measure_eventsource_stream(size_t event_count,
                                       uint64_t *units_out,
                                       uint64_t *allocs_out)
{
    Budget budget;
    budget_init(&budget, 16u * MIB);
    if (!budget_install_lexbor(&budget)) return false;
    PocDocument document;
    static const char page[] = "<!doctype html><body>sse</body>";
    if (!document_parse(&document, &budget, page, sizeof(page) - 1u, 17)) {
        return false;
    }
    ScriptRuntimeOptions options = {
        .defer_document_scripts = true,
        .allow_test_network_primitive_overrides = true,
    };
    if (!viewport_context_init(&options.viewport, 480, 272, 480, 272)) {
        document_destroy(&document);
        return false;
    }
    ScriptResult result = {0};
    ScriptRuntime *runtime = script_runtime_create_configured(
        &document, &budget, 8u * MIB, 2000, "https://perf-sse.test/",
        &options, &result);
    if (runtime == NULL) {
        document_destroy(&document);
        return false;
    }
    bool ok = script_runtime_evaluate_diagnostic(
        runtime,
        "globalThis.sseCount = 0;"
        "__tilefinchEventSourceStart = () => 1;"
        "__tilefinchEventSourceClose = () => {};"
        "globalThis.es = new EventSource('/stream');"
        "es.onmessage = (e) => { if (e.data.length > 0) globalThis.sseCount++; };"
        "__tilefinchDeliverEventSource(1, 'open', '', 'https://perf-sse.test');",
        "<sse-setup>", &result);
    uint64_t before[SCRIPT_WORK_COUNT] = {0};
    uint64_t after[SCRIPT_WORK_COUNT] = {0};
    (void) script_runtime_work_counters(runtime, before);

    char js[512];
    snprintf(js, sizeof(js),
             "(() => {"
             "  for (let i = 0; i < %zu; i++) {"
             "    __tilefinchDeliverEventSource(1, 'chunk', "
             "      'id: ' + i + '\\ndata: token-' + i + '\\n\\n', 'https://perf-sse.test');"
             "  }"
             "  es.close();"
             "  globalThis.pocSummary = String(globalThis.sseCount);"
             "})()",
             event_count);
    ok = ok && script_runtime_evaluate_diagnostic(runtime, js, "<sse-feed>", &result);
    (void) script_runtime_work_counters(runtime, after);
    unsigned long delivered = strtoul(result.summary, NULL, 10);
    *units_out = after[SCRIPT_WORK_UNITS] - before[SCRIPT_WORK_UNITS];
    *allocs_out = after[SCRIPT_WORK_ALLOCS] - before[SCRIPT_WORK_ALLOCS];
    script_runtime_destroy(runtime);
    document_destroy(&document);
    return ok && delivered == event_count && budget.current == 0;
}

/* 22. Streaming 40 vs 400 SSE events through EventSource must scale linearly
   in work units and JS allocs (guards against quadratic buffer rescanning). */
static bool test_scaling_eventsource_sse_streaming(void)
{
    uint64_t u_s = 0, a_s = 0;
    uint64_t u_l = 0, a_l = 0;
    CHECK(measure_eventsource_stream(40u, &u_s, &a_s));
    CHECK(measure_eventsource_stream(400u, &u_l, &a_l));

    uint64_t u_base = u_s == 0 ? 1 : u_s;
    uint64_t a_base = a_s == 0 ? 1 : a_s;
    bool ok = u_l <= u_base * 18u + 1000u
        && a_l <= a_base * 18u + 500u;
    if (!ok) {
        fprintf(stderr,
                "scaling-eventsource-sse: units %llu->%llu allocs %llu->%llu\n",
                (unsigned long long) u_s, (unsigned long long) u_l,
                (unsigned long long) a_s, (unsigned long long) a_l);
    }
    printf("perf-scaling eventsource-sse: %s (units %llu->%llu, allocs %llu->%llu)\n",
           ok ? "PASS" : "FAIL",
           (unsigned long long) u_s, (unsigned long long) u_l,
           (unsigned long long) a_s, (unsigned long long) a_l);
    return ok;
}

static bool measure_cookie_and_css_allocs(size_t count,
                                          uint64_t *cookie_allocs_out,
                                          uint64_t *css_allocs_out)
{
    Budget budget;
    budget_init(&budget, 16u * MIB);
    BrowserSession session;
    if (!browser_session_init(&session, &budget, 256u * 1024u)) return false;

    size_t before_cookies = budget.allocation_count;
    for (size_t i = 0; i < count; i++) {
        char url[96], header[96];
        snprintf(url, sizeof(url), "https://sub%zu.site%zu.example/",
                 i % 8u, i / 8u);
        snprintf(header, sizeof(header), "k%zu=val%zu; Path=/", i, i);
        if (!browser_session_cookie_set_http(&session, url, header)) {
            browser_session_destroy(&session);
            return false;
        }
    }
    char out[2048];
    for (size_t i = 0; i < 20u; i++) {
        char url[96];
        snprintf(url, sizeof(url), "https://sub%zu.site%zu.example/",
                 i % 8u, (i / 8u) % (count / 8u + 1u));
        (void) browser_session_cookie_header(&session, url, out, sizeof(out));
    }
    *cookie_allocs_out = budget.allocation_count - before_cookies;
    browser_session_destroy(&session);
    if (budget.current != 0) return false;

    /* CSS parser scaling without @import candidates (10x rule count). */
    size_t used = 0;
    CHECK(append_str(&used, "<!doctype html><style>"));
    for (size_t i = 0; i < count * 3u; i++) {
        CHECK(append_fmt(&used, ".p%zu{color:#123456;margin-top:2px;padding:1px}", i));
    }
    CHECK(append_str(&used, "</style><body></body>"));
    if (!budget_install_lexbor(&budget)) return false;
    PocDocument css_doc;
    if (!document_parse(&css_doc, &budget, g_html, used, 64)) return false;
    Stylesheet sheet;
    size_t before_css = budget.allocation_count;
    if (!stylesheet_build(&sheet, &budget, &css_doc, 480)) {
        document_destroy(&css_doc);
        return false;
    }
    *css_allocs_out = budget.allocation_count - before_css;
    stylesheet_destroy(&sheet);
    document_destroy(&css_doc);
    return budget.current == 0;
}

/* 23. Cookie-jar multi-site inserts/lookups and CSS parser rule compilation
   must scale linearly in heap allocations from 30 to 300 (10x). */
static bool test_scaling_cookie_jar_and_css_parser(void)
{
    uint64_t ck_s = 0, css_s = 0;
    uint64_t ck_l = 0, css_l = 0;
    CHECK(measure_cookie_and_css_allocs(30u, &ck_s, &css_s));
    CHECK(measure_cookie_and_css_allocs(300u, &ck_l, &css_l));

    uint64_t ck_base = ck_s == 0 ? 1 : ck_s;
    uint64_t css_base = css_s == 0 ? 1 : css_s;
    bool ok = ck_l <= ck_base * 18u + 64u
        && css_l <= css_base * 18u + 64u;
    if (!ok) {
        fprintf(stderr,
                "scaling-cookie-css: cookie_allocs %llu->%llu css_allocs %llu->%llu\n",
                (unsigned long long) ck_s, (unsigned long long) ck_l,
                (unsigned long long) css_s, (unsigned long long) css_l);
    }
    printf("perf-scaling cookie-jar-and-css-parser: %s (cookie_allocs %llu->%llu, css_allocs %llu->%llu)\n",
           ok ? "PASS" : "FAIL",
           (unsigned long long) ck_s, (unsigned long long) ck_l,
           (unsigned long long) css_s, (unsigned long long) css_l);
    return ok;
}

static uint64_t expired_slice(void *context)
{
    (void)context;
    return UINT64_C(9000000);
}

static bool cancel_preparation(void *context, const char *phase, size_t units)
{
    (void)context;
    (void)units;
    return strcmp(phase, "layout-prepare") != 0;
}

static bool test_text_style_checkpoint(void)
{
    static LayoutContext ctx;
    LayoutDocument layout = {0};
    ctx.layout = &layout;
    lxb_dom_node_t text = {.type = LXB_DOM_NODE_TYPE_TEXT};
    TilefinchPlatformServices services = {
        .monotonic_time_ns = expired_slice, .cooperate = cancel_preparation
    };
    tilefinch_platform_set_services(&services);
    unsigned visits = 0;
    while (visits < 1024 && !ctx.cancelled) {
        ComputedStyle result;
        layout_style_for_node_into(&ctx, &text, NULL, &result);
        visits++;
    }
    tilefinch_platform_set_services(NULL);
    printf("text preparation: %u visits, cancelled %d\n", visits, ctx.cancelled);
    CHECK(ctx.cancelled && visits <= 8 && !ctx.style_cache_misses && !ctx.style_cache_hits);
    return true;
}

int main(void)
{
    bool ok = true;
    ok &= test_scroll_tick_zero_work();
    ok &= test_focus_move_bounded_work();
    ok &= test_text_edit_no_document_refresh();
    ok &= test_plain_page_zero_feature_tax();
    ok &= test_canvas_2d_transform_bounded_allocs();
    ok &= test_scaling_indexed_style_rules();
    ok &= test_scaling_calc_var_and_quoted_props();
    ok &= test_scaling_mutation_observers_linear();
    ok &= test_scaling_sibling_class_toggle();
    ok &= test_scaling_layout_lists_and_floats();
    ok &= test_scaling_motion_rules_keyed();
    ok &= test_scaling_indexeddb_transaction_queue(false);
    ok &= test_scaling_indexeddb_transaction_queue(true);
    ok &= test_text_style_checkpoint();
    ok &= test_intl_segmenter_ascii_and_rtf_subtags();
    ok &= test_raster_spatial_index_offscreen_culling();
    ok &= test_raster_scroll_return_tile_and_glyph_reuse();
    ok &= test_scaling_nested_flex_intrinsic_cache();
    ok &= test_scaling_grid_and_table_layout();
    ok &= test_invalidation_nonmatching_has_and_form_state();
    ok &= test_dom_live_collection_and_rect_caching();
    ok &= test_scaling_fragment_batch_insertion();
    ok &= test_pointer_move_zero_cascade_and_bounded_hit();
    ok &= test_scaling_eventsource_sse_streaming();
    ok &= test_scaling_cookie_jar_and_css_parser();
    if (!ok) {
        fprintf(stderr, "tilefinch-perf-work-budgets: FAILED\n");
        return 1;
    }
    printf("tilefinch-perf-work-budgets: ALL PASSED\n");
    return 0;
}

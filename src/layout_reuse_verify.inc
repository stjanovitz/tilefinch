/* Host-only validation, compiled out of the PSP and trace-free builds
   (included by layout_reuse.c under !TILEFINCH_NO_TRACE).

   TILEFINCH_TRACE_INVALIDATION_VERIFY=1: every computed style a build takes
   from retained state is re-resolved straight from the sheet (reuse cache
   and retained matched-rule lists bypassed) and compared byte for byte, the
   borrowed strings by what they spell:

     - a reuse-cache hit (from=cache): the entry survived every
       invalidation since it was stored, so a difference is a change the
       invalidation missed;
     - a miss resolved through the retained matched-rule lists
       (from=lists): a list the token invalidation kept stale;
     - a ::before/::after/::placeholder the cache remembers as absent
       (from=pseudo) that now generates content.

   The bar is the page's cache: builds from the load commit on and every
   mutation-driven build. A streaming preview's cache (the one cache that
   withholds retained matched-rule lists while the parser still appends,
   until the commit adopts it) is checked too, but its differences count
   apart as `streaming`, outside `mismatches`.

   Each difference prints (the first eight per period)

     invalidation-verify-diff from=cache phase=page node=html>body>div#a.b>span:2 fields=color,display

   and every build period (layout_reuse_cache_prepare to the next one, and
   the cache's teardown) prints a summary when it checked anything:

     invalidation-verify checked=N cache=H lists=L pseudo=P mismatches=M streaming=S

   The check resolves every served style a second time, so it is for proving
   equality, never for timing.

   The switch, the comparison and the report's node path are shared with
   the checkers of the other caches (cache_verify.h); while this check
   resolves, those are off. */
#include "cache_verify.h"
#include "style_cache_internal.h"

static struct {
    size_t checked, cache, lists, pseudo, mismatches, streaming, printed;
} layout_verify;

static bool layout_verify_enabled(void)
{
    return cache_verify_idle();
}

static void layout_verify_summary(void)
{
    if (!cache_verify_switch() || layout_verify.checked == 0) return;
    fprintf(stderr,
            "invalidation-verify checked=%zu cache=%zu lists=%zu pseudo=%zu "
            "mismatches=%zu streaming=%zu\n", layout_verify.checked,
            layout_verify.cache, layout_verify.lists, layout_verify.pseudo,
            layout_verify.mismatches, layout_verify.streaming);
    layout_verify.checked = layout_verify.cache = layout_verify.lists = 0;
    layout_verify.pseudo = layout_verify.mismatches = 0;
    layout_verify.streaming = 0;
    layout_verify.printed = 0;
}

/* A streaming preview's cache, until the page adopts it. */
static bool layout_verify_streaming(const LayoutReuseCache *cache)
{
    return cache != NULL && cache->streaming_preview;
}

static void layout_verify_report(const char *from, bool streaming,
                                 lxb_dom_node_t *node, const char *fields)
{
    if (streaming) layout_verify.streaming++;
    else layout_verify.mismatches++;
    if (layout_verify.printed++ >= 8) return;
    char path[512];
    cache_verify_path(node, path, sizeof(path));
    fprintf(stderr, "invalidation-verify-diff from=%s phase=%s node=%s "
            "fields=%s\n", from, streaming ? "streaming" : "page", path,
            fields);
}

static void layout_resolve_canonical_style(
    const Stylesheet *sheet, const FontSet *fonts,
    const WebFontSet *web_fonts, lxb_dom_node_t *node,
    const ComputedStyle *parent, ComputedStyle *result,
    bool *font_dependent, StyleRetainedMatches *matches);

/* `served` (from the cache, or resolved through retained lists) against a
   resolution straight from the sheet. */
static void layout_verify_served(const LayoutReuseCache *cache,
                                 const Stylesheet *sheet,
                                 const FontSet *fonts, lxb_dom_node_t *node,
                                 const ComputedStyle *parent,
                                 const ComputedStyle *served, bool hit)
{
    if (sheet == NULL || node == NULL || !layout_verify_enabled()) return;
    CacheVerifyFrame frame;
    cache_verify_hold(sheet, &frame);
    StyleRetainedMatches *previous = style_retained_matches_attach(sheet,
                                                                   NULL);
    ComputedStyle fresh;
    bool font_dependent = false;
    layout_resolve_canonical_style(sheet, fonts,
                                   stylesheet_web_font_set(sheet), node,
                                   parent, &fresh, &font_dependent, NULL);
    (void) style_retained_matches_attach(sheet, previous);
    cache_verify_release(sheet, &frame);
    /* A var() expansion cut at a bound depends on what the build's table
       held when it ran: no judge of a style resolved before. */
    if (frame.unusable) return;
    layout_verify.checked++;
    if (hit) layout_verify.cache++;
    else layout_verify.lists++;
    if (cache_verify_styles_equal(served, &fresh)) return;
    char fields[384];
    cache_verify_style_fields(served, &fresh, fields, sizeof(fields));
    layout_verify_report(hit ? "cache" : "lists",
                         layout_verify_streaming(cache), node, fields);
}

void layout_reuse_verify_pseudo_absent(const LayoutReuseCache *cache,
                                       const Stylesheet *sheet,
                                       lxb_dom_node_t *node,
                                       PseudoElement pseudo,
                                       const ComputedStyle *parent)
{
    if (sheet == NULL || node == NULL || !layout_verify_enabled()) return;
    CacheVerifyFrame frame;
    cache_verify_hold(sheet, &frame);
    StyleRetainedMatches *previous = style_retained_matches_attach(sheet,
                                                                   NULL);
    ComputedStyle fresh = style_for_layout_pseudo(sheet, node, pseudo,
                                                  parent);
    (void) style_retained_matches_attach(sheet, previous);
    cache_verify_release(sheet, &frame);
    /* While a one-pass container log runs, an answer may move with the
       live boxes; the log re-checks every answer and a moved one rebuilds
       the pass, clearing the absences (layout_reuse_container_state_changed). */
    if (frame.unusable) return;
    layout_verify.checked++;
    layout_verify.pseudo++;
    if (fresh.generated_content)
        layout_verify_report("pseudo", layout_verify_streaming(cache), node,
                             "generated_content");
}

#ifndef TILEFINCH_LAYOUT_TEXT_RUN_H
#define TILEFINCH_LAYOUT_TEXT_RUN_H

#include "layout_internal.h"

/* Resolved once for a run; no retained pointers to transient styles. */
typedef struct {
    const FontFace *face;
    FontFamily family;
    int size_fixed, scale, spacing;
    TextTransformMode transform;
    bool synthetic_bold, metric_bold, kerning;
} LayoutTextRun;

void layout_resolve_text_run(LayoutTextRun *run, const LayoutContext *context,
                             const ComputedStyle *style);
/* Space advance in 26.6, before the line adds letter spacing. */
int layout_run_space(LayoutReuseCache *cache, const LayoutTextRun *run,
                     int word_spacing);

static inline int layout_run_width(LayoutReuseCache *cache,
                                   const LayoutTextRun *run,
                                   const char *text, size_t length)
{
    return layout_text_measure(cache, run->face, run->family, text, length,
        run->size_fixed, run->synthetic_bold, run->metric_bold,
        run->scale, run->spacing, run->transform, run->kerning);
}

static inline TextTransformMode layout_piece_transform(
    TextTransformMode mode, bool continuation)
{
    return continuation && mode == TEXT_TRANSFORM_CAPITALIZE
        ? TEXT_TRANSFORM_NONE : mode;
}

#endif

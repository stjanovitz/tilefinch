#ifndef TILEFINCH_CANVAS_LIMITS_H
#define TILEFINCH_CANVAS_LIMITS_H

#include <stdbool.h>
#include <stddef.h>

#define CANVAS_2D_DEFAULT_WIDTH 480u
#define CANVAS_2D_DEFAULT_HEIGHT 272u
#define CANVAS_2D_DEFAULT_SURFACE_BYTES (512u * 1024u)
#define CANVAS_2D_DEFAULT_PUBLICATION_BYTES (1024u * 1024u)
#define CANVAS_2D_MAX_DIMENSION 4096u
#define CANVAS_2D_MAX_SURFACE_BYTES (4u * 1024u * 1024u)
#define CANVAS_2D_MAX_PUBLICATION_BYTES (16u * 1024u * 1024u)

/* Trusted embedder settings, independent of framebuffer/layout dimensions.
   These are RGBA ceilings, not memory reservations. Zero in all fields
   selects the PSP defaults, including for standalone script runtimes. */
typedef struct {
    unsigned maximum_width;
    unsigned maximum_height;
    size_t maximum_surface_bytes;
    size_t maximum_publication_bytes;
} Canvas2DLimits;

static inline bool canvas_2d_limits_default_requested(Canvas2DLimits limits)
{
    return limits.maximum_width == 0u && limits.maximum_height == 0u
        && limits.maximum_surface_bytes == 0u
        && limits.maximum_publication_bytes == 0u;
}

static inline Canvas2DLimits canvas_2d_default_limits(void)
{
    return (Canvas2DLimits) {
        CANVAS_2D_DEFAULT_WIDTH, CANVAS_2D_DEFAULT_HEIGHT,
        CANVAS_2D_DEFAULT_SURFACE_BYTES, CANVAS_2D_DEFAULT_PUBLICATION_BYTES
    };
}

static inline bool canvas_2d_limits_valid(Canvas2DLimits limits)
{
    return canvas_2d_limits_default_requested(limits)
        || (limits.maximum_width != 0u
            && limits.maximum_width <= CANVAS_2D_MAX_DIMENSION
            && limits.maximum_height != 0u
            && limits.maximum_height <= CANVAS_2D_MAX_DIMENSION
            && limits.maximum_surface_bytes >= 4u
            && limits.maximum_surface_bytes <= CANVAS_2D_MAX_SURFACE_BYTES
            && limits.maximum_surface_bytes % 4u == 0u
            && limits.maximum_publication_bytes >= limits.maximum_surface_bytes
            && limits.maximum_publication_bytes <= CANVAS_2D_MAX_PUBLICATION_BYTES);
}

#endif

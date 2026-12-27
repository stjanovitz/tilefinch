#ifndef TILEFINCH_IMAGE_SVG_DECODE_INTERNAL_H
#define TILEFINCH_IMAGE_SVG_DECODE_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "tilefinch/budget.h"

/* A font-family the engine resolved: this and the FontFamily's number. */
#define SVG_FONT_FAMILY_MARK "tf-"

/* Rasterizes SVG markup. On entry *width and *height are the raster size
   wanted (zero for the document's own size, rounded up); the picture is
   scaled uniformly to fit it. On success they hold the raster's size.
   Returns NULL on failure, including while another rasterization is in
   progress (image_svg_decode_busy). */
bool image_svg_decode_busy(void);
/* Gives `point` the outlines of the shapes of terminated markup, which it
   cuts up, curves as short lines; `starts` begins a new one. False while
   another decode runs, without memory, or for markup it cannot read. */
bool image_svg_outline(Budget *budget, char *markup,
                       void (*point)(void *opaque, float x, float y,
                                     bool starts), void *opaque);
typedef bool (*ImageSvgOversizeTarget)(void *opaque, int source_width,
                                      int source_height, bool painted,
                                      int *width, int *height);
/* The target is consulted with `painted` true first when the document has
   no natural size (its root gives no width and height, only a viewBox):
   returning true rasterizes it at *width x *height, the size its uses
   paint it (the viewBox size, whose ratio layout keeps, is still reported
   as the source size). Otherwise it is
   consulted, with `painted` false, only when the intrinsic raster exceeds
   the quota. Successful ordinary decodes are unchanged; intrinsic dimensions remain
   separate from the returned pixels. Refused allocations are never retried.
   On a NULL return, *limited (when not NULL) tells why: true when the
   decode was refused by this engine's limits rather than by the markup,
   that is for memory (a Budget refusal while parsing or rasterizing), the
   decoded-bytes quota, a declined or missing oversize target, an
   intrinsic size past 32767 px, nesting past the parser's depth limits or
   re-entry; false for markup no decoder
   takes, which fails the same way every time. */
unsigned char *image_svg_decode_bounded(
    const void *data, size_t length, Budget *budget,
    size_t maximum_decoded_bytes, int *width, int *height,
    ImageSvgOversizeTarget target, void *opaque,
    int *source_width, int *source_height, bool *limited);
/* As image_svg_decode_bounded, and once the markup is parsed `defer` (when
   not NULL) sees its intrinsic size first: returning true skips the raster.
   The call then returns NULL with *deferred set, *limited false and the
   intrinsic size in *width, *height, *source_width and *source_height, so
   a caller can keep the markup and rasterize it later without parsing it
   twice now. With `kept` not NULL, a deferred document's parse is also
   kept in *kept when it holds keep_limit bytes or fewer
   (image_svg_parse_bytes), so the later raster need not parse it again;
   it holds budget memory until image_svg_parse_rasterize or
   image_svg_parse_release. */
typedef bool (*ImageSvgDefer)(void *opaque, int source_width,
                              int source_height);
typedef struct ImageSvgParse ImageSvgParse;
typedef enum {
    IMAGE_SVG_LIMIT_OTHER,
    IMAGE_SVG_LIMIT_TRANSIENT,
    /* The document holds a raster picture and the image decoder is in use:
       the same bytes can be drawn once image_decode_busy() ends. */
    IMAGE_SVG_LIMIT_BUSY,
    IMAGE_SVG_LIMIT_BUDGET,
    IMAGE_SVG_LIMIT_SIZE
} ImageSvgLimitReason;
typedef struct {
    ImageSvgLimitReason reason;
    /* Bytes short at the allocation that refused, or zero if the
       allocation failed even though its charge fit the page Budget. */
    size_t budget_shortfall;
    /* Not a limit: the root has a viewBox and does not ask to be stretched
       (ImageResource.keeps_ratio). Set for a parsed document. */
    bool keeps_ratio;
    /* Nor this: for a root without a viewBox that shows what overflows it,
       the left, top, right and bottom of the root and all it draws. */
    int drawn[4];
} ImageSvgLimit;
unsigned char *image_svg_decode_deferrable(
    const void *data, size_t length, Budget *budget,
    size_t maximum_decoded_bytes, int *width, int *height,
    ImageSvgOversizeTarget target, void *opaque,
    ImageSvgDefer defer, void *defer_opaque,
    int *source_width, int *source_height, bool *limited, bool *deferred,
    size_t keep_limit, ImageSvgParse **kept, ImageSvgLimit *limit);
/* A copy of serialized markup whose root has a width and a height with
   those of `box` (x, y, width, height) in their place and, if `placed`, the
   box as its viewBox. NULL without memory, or with *copied zero when the
   root has no such pair. */
char *image_svg_markup_for_box(Budget *budget, const char *data,
                               size_t length, const int box[4], bool placed,
                               size_t *copied);
/* Whether `parse` was made from exactly these markup bytes. */
bool image_svg_parse_matches(const ImageSvgParse *parse, const void *data,
                             size_t length);
/* Whether its raster has to wait for the image decoder (see
   IMAGE_SVG_LIMIT_BUSY). */
bool image_svg_parse_waits(const ImageSvgParse *parse);
/* Budget bytes a kept parse holds (its markup copy, document and clip
   state). */
size_t image_svg_parse_bytes(const ImageSvgParse *parse);
/* Rasterizes a kept parse at *width x *height (scaled uniformly to fit,
   as image_svg_decode does for that size), within maximum_decoded_bytes,
   and releases the parse, whatever the outcome. NULL on failure,
   including while another rasterization is in progress. */
unsigned char *image_svg_parse_rasterize(ImageSvgParse *parse,
                                         size_t maximum_decoded_bytes,
                                         int *width, int *height);
void image_svg_parse_release(ImageSvgParse *parse);
/* The shapes of the markup at a point of the picture drawn at width x
   height, front to back: the numbers their ids hold, twice over, plus one
   for a shape whose inside counts without a fill. Returns how many. */
size_t image_svg_shapes_at(const char *data, size_t length, Budget *budget,
                           int width, int height, float x, float y,
                           unsigned *ids, size_t capacity);
/* Documents parsed by this decoder since start (a work counter). */
size_t image_svg_parse_count(void);
/* Time this decoder spent since start, when image profiling is on (host
   traces and validation builds; zero otherwise): parsing markup,
   rasterizing parsed documents, and inside the cooperation hooks either
   ran (already counted in the other two). */
typedef struct {
    uint64_t parse_us;
    uint64_t raster_us;
    uint64_t cooperate_us;
    size_t rasters;
} ImageSvgDecodeProfile;
void image_svg_decode_profile(ImageSvgDecodeProfile *profile);
unsigned char *image_svg_decode(const void *data, size_t length,
                                Budget *budget,
                                size_t maximum_decoded_bytes,
                                int *width, int *height);

#endif

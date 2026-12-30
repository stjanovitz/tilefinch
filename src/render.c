/* The tile cache (tilefinch/render.h): the decoded, held and scaled image
   caches painting reads, tile slots, frame composition, frame and idle
   work, layout sync and the cache's lifetime. The rasterizer, the overlay
   layers and canvas fast frames are units under src/render/
   (render_internal.h lists them). */

#include "render/render_internal.h"

static void decoded_image_evict(TileCache *cache, size_t index)
{
    DecodedImageCacheEntry *entry = &cache->decoded_images[index];
    if (!entry->valid) return;
    if (entry->pixels != NULL) {
        image_resource_free_decoded(cache->budget, entry->pixels);
        cache->decoded_image_cache_bytes =
            cache->decoded_image_cache_bytes >= entry->bytes
            ? cache->decoded_image_cache_bytes - entry->bytes : 0;
        cache->decoded_image_evictions++;
    }
    memset(entry, 0, sizeof(*entry));
}

static void decoded_image_clear(TileCache *cache)
{
    for (size_t i = 0; i < TILEFINCH_IMAGE_CACHE_ENTRIES; i++) {
        decoded_image_evict(cache, i);
    }
}

static size_t decoded_image_lru(const TileCache *cache)
{
    size_t victim = TILEFINCH_IMAGE_CACHE_ENTRIES;
    for (size_t i = 0; i < TILEFINCH_IMAGE_CACHE_ENTRIES; i++) {
        if (!cache->decoded_images[i].valid) return i;
        if (victim == TILEFINCH_IMAGE_CACHE_ENTRIES
            || cache->decoded_images[i].last_used
               < cache->decoded_images[victim].last_used) victim = i;
    }
    return victim;
}

static size_t decoded_image_oldest_valid(const TileCache *cache)
{
    size_t victim = TILEFINCH_IMAGE_CACHE_ENTRIES;
    for (size_t i = 0; i < TILEFINCH_IMAGE_CACHE_ENTRIES; i++) {
        if (!cache->decoded_images[i].valid) continue;
        if (victim == TILEFINCH_IMAGE_CACHE_ENTRIES
            || cache->decoded_images[i].last_used
               < cache->decoded_images[victim].last_used) victim = i;
    }
    return victim;
}

static DecodedImageCacheEntry *decoded_image_insert(
    TileCache *cache, const void *identity, uint64_t serial, int width, int height,
    unsigned char *pixels, bool failed)
{
    size_t bytes = pixels != NULL ? budget_usable_size(pixels) : 0;
    if (bytes > TILEFINCH_DECODED_IMAGE_CACHE_BYTES) return NULL;
    while (bytes != 0
           && (cache->decoded_image_cache_bytes
                   > TILEFINCH_DECODED_IMAGE_CACHE_BYTES
               || bytes > TILEFINCH_DECODED_IMAGE_CACHE_BYTES
                          - cache->decoded_image_cache_bytes)) {
        size_t victim = decoded_image_oldest_valid(cache);
        if (victim == TILEFINCH_IMAGE_CACHE_ENTRIES) break;
        decoded_image_evict(cache, victim);
    }
    if (cache->decoded_image_cache_bytes > TILEFINCH_DECODED_IMAGE_CACHE_BYTES
        || bytes > TILEFINCH_DECODED_IMAGE_CACHE_BYTES
                   - cache->decoded_image_cache_bytes) return NULL;
    size_t slot = decoded_image_lru(cache);
    if (slot == TILEFINCH_IMAGE_CACHE_ENTRIES) return NULL;
    if (cache->decoded_images[slot].valid) decoded_image_evict(cache, slot);
    DecodedImageCacheEntry *entry = &cache->decoded_images[slot];
    *entry = (DecodedImageCacheEntry) {
        .identity = identity,
        .serial = serial,
        .pixels = pixels,
        .width = width,
        .height = height,
        .bytes = bytes,
        .last_used = ++cache->clock,
        .valid = true,
        .failed = failed
    };
    cache->decoded_image_cache_bytes += bytes;
    return entry;
}

/* The held decode for this key, borrowed until image_command_done. */
static const unsigned char *held_image_find(TileCache *cache,
                                            const HeldImageDecode *key,
                                            bool allow_grayscale)
{
    HeldImageDecode *held = &cache->held_image;
    if (!held->valid || held->borrowed || held->full != key->full
        || held->identity != key->identity || held->serial != key->serial
        || held->source_width != key->source_width
        || held->source_height != key->source_height
        || held->width != key->width || held->height != key->height
        || (held->grayscale && !allow_grayscale)) return NULL;
    held->borrowed = true;
    cache->held_image_hits++;
    return held->pixels;
}

/* Keeps a decode no cache can hold for the rest of the pass; false (the
   caller frees it after its command) while another command paints from
   the held one. */
static bool held_image_take(TileCache *cache, HeldImageDecode key,
                            unsigned char *pixels)
{
    if (!cache->hold_decodes || cache->held_image.borrowed) return false;
    (void) held_image_release(cache);
    key.pixels = pixels;
    key.valid = key.borrowed = true;
    cache->held_image = key;
    return true;
}

size_t tile_cache_reclaim_held_image(TileCache *cache)
{
    if (cache == NULL || cache->budget == NULL) return 0;
    size_t released = held_image_release(cache);
    if (released != 0) cache->held_image_reclaims++;
    return released;
}

static size_t render_image_retry_free(const TileCache *cache,
                                      const ImageResource *target);
static bool render_image_refused(const TileCache *cache,
                                 size_t failures_before,
                                 size_t injected_before);

static const unsigned char *decoded_image_pixels(
    TileCache *cache, const ImageResource *image,
    unsigned char **temporary)
{
    *temporary = NULL;
    /* A WebGL frame still being drawn is never shown: its last complete
       frame is, or nothing before the first (images_canvas_frame_hold). */
    if (image->is_canvas) {
        if (image->canvas_frame_open) return image->canvas_held_frame;
        if (image->canvas_native.authoritative)
            (void) image_resource_materialize_native_canvas((ImageResource *) image);
        if (image->pixels != NULL) image_canvas_sampled_for_paint(image);
    }
    if (image->pixels != NULL) return image->pixels;
    const void *identity = image_resource_backing_identity(image);
    if (identity == NULL) identity = image;
    uint64_t serial = image_cache_serial(cache, image);
    HeldImageDecode key = {
        .identity = identity, .serial = serial, .full = true,
        .source_width = image->width, .source_height = image->height,
        .width = image->width, .height = image->height,
        .pixel_width = image->width, .pixel_height = image->height
    };
    const unsigned char *held = held_image_find(cache, &key, false);
    if (held != NULL) return held;
    for (size_t i = 0; i < TILEFINCH_IMAGE_CACHE_ENTRIES; i++) {
        DecodedImageCacheEntry *entry = &cache->decoded_images[i];
        if (!entry->valid || entry->identity != identity
            || entry->serial != serial
            || entry->width != image->width || entry->height != image->height) {
            continue;
        }
        entry->last_used = ++cache->clock;
        if (entry->failed) {
            /* Refused for memory: retried once more Budget is free. */
            if (entry->retry_free_bytes == 0) return NULL;
            (void) held_image_release(cache);
            if (budget_remaining(cache->budget) < entry->retry_free_bytes)
                return NULL;
            decoded_image_evict(cache, i);
            break;
        }
        cache->decoded_image_hits++;
        return entry->pixels;
    }
    (void) held_image_release(cache);
    unsigned char *pixels = NULL;
    size_t injected_before = cache->budget->injected_failure_count;
    size_t failures_before = cache->budget->failure_count;
    uint64_t decode_started = render_now_us();
    ImageDecodeStatus decode_status = image_resource_decode_checked(
        image, cache->budget, &pixels);
    uint64_t decode_elapsed = render_now_us() - decode_started;
    cache->decoded_image_us += decode_elapsed;
    if (decode_elapsed > cache->max_decoded_image_us) {
        cache->max_decoded_image_us = decode_elapsed;
    }
    if (decode_status != IMAGE_DECODE_SUCCEEDED) {
        cache->decoded_image_failures++;
        if (decode_status == IMAGE_DECODE_DETERMINISTIC_FAILURE) {
            (void) decoded_image_insert(cache, identity, serial, image->width,
                                        image->height, NULL, true);
        } else if (render_image_refused(cache, failures_before,
                                        injected_before)) {
            DecodedImageCacheEntry *entry = decoded_image_insert(
                cache, identity, serial, image->width, image->height, NULL,
                true);
            if (entry != NULL)
                entry->retry_free_bytes = render_image_retry_free(cache,
                                                                  image);
        }
        return NULL;
    }
    cache->decoded_image_builds++;
    /* A photo over its preview can evict it on every tile, then get
       evicted in turn. Bypass storage only for a conflicting smaller
       decode of the same aspect ratio. This is an admission hint only;
       each layer still paints from its own pixels. */
    size_t bytes = budget_usable_size(pixels);
    if (cache->hold_decodes && bytes > TILEFINCH_DECODED_IMAGE_CACHE_BYTES / 2u
        && bytes <= TILEFINCH_DECODED_IMAGE_CACHE_BYTES
        && cache->decoded_image_cache_bytes > TILEFINCH_DECODED_IMAGE_CACHE_BYTES - bytes) {
        for (size_t i = 0; i < TILEFINCH_IMAGE_CACHE_ENTRIES; i++) {
            const DecodedImageCacheEntry *other = &cache->decoded_images[i];
            if (other->bytes > TILEFINCH_DECODED_IMAGE_CACHE_BYTES - bytes
                && other->width < image->width
                && (int64_t) other->width * image->height == (int64_t) other->height * image->width
                && held_image_take(cache, key, pixels)) return pixels;
        }
    }
    DecodedImageCacheEntry *entry = decoded_image_insert(
        cache, identity, serial, image->width, image->height, pixels, false);
    if (entry == NULL) {
        /*
         * Keep the cache at a real hard cap.  An oversized decode (or a
         * metadata insertion failure) is still rendered exactly; it is held
         * for the rest of the paint pass, or else returned to the caller
         * for command-scoped cleanup.
         */
        if (!held_image_take(cache, key, pixels)) *temporary = pixels;
        return pixels;
    }
    return entry->pixels;
}

static void scaled_image_evict(TileCache *cache, size_t index)
{
    ScaledImageCacheEntry *entry = &cache->scaled_images[index];
    if (!entry->valid) return;
    if (entry->pixels != NULL) {
        budget_free(cache->budget, entry->pixels);
        cache->scaled_image_cache_bytes =
            cache->scaled_image_cache_bytes >= entry->bytes
            ? cache->scaled_image_cache_bytes - entry->bytes : 0;
        cache->scaled_image_evictions++;
    }
    memset(entry, 0, sizeof(*entry));
}

static void scaled_image_clear(TileCache *cache)
{
    for (size_t i = 0; i < TILEFINCH_IMAGE_CACHE_ENTRIES; i++) {
        scaled_image_evict(cache, i);
    }
}

static size_t scaled_image_lru(const TileCache *cache)
{
    size_t victim = TILEFINCH_IMAGE_CACHE_ENTRIES;
    for (size_t i = 0; i < TILEFINCH_IMAGE_CACHE_ENTRIES; i++) {
        if (!cache->scaled_images[i].valid) return i;
        if (victim == TILEFINCH_IMAGE_CACHE_ENTRIES
            || cache->scaled_images[i].last_used
               < cache->scaled_images[victim].last_used) victim = i;
    }
    return victim;
}

static size_t scaled_image_oldest_valid(const TileCache *cache)
{
    size_t victim = TILEFINCH_IMAGE_CACHE_ENTRIES;
    for (size_t i = 0; i < TILEFINCH_IMAGE_CACHE_ENTRIES; i++) {
        if (!cache->scaled_images[i].valid) continue;
        if (victim == TILEFINCH_IMAGE_CACHE_ENTRIES
            || cache->scaled_images[i].last_used
               < cache->scaled_images[victim].last_used) victim = i;
    }
    return victim;
}

static ScaledImageCacheEntry *scaled_image_insert(
    TileCache *cache, const void *identity, uint64_t serial, int source_width,
    int source_height, int width, int height, unsigned char *pixels,
    bool failed, bool allow_rgb565)
{
    bool rgb565 = false;
    unsigned char *stored = pixels;
    size_t bytes = pixels != NULL ? budget_usable_size(pixels) : 0;
    if (allow_rgb565 && pixels != NULL && !failed && width > 0 && height > 0
        && (size_t) width <= SIZE_MAX / (size_t) height) {
        size_t pixel_count = (size_t) width * (size_t) height;
        if (pixel_count > 16384u
            && pixel_count <= TILEFINCH_SCALED_IMAGE_CACHE_BYTES / 4u) {
            bool opaque = true;
            for (size_t p = 0; p < pixel_count; p++) {
                if (pixels[p * 4u + 3u] != 255u) {
                    opaque = false;
                    break;
                }
            }
            if (opaque) {
                uint16_t *packed = budget_alloc_array(
                    cache->budget, pixel_count, sizeof(uint16_t));
                if (packed != NULL) {
                    size_t packed_bytes = budget_usable_size(packed);
                    if (packed_bytes <= TILEFINCH_SCALED_IMAGE_CACHE_BYTES) {
                        for (size_t p = 0; p < pixel_count; p++) {
                            const unsigned char *src = pixels + p * 4u;
                            packed[p] = tilefinch_rgb565_pack_u8(
                                src[0], src[1], src[2]);
                        }
                        stored = (unsigned char *) packed;
                        bytes = packed_bytes;
                        rgb565 = true;
                    } else {
                        budget_free(cache->budget, packed);
                    }
                }
            }
        }
    }
    if (bytes > TILEFINCH_SCALED_IMAGE_CACHE_BYTES) {
        if (rgb565) budget_free(cache->budget, stored);
        return NULL;
    }
    while (cache->scaled_image_cache_bytes > TILEFINCH_SCALED_IMAGE_CACHE_BYTES
           || bytes > TILEFINCH_SCALED_IMAGE_CACHE_BYTES
                      - cache->scaled_image_cache_bytes) {
        size_t victim = scaled_image_oldest_valid(cache);
        if (victim == TILEFINCH_IMAGE_CACHE_ENTRIES) break;
        scaled_image_evict(cache, victim);
    }
    if (cache->scaled_image_cache_bytes > TILEFINCH_SCALED_IMAGE_CACHE_BYTES
        || bytes > TILEFINCH_SCALED_IMAGE_CACHE_BYTES
                   - cache->scaled_image_cache_bytes) {
        if (rgb565) budget_free(cache->budget, stored);
        return NULL;
    }
    size_t slot = scaled_image_lru(cache);
    if (slot == TILEFINCH_IMAGE_CACHE_ENTRIES) {
        if (rgb565) budget_free(cache->budget, stored);
        return NULL;
    }
    if (cache->scaled_images[slot].valid) scaled_image_evict(cache, slot);
    if (rgb565) budget_free(cache->budget, pixels);
    ScaledImageCacheEntry *entry = &cache->scaled_images[slot];
    *entry = (ScaledImageCacheEntry) {
        .identity = identity,
        .serial = serial,
        .pixels = stored,
        .source_width = source_width,
        .source_height = source_height,
        .width = width,
        .height = height,
        .pixel_width = width,
        .pixel_height = height,
        .bytes = bytes,
        .last_used = ++cache->clock,
        .valid = true,
        .failed = failed,
        .rgb565 = rgb565
    };
    cache->scaled_image_cache_bytes += bytes;
    return entry;
}

/* A decode refused for memory is tried again only once more Budget is free
   than when it was refused, and about what it needs by its frame header when
   that is readable (image_decode_reduced_fallback), so paints at unchanged
   pressure do not repeat it. */
#define RENDER_IMAGE_RETRY_STEP (64u * 1024u)

static size_t render_image_retry_free(const TileCache *cache,
                                      const ImageResource *target)
{
    size_t free_bytes = budget_remaining(cache->budget);
    size_t retry = free_bytes <= SIZE_MAX - RENDER_IMAGE_RETRY_STEP
        ? free_bytes + RENDER_IMAGE_RETRY_STEP : SIZE_MAX;
    int width = target->width, height = target->height;
    size_t needed = 0;
    (void) image_decode_reduced_fallback(target, cache->budget, false,
                                         SIZE_MAX, &width, &height, &needed);
    return needed > retry ? needed : retry;
}

/* Whether a failed decode was refused by the Budget (an injected test
   failure is not a refusal), rather than busy, interrupted or undecodable. */
static bool render_image_refused(const TileCache *cache,
                                 size_t failures_before,
                                 size_t injected_before)
{
    return cache->budget->failure_count != failures_before
        && cache->budget->injected_failure_count == injected_before;
}

/* The pixels painted for `target` while its painted-size decode waits
   (`record`): a reduced decode, half or a quarter of its source, kept in the
   record, or nothing. Only a size the cache can keep is used: one it cannot
   keep would be decoded again for every tile it touches. A reduced decode
   refused for memory waits as the painted-size one does; one busy or
   interrupted is tried again at the next paint. */
static const unsigned char *scaled_image_reduced(
    TileCache *cache, ScaledImageCacheEntry *record,
    const ImageResource *target, int *pixel_width, int *pixel_height,
    unsigned char **temporary_decoded)
{
    if (record->pixels != NULL) {
        cache->scaled_image_hits++;
        *pixel_width = record->pixel_width;
        *pixel_height = record->pixel_height;
        return record->pixels;
    }
    if (budget_remaining(cache->budget) < record->reduced_retry_free_bytes)
        return NULL;
    ImageResource reduced = *target;
    size_t needed = 0;
    unsigned char *pixels = NULL;
    if (!image_decode_reduced_fallback(target, cache->budget, false,
                                       TILEFINCH_SCALED_IMAGE_CACHE_BYTES,
                                       &reduced.width, &reduced.height,
                                       &needed))
        return NULL;
    size_t injected_before = cache->budget->injected_failure_count;
    size_t failures_before = cache->budget->failure_count;
    uint64_t started = render_now_us();
    ImageDecodeStatus status = image_resource_decode_checked(
        &reduced, cache->budget, &pixels);
    uint64_t elapsed = render_now_us() - started;
    cache->decoded_image_us += elapsed;
    if (elapsed > cache->max_decoded_image_us)
        cache->max_decoded_image_us = elapsed;
    if (status != IMAGE_DECODE_SUCCEEDED) {
        cache->decoded_image_failures++;
        if (status == IMAGE_DECODE_DETERMINISTIC_FAILURE)
            record->reduced_retry_free_bytes = SIZE_MAX;
        else if (render_image_refused(cache, failures_before,
                                      injected_before))
            record->reduced_retry_free_bytes =
                render_image_retry_free(cache, &reduced);
        return NULL;
    }
    cache->decoded_image_builds++;
    *pixel_width = reduced.width;
    *pixel_height = reduced.height;
    ScaledImageCacheEntry kept = *record;
    scaled_image_evict(cache, (size_t) (record - cache->scaled_images));
    record = scaled_image_insert(cache, kept.identity, kept.serial,
        kept.source_width, kept.source_height, kept.width, kept.height,
        pixels, false, false);
    if (record != NULL) {
        record->pixel_width = reduced.width;
        record->pixel_height = reduced.height;
        cache->scaled_image_builds++;
    } else {
        *temporary_decoded = pixels;
        record = scaled_image_insert(cache, kept.identity, kept.serial,
            kept.source_width, kept.source_height, kept.width, kept.height,
            NULL, false, false);
        if (record == NULL) return pixels;
    }
    record->retry_free_bytes = kept.retry_free_bytes;
    record->upgrade_tried = kept.upgrade_tried;
    return pixels;
}

const unsigned char *render_image_pixels_for_command(
    TileCache *cache, const ImageResource *image, const DrawCommand *command,
    int *pixel_width, int *pixel_height,
    unsigned char **temporary_decoded, bool *grayscale, bool *rgb565)
{
    *grayscale = false;
    *rgb565 = false;
    const void *identity = image_resource_backing_identity(image);
    if (identity == NULL) identity = image;
    /* Masks/sprites keep their original sampling semantics and cannot borrow
       a smooth photo enlargement with the same immutable pixel backing. */
    if (image->is_mask || image->is_background) identity = image;
    uint64_t serial = image_cache_serial(cache, image);
    /* The size the picture is painted at, before any quarter turn. */
    bool sideways = (draw_command_rotation_quadrants(command) & 1u) != 0;
    int box_width = sideways ? command->height : command->width;
    int box_height = sideways ? command->width : command->height;
    int scaled_width = box_width;
    int scaled_height = box_height;
    /* Mutable canvas pixels are replaced every animation frame. Building a
       second, destination-sized RGBA copy makes a viewport canvas pay for a
       full scale allocation and copy immediately before the tile rasterizer
       samples it once and invalidates it. The normal span stepper already
       scales directly from the source surface, so keep immutable network
       images on the reusable cache path and make canvases single-pass. */
    bool wants_scaled = !image->is_canvas
        && command->image_fit == LAYOUT_IMAGE_FIT_STRETCH
        && !render_image_letterboxed(command, box_width, box_height)
        && (scaled_width != image->width || scaled_height != image->height);
    /* A raster still held encoded is decoded straight at the size it is
       painted when that is smaller (any format: the decoders reduce while
       decoding), instead of at its resource size and then point-sampled.
       Each painted size is its own scaled-cache entry, so a later, larger
       paint decodes again at that size rather than enlarging this one. */
    bool encoded_raster = !image->is_canvas && image->pixels == NULL
        && image->encoded != NULL && image->encoded_length != 0
        && image->width > 0 && image->height > 0;
    bool direct_scaled = encoded_raster && wants_scaled
        && scaled_width > 0 && scaled_height > 0
        && scaled_width <= image->width && scaled_height <= image->height;
    bool compact_command = !image->is_mask && !image->is_background
        && command->image_fit == LAYOUT_IMAGE_FIT_STRETCH
        && !draw_command_image_turned(command)
        && draw_command_image_clip_radius(command) == 0;
    if (command->image_fit == LAYOUT_IMAGE_FIT_COVER && encoded_raster
        && box_width > 0 && box_height > 0
        && (size_t) box_width
               <= SIZE_MAX / (size_t) image->height
        && (size_t) box_height
               <= SIZE_MAX / (size_t) image->width) {
        size_t width_scale = (size_t) box_width
                             * (size_t) image->height;
        size_t height_scale = (size_t) box_height
                              * (size_t) image->width;
        if (width_scale >= height_scale) {
            size_t product = (size_t) image->height
                             * (size_t) box_width;
            scaled_width = box_width;
            scaled_height = (int) (product / (size_t) image->width
                + (product % (size_t) image->width != 0));
        } else {
            size_t product = (size_t) image->width
                             * (size_t) box_height;
            scaled_width = (int) (product / (size_t) image->height
                + (product % (size_t) image->height != 0));
            scaled_height = box_height;
        }
        direct_scaled = scaled_width > 0 && scaled_height > 0
            && scaled_width <= image->width
            && scaled_height <= image->height
            && (scaled_width < image->width
                || scaled_height < image->height);
        wants_scaled = direct_scaled;
    }
    bool scaled_failed = false;
    ScaledImageCacheEntry *refusal = NULL;
    HeldImageDecode key = {
        .identity = identity, .serial = serial,
        .source_width = image->width, .source_height = image->height,
        .width = scaled_width, .height = scaled_height,
        .pixel_width = scaled_width, .pixel_height = scaled_height
    };
    bool allow_rgb565 = !image->is_mask && !image->canvas_premultiplied
        && !draw_command_image_turned(command)
        && (command->image_fit == LAYOUT_IMAGE_FIT_STRETCH
            || command->image_fit == LAYOUT_IMAGE_FIT_COVER);
    if (wants_scaled) {
        const unsigned char *held = held_image_find(cache, &key,
                                                    compact_command);
        if (held != NULL) {
            *pixel_width = cache->held_image.pixel_width;
            *pixel_height = cache->held_image.pixel_height;
            *grayscale = cache->held_image.grayscale;
            return held;
        }
        for (size_t i = 0; i < TILEFINCH_IMAGE_CACHE_ENTRIES; i++) {
            ScaledImageCacheEntry *entry = &cache->scaled_images[i];
            if (!entry->valid || (entry->grayscale && !compact_command)
                || (entry->rgb565 && !allow_rgb565)
                || entry->identity != identity
                || entry->serial != serial
                || entry->source_width != image->width
                || entry->source_height != image->height
                || entry->width != scaled_width
                || entry->height != scaled_height) continue;
            entry->last_used = ++cache->clock;
            if (entry->failed) {
                scaled_failed = true;
                break;
            }
            if (entry->retry_free_bytes != 0) {
                refusal = entry;
                break;
            }
            cache->scaled_image_hits++;
            *pixel_width = entry->pixel_width;
            *pixel_height = entry->pixel_height;
            *grayscale = entry->grayscale;
            *rgb565 = entry->rgb565;
            return entry->pixels;
        }
    }

    if (direct_scaled && !scaled_failed) {
        (void) held_image_release(cache);
        ImageResource decode_target = *image;
        decode_target.width = scaled_width;
        decode_target.height = scaled_height;
        /* Refused for memory before: the painted-size decode waits until
           about the Budget it needs is free (a reduced one it replaces is
           tried once); meanwhile a reduced decode is painted if one fits. */
        bool waiting = refusal != NULL
            && (budget_remaining(cache->budget) < refusal->retry_free_bytes
                || (refusal->pixels != NULL && refusal->upgrade_tried));
        /* A full-scale JPEG decode its frame header says cannot fit, when a
           reduced one can, is refused without running into the limit. */
        int fit_width = scaled_width, fit_height = scaled_height;
        size_t needed = 0;
        bool attempt = !waiting && (refusal != NULL
            || !image_decode_reduced_fallback(&decode_target, cache->budget,
                   false, TILEFINCH_SCALED_IMAGE_CACHE_BYTES, &fit_width,
                   &fit_height, &needed)
            || !budget_pressure_required(cache->budget, needed, 0));
        unsigned char *pixels = NULL;
        size_t injected_before = cache->budget->injected_failure_count;
        size_t failures_before = cache->budget->failure_count;
        ImageDecodeStatus decode_status = IMAGE_DECODE_TRANSIENT_FAILURE;
        if (attempt) {
            uint64_t decode_started = render_now_us();
            decode_status = image_resource_decode_checked(
                &decode_target, cache->budget, &pixels);
            uint64_t decode_elapsed = render_now_us() - decode_started;
            cache->decoded_image_us += decode_elapsed;
            if (decode_elapsed > cache->max_decoded_image_us)
                cache->max_decoded_image_us = decode_elapsed;
        }
        if (decode_status == IMAGE_DECODE_SUCCEEDED) {
            cache->decoded_image_builds++;
            if (refusal != NULL)
                scaled_image_evict(cache,
                                   (size_t) (refusal - cache->scaled_images));
            ScaledImageCacheEntry *entry = scaled_image_insert(
                cache, identity, serial, image->width, image->height,
                scaled_width, scaled_height, pixels, false, allow_rgb565);
            if (entry != NULL) {
                cache->scaled_image_builds++;
                *pixel_width = entry->width;
                *pixel_height = entry->height;
                *rgb565 = entry->rgb565;
                return entry->pixels;
            }
            if (!held_image_take(cache, key, pixels))
                *temporary_decoded = pixels;
            *pixel_width = scaled_width;
            *pixel_height = scaled_height;
            return pixels;
        }
        if (attempt) cache->decoded_image_failures++;
        bool memory = !waiting && (!attempt
            || (decode_status == IMAGE_DECODE_TRANSIENT_FAILURE
                && render_image_refused(cache, failures_before,
                                        injected_before)));
        /* A grayscale photograph has three identical color channels. Under
           pressure retain those samples once, not a lower-quality image.
           Restrict this fallback to the exact-size, unrotated stretch path. */
        bool compact_allowed = memory && compact_command && refusal == NULL;
        uint64_t compact_started = compact_allowed ? render_now_us() : 0;
        ImageDecodeStatus compact_status = compact_allowed
            ? image_resource_decode_gray_checked(&decode_target, cache->budget,
                                                 &pixels)
            : IMAGE_DECODE_DETERMINISTIC_FAILURE;
        if (compact_started != 0) {
            uint64_t elapsed = render_now_us() - compact_started;
            cache->decoded_image_us += elapsed;
            if (elapsed > cache->max_decoded_image_us)
                cache->max_decoded_image_us = elapsed;
        }
        if (compact_status == IMAGE_DECODE_SUCCEEDED) {
            ScaledImageCacheEntry *entry = scaled_image_insert(cache, identity,
                serial,image->width,image->height,scaled_width,scaled_height,
                pixels,false,false);
            key.grayscale = true;
            if (entry != NULL) entry->grayscale = true;
            else if (!held_image_take(cache, key, pixels))
                *temporary_decoded = pixels;
            *pixel_width = scaled_width;
            *pixel_height = scaled_height;
            *grayscale = true;
            cache->decoded_image_builds++;
            if (entry != NULL) cache->scaled_image_builds++;
            return pixels;
        }
        if (memory) {
            /* A kept reduced decode is replaced at most once. */
            if (refusal != NULL && refusal->pixels != NULL)
                refusal->upgrade_tried = true;
            if (refusal == NULL)
                refusal = scaled_image_insert(
                    cache, identity, serial, image->width, image->height,
                    scaled_width, scaled_height, NULL, false, false);
            if (refusal != NULL)
                refusal->retry_free_bytes = render_image_retry_free(
                    cache, &decode_target);
        } else if (decode_status == IMAGE_DECODE_DETERMINISTIC_FAILURE) {
            if (refusal != NULL)
                scaled_image_evict(cache,
                                   (size_t) (refusal - cache->scaled_images));
            refusal = NULL;
            (void) scaled_image_insert(
                cache, identity, serial, image->width, image->height,
                scaled_width, scaled_height, NULL, true, false);
        }
        /* A reduced decode when one applies; otherwise, as for any other
           failure, the full-size decode below (often already cached). */
        if (refusal != NULL) {
            const unsigned char *reduced = scaled_image_reduced(
                cache, refusal, &decode_target, pixel_width, pixel_height,
                temporary_decoded);
            if (reduced != NULL) return reduced;
        }
    }
    const unsigned char *source = decoded_image_pixels(
        cache, image, temporary_decoded);
    if (source == NULL) return NULL;
    if (wants_scaled && !direct_scaled && !scaled_failed
        && command->width > 0 && command->height > 0) {
        size_t width = (size_t) scaled_width;
        size_t height = (size_t) scaled_height;
        if (height <= SIZE_MAX / width
            && width * height <= TILEFINCH_SCALED_IMAGE_CACHE_BYTES / 4u) {
            size_t bytes = width * height * 4u;
            unsigned char *scaled = budget_malloc(cache->budget, bytes);
            if (scaled != NULL) {
                uint64_t scale_started = render_now_us();
                bool linear = !image->is_mask && !image->is_background
                    && (scaled_width > image->width || scaled_height > image->height)
                    && image->width <= INT_MAX/256 && image->height <= INT_MAX/256
                    && scaled_width <= INT_MAX/2 && scaled_height <= INT_MAX/2;
                ScaleStepper source_y = linear
                    ? image_linear_stepper(0,image->height,scaled_height)
                    : scale_stepper(0, image->height, scaled_height);
                for (int y = 0; y < scaled_height; y++) {
                    ScaleStepper source_x = linear
                        ? image_linear_stepper(0,image->width,scaled_width)
                        : scale_stepper(0,image->width,scaled_width);
                    for (int x = 0; x < scaled_width; x++) {
                        unsigned char *out=scaled + ((size_t) y * scaled_width + x) * 4u;
                        if (linear) render_image_linear_pixel(source,image->width,image->height,
                            source_x.value,source_y.value,out);
                        else memcpy(out,
                               source + ((size_t) source_y.value * image->width
                                         + source_x.value) * 4u, 4u);
                        scale_stepper_advance(&source_x);
                    }
                    scale_stepper_advance(&source_y);
                }
                uint64_t scale_elapsed = render_now_us() - scale_started;
                cache->scaled_image_us += scale_elapsed;
                if (scale_elapsed > cache->max_scaled_image_us) {
                    cache->max_scaled_image_us = scale_elapsed;
                }
                ScaledImageCacheEntry *entry = scaled_image_insert(
                    cache, identity, serial, image->width, image->height,
                    scaled_width, scaled_height, scaled, false, allow_rgb565);
                if (entry != NULL) {
                    cache->scaled_image_builds++;
                    /* The source is not needed again this pass. */
                    bool held = cache->held_image.valid
                        && source == cache->held_image.pixels;
                    image_command_done(cache, source, *temporary_decoded);
                    *temporary_decoded = NULL;
                    if (held) (void) held_image_release(cache);
                    *pixel_width = entry->width;
                    *pixel_height = entry->height;
                    *rgb565 = entry->rgb565;
                    return entry->pixels;
                }
                budget_free(cache->budget, scaled);
            }
        }
    }
    *pixel_width = image->width;
    *pixel_height = image->height;
    return source;
}

#ifdef TILEFINCH_LIBRARY_DISPLAY
#include "render/frame_damage.inc"
#endif

/* Slots beyond the base hold speculative paint-ahead; admit one only while
   the page keeps this much budget headroom. */
#define RENDER_TILE_OPTIONAL_RESERVE (2u * 1024u * 1024u)

/* The tile in slot `index`, allocating it when empty. NULL when the slot is
   empty and may not be filled now (allocation or optional-headroom refusal);
   callers then fall back to evicting a resident tile. */
static RenderTile *tile_slot(TileCache *cache, size_t index)
{
    RenderTile *tile = cache->tiles[index];
    if (tile != NULL) return tile;
    /* A held decode yields first, as it would have been freed already. */
    if (index >= RENDER_TILE_BASE_CAPACITY
        && budget_pressure_required(cache->budget, sizeof(*tile),
                                    RENDER_TILE_OPTIONAL_RESERVE)
        && (held_image_release(cache) == 0
            || budget_pressure_required(cache->budget, sizeof(*tile),
                                        RENDER_TILE_OPTIONAL_RESERVE))) {
        return NULL;
    }
    tile = budget_malloc(cache->budget, sizeof(*tile));
    if (tile == NULL) return NULL;
    tile->valid = false;
    cache->tiles[index] = tile;
    cache->tiles_allocated++;
    return tile;
}

static RenderTile *find_tile(TileCache *cache, int tile_x, int tile_y)
{
    for (size_t i = 0; i < cache->tile_capacity; i++) {
        RenderTile *tile = cache->tiles[i];
        if (tile != NULL && tile->valid && tile->tile_x == tile_x
            && tile->tile_y == tile_y
            && tile->overflow_generation == cache->overflow_tile_generation) {
            return tile;
        }
    }
    return NULL;
}

static RenderTile *tile_victim(TileCache *cache)
{
    RenderTile *victim = NULL;
    bool slots_refused = false;
    for (size_t i = 0; i < cache->tile_capacity; i++) {
        RenderTile *tile = cache->tiles[i];
        if (tile == NULL) {
            if (slots_refused) continue;
            tile = tile_slot(cache, i);
            if (tile != NULL) return tile;
            slots_refused = true;
            continue;
        }
        if (!tile->valid) return tile;
        if (victim == NULL || tile->last_used < victim->last_used) victim = tile;
    }
    return victim;
}

static bool tile_frame_ordinal(const RenderTile *tile, int first_tx,
                               int first_ty, size_t columns, size_t rows,
                               size_t *ordinal)
{
    if (tile == NULL || !tile->valid || tile->tile_x < first_tx
        || tile->tile_y < first_ty
        || (size_t) (tile->tile_x - first_tx) >= columns
        || (size_t) (tile->tile_y - first_ty) >= rows) return false;
    *ordinal = (size_t) (tile->tile_y - first_ty) * columns
               + (size_t) (tile->tile_x - first_tx);
    return true;
}

static RenderTile *tile_victim_outside_set(TileCache *cache,
                                           uint64_t desired,
                                           int first_tx, int first_ty,
                                           size_t columns, size_t rows)
{
    RenderTile *victim = NULL;
    bool slots_refused = false;
    for (size_t i = 0; i < cache->tile_capacity; i++) {
        RenderTile *tile = cache->tiles[i];
        if (tile == NULL) {
            if (slots_refused) continue;
            tile = tile_slot(cache, i);
            if (tile != NULL) return tile;
            slots_refused = true;
            continue;
        }
        if (!tile->valid) return tile;
        size_t ordinal = 0;
        bool wanted = tile_frame_ordinal(tile, first_tx, first_ty, columns,
                                         rows, &ordinal)
                      && (desired & (UINT64_C(1) << ordinal)) != 0;
        if (wanted) continue;
        if (victim == NULL || tile->last_used < victim->last_used) victim = tile;
    }
    return victim != NULL ? victim : tile_victim(cache);
}

static RenderTile *render_tile_miss(TileCache *cache, int tile_x, int tile_y,
                                    RenderTile *victim, bool count_miss)
{
    if (count_miss) cache->misses++;
    if (victim == NULL) victim = tile_victim(cache);
    if (victim == NULL) return NULL;
    if (victim->valid) cache->evictions++;
    victim->valid = true;
    victim->tile_x = tile_x;
    victim->tile_y = tile_y;
    victim->last_used = ++cache->clock;
    render_rasterize_tile(cache, victim);
    return victim;
}

static RenderTile *ensure_tile(TileCache *cache, int tile_x, int tile_y)
{
    RenderTile *tile = find_tile(cache, tile_x, tile_y);
    if (tile != NULL) {
        cache->hits++;
        tile->last_used = ++cache->clock;
        return tile;
    }
    cache->misses++;
    return render_tile_miss(cache, tile_x, tile_y, NULL, false);
}

static bool tile_cache_prepare_layout(TileCache *cache,
                                      const LayoutDocument *layout)
{
    cache->source_layout = layout;
    cache->scroll_synced_layout = NULL;
    cache->overflow_scroll_layout = NULL;
    cache->canvas_scan_layout = NULL;
    if (viewport_context_is_scaled(&layout->viewport)) {
        if (!layout_clone_visual(&cache->visual_layout, layout)) return false;
        cache->layout = &cache->visual_layout;
        cache->owns_visual_layout = true;
    } else {
        cache->layout = layout;
        cache->owns_visual_layout = false;
    }
    return true;
}

static void tile_cache_release_visual_layout(TileCache *cache)
{
    if (cache->owns_visual_layout) layout_destroy(&cache->visual_layout);
    cache->owns_visual_layout = false;
    cache->layout = NULL;
    cache->source_layout = NULL;
}

static void tile_cache_sync_visual_scroll(TileCache *cache)
{
    if (cache == NULL || !cache->owns_visual_layout
        || cache->source_layout == NULL) return;
    if (cache->scroll_synced_layout == cache->source_layout
        && cache->scroll_synced_generation
               == cache->source_layout->scroll_generation) return;
    cache->scroll_synced_layout = cache->source_layout;
    cache->scroll_synced_generation = cache->source_layout->scroll_generation;
    size_t count = cache->source_layout->node_box_count;
    if (count > cache->visual_layout.node_box_count) {
        count = cache->visual_layout.node_box_count;
    }
    for (size_t i = 0; i < count; i++) {
        cache->visual_layout.node_boxes[i].scroll_x = viewport_css_to_device(
            &cache->source_layout->viewport,
            cache->source_layout->node_boxes[i].scroll_x);
        cache->visual_layout.node_boxes[i].scroll_y = viewport_css_to_device(
            &cache->source_layout->viewport,
            cache->source_layout->node_boxes[i].scroll_y);
    }
}

bool tile_cache_init(TileCache *cache, Budget *budget,
                     const LayoutDocument *layout, size_t tile_capacity)
{
    if (cache == NULL || budget == NULL || layout == NULL || tile_capacity == 0) {
        return false;
    }
    memset(cache, 0, sizeof(*cache));
    cache->budget = budget;
    if (!tile_cache_prepare_layout(cache, layout)) {
        memset(cache, 0, sizeof(*cache));
        return false;
    }
    cache->tiles = budget_calloc(budget, tile_capacity, sizeof(*cache->tiles));
    cache->tiles_allocated = 0;
    cache->overflow_scroll_signature = RENDER_OVERFLOW_SIGNATURE_EMPTY;
    if (cache->tiles == NULL) {
        tile_cache_release_visual_layout(cache);
        memset(cache, 0, sizeof(*cache));
        return false;
    }
    cache->tile_capacity = tile_capacity;
    /* The base screen is reserved up front, so a later allocation failure
       can never take away a tile the visible frame depends on. */
    size_t base = tile_capacity < RENDER_TILE_BASE_CAPACITY
        ? tile_capacity : RENDER_TILE_BASE_CAPACITY;
    for (size_t i = 0; i < base; i++) {
        if (tile_slot(cache, i) == NULL) {
            for (size_t j = 0; j < i; j++) budget_free(budget, cache->tiles[j]);
            budget_free(budget, cache->tiles);
            tile_cache_release_visual_layout(cache);
            memset(cache, 0, sizeof(*cache));
            return false;
        }
    }
    cache->glyph_cache = budget_calloc(
        budget, TILEFINCH_GLYPH_CACHE_ENTRIES, sizeof(*cache->glyph_cache));
    if (cache->glyph_cache != NULL) {
        cache->glyph_cache_capacity = TILEFINCH_GLYPH_CACHE_ENTRIES;
    }
    return true;
}

void tile_cache_set_fast_text_raster(TileCache *cache, bool enabled)
{
    if (cache == NULL || cache->frames_rendered != 0
        || cache->glyph_cache_count != 0) {
        return;
    }
    cache->fast_text_raster = enabled;
}

void tile_cache_set_forced_dark(TileCache *cache, bool enabled)
{
    if (cache == NULL || cache->forced_dark == enabled) return;
    cache->forced_dark = enabled;
    tile_cache_invalidate_glyphs(cache);
}

void tile_cache_invalidate_glyphs(TileCache *cache)
{
    if (cache == NULL) return;
    render_glyph_cache_clear(cache, true);
    tile_cache_repaint_glyphs(cache);
}

void tile_cache_repaint_glyphs(TileCache *cache)
{
    if (cache == NULL) return;
    tile_cache_cancel_frame_work(cache);
    tile_cache_cancel_idle_work(cache);
    for (size_t i = 0; i < cache->tile_capacity; i++) {
        if (cache->tiles[i] != NULL) cache->tiles[i]->valid = false;
    }
    cache->prefetch_done = false;
    cache->fixed_ready = false;
    cache->fixed_backdrop = false;
    cache->fixed_backdrop_masked = false;
    render_sticky_cache_clear(cache);
    render_canvas_overlay_cache_clear(cache);
    cache->last_frame_scroll_valid = false;
    cache->invalidations++;
}

typedef struct {
    const uint32_t *orders;
    size_t at;
    size_t end;
} PaintOrderCursor;

static bool has_active_vertical_overflow_scroll(TileCache *cache)
{
    const LayoutDocument *source = cache->source_layout;
    if (source != NULL && cache->overflow_scroll_layout == source
        && cache->overflow_scroll_generation == source->scroll_generation)
        return cache->overflow_scroll_active;
    const LayoutDocument *layout = cache->layout;
    bool active = false;
    for (size_t i = 0; i < layout->node_box_count && !active; i++) {
        active = layout->node_boxes[i].clips_y
            && layout->node_boxes[i].scroll_y != 0;
    }
    cache->overflow_scroll_layout = source;
    cache->overflow_scroll_generation =
        source == NULL ? 0 : source->scroll_generation;
    cache->overflow_scroll_active = active;
    return active;
}

static void paint_overflow_commands(TileCache *cache, uint16_t *frame,
                                    int scroll_y, int viewport_width,
                                    int viewport_height)
{
    if (cache->layout->command_flags != NULL) {
        (void) render_overflow_cache_prepare(cache);
    }
    /* Baked into the tiles this frame copied. */
    if (overflow_stream_static(cache)) return;
    OverflowFallback fallback = {0};
    if (cache->layout->command_flags == NULL
        || cache->layout->spatial_band_offsets == NULL) {
        for (size_t order = 0; order < cache->layout->count; order++) {
            cache->command_candidates++;
            size_t index = cache->layout->paint_order_count
                           == cache->layout->count
                ? cache->layout->paint_order[order] : order;
            if (command_in_overflow(cache->layout, index)) {
                render_paint_overflow_command(cache, frame, index, scroll_y,
                                       viewport_width, viewport_height, &fallback);
            }
        }
        return;
    }
    PaintOrderCursor cursors[40];
    size_t cursor_count = 0;
    int first_band = scroll_y / TILEFINCH_TILE_SIZE;
    int last_band = (scroll_y + viewport_height - 1) / TILEFINCH_TILE_SIZE;
    if (first_band < 0) first_band = 0;
    if (last_band >= (int) cache->layout->spatial_band_count) {
        last_band = (int) cache->layout->spatial_band_count - 1;
    }
    if (last_band - first_band + 1 > 32) {
        for (size_t order = 0; order < cache->layout->count; order++) {
            size_t index = cache->layout->paint_order[order];
            cache->command_candidates++;
            /* Fixed and sticky content paints in its own pass, never
               here (the banded path below never sees it either). */
            if (cache->layout->command_flags[index]
                & LAYOUT_COMMAND_LAYERED) continue;
            if (cache->layout->command_flags[index]
                & LAYOUT_COMMAND_OVERFLOW) {
                render_paint_overflow_command(cache, frame, index, scroll_y,
                                       viewport_width, viewport_height, &fallback);
            } else if (cache->layout->command_flags[index]
                       & LAYOUT_COMMAND_LATE_POSITIONED) {
                render_paint_overlay_command(
                    cache, frame, &cache->layout->commands[index],
                    scroll_y, viewport_width, viewport_height);
            }
        }
        return;
    }
    for (int band = first_band; band <= last_band; band++) {
        size_t start = cache->layout->spatial_band_offsets[band];
        size_t end = cache->layout->spatial_band_offsets[band + 1];
        if (start != end) cursors[cursor_count++] = (PaintOrderCursor) {
            cache->layout->spatial_band_orders, start, end};
    }
    if (cache->layout->spatial_global_count != 0) {
        cursors[cursor_count++] = (PaintOrderCursor) {
            cache->layout->spatial_global_orders, 0,
            cache->layout->spatial_global_count};
    }
    if (cache->layout->overflow_order_count != 0
        && has_active_vertical_overflow_scroll(cache)) {
        cursors[cursor_count++] = (PaintOrderCursor) {
            cache->layout->overflow_orders, 0,
            cache->layout->overflow_order_count};
    }
    /* Late-positioned commands are indexed before they are hoisted into
       the overlay pass. Unlike vertically scrolled overflow, their y/ink
       bounds do not move: the bands/global cursor already include every
       visible command in paint order. Re-merging the full late list makes
       a viewport repaint linear in an arbitrarily large offscreen context. */
    while (true) {
        uint32_t next = UINT32_MAX;
        for (size_t cursor = 0; cursor < cursor_count; cursor++) {
            if (cursors[cursor].at < cursors[cursor].end
                && cursors[cursor].orders[cursors[cursor].at] < next) {
                next = cursors[cursor].orders[cursors[cursor].at];
            }
        }
        if (next == UINT32_MAX) break;
        for (size_t cursor = 0; cursor < cursor_count; cursor++) {
            while (cursors[cursor].at < cursors[cursor].end
                   && cursors[cursor].orders[cursors[cursor].at] == next) {
                cursors[cursor].at++;
            }
        }
        size_t index = cache->layout->paint_order[next];
        cache->command_candidates++;
        if (cache->layout->command_flags[index]
            & LAYOUT_COMMAND_OVERFLOW) {
            render_paint_overflow_command(cache, frame, index, scroll_y,
                                   viewport_width, viewport_height, &fallback);
        } else if (cache->layout->command_flags[index]
                   & LAYOUT_COMMAND_LATE_POSITIONED) {
            render_paint_overlay_command(
                cache, frame, &cache->layout->commands[index],
                scroll_y, viewport_width, viewport_height);
        }
    }
}

bool tile_cache_set_frame(TileCache *cache, uint16_t *frame,
                          size_t frame_pixels)
{
    if (cache == NULL || frame == NULL || frame_pixels == 0) return false;
    if (frame != cache->frame) cache->canvas_deferred = false;
    cache->frame = frame;
    cache->frame_pixels = frame_pixels;
    return true;
}

void tile_cache_destroy(TileCache *cache)
{
    if (cache == NULL) return;
    if (cache->budget != NULL) {
        render_overflow_cache_destroy(cache);
        render_overlay_index_release(cache);
        budget_free(cache->budget, cache->gradient_cache);
        render_glyph_cache_clear(cache, false);
        cache->held_image.borrowed = false;
        (void) held_image_release(cache);
        scaled_image_clear(cache);
        decoded_image_clear(cache);
        render_canvas_overlay_cache_clear(cache);
        render_sticky_cache_clear(cache);
        budget_free(cache->budget, cache->fixed_row_last);
        budget_free(cache->budget, cache->fixed_row_first);
        budget_free(cache->budget, cache->fixed_alpha);
        budget_free(cache->budget, cache->fixed_pixels);
        budget_free(cache->budget, cache->frame_scratch_tile);
        budget_free(cache->budget, cache->turn_layer);
        budget_free(cache->budget, cache->mask_layer);
        budget_free(cache->budget, cache->glyph_cache);
        for (size_t i = 0; cache->tiles != NULL && i < cache->tile_capacity;
             i++) {
            budget_free(cache->budget, cache->tiles[i]);
        }
        budget_free(cache->budget, cache->tiles);
        tile_cache_release_visual_layout(cache);
    }
    memset(cache, 0, sizeof(*cache));
}

bool render_layout_has_css_backdrop_filter(const LayoutDocument *layout)
{
    if (layout == NULL) return false;
    for (size_t range_index = 0; range_index < layout->fixed_count;
         range_index++) {
        const FixedRange *range = &layout->fixed_ranges[range_index];
        size_t end = range->command_end < layout->count
            ? range->command_end : layout->count;
        for (size_t i = range->command_start; i < end; i++) {
            if (draw_command_backdrop_blur(&layout->commands[i]) != 0u)
                return true;
        }
    }
    return false;
}

bool render_write_frame_ppm(const char *path, const uint16_t *frame,
                            size_t frame_pixels, int width, int height)
{
    if (path == NULL || frame == NULL || width <= 0 || height <= 0
        || (size_t) width > SIZE_MAX / (size_t) height) return false;
    size_t pixels = (size_t) width * (size_t) height;
    if (pixels > frame_pixels) return false;
    FILE *file = fopen(path, "wb");
    if (file == NULL) return false;
    (void) tilefinch_platform_file_printf(file, "P6\n%d %d\n255\n",
                                          width, height);
    /* Convert in bounded chunks and write each with one fwrite; the former
       three fputc calls per pixel dominated capture cost. */
    enum { RENDER_PPM_CHUNK_PIXELS = 1024 };
    unsigned char chunk[RENDER_PPM_CHUNK_PIXELS * 3];
    for (size_t at = 0; at < pixels;) {
        size_t batch = pixels - at < RENDER_PPM_CHUNK_PIXELS
                       ? pixels - at : RENDER_PPM_CHUNK_PIXELS;
        unsigned char *out = chunk;
        for (size_t i = 0; i < batch; i++) {
            uint16_t value = frame[at + i];
            *out++ = (unsigned char) (
                tilefinch_rgb565_red_code(value) * 255u / 31u);
            *out++ = (unsigned char) (
                tilefinch_rgb565_green_code(value) * 255u / 63u);
            *out++ = (unsigned char) (
                tilefinch_rgb565_blue_code(value) * 255u / 31u);
        }
        if (fwrite(chunk, 1, batch * 3, file) != batch * 3) break;
        at += batch;
    }
    bool ok = ferror(file) == 0;
    return fclose(file) == 0 && ok;
}

static void copy_tile_to_frame(const RenderTile *tile, uint16_t *frame,
                               int scroll_y, int viewport_width,
                               int viewport_height)
{
#ifdef TILEFINCH_LIBRARY_DISPLAY
    if (damage_composing != NULL && frame == damage_composing->frame) {
        damage_copy_tile(damage_composing, tile, frame, scroll_y,
                         viewport_width, viewport_height);
        return;
    }
#endif
    int tile_left = tile->tile_x * TILEFINCH_TILE_SIZE;
    int tile_top = tile->tile_y * TILEFINCH_TILE_SIZE;
    int x0 = tile_left < 0 ? 0 : tile_left;
    int y0 = tile_top < scroll_y ? scroll_y : tile_top;
    int x1 = tile_left + TILEFINCH_TILE_SIZE < viewport_width
             ? tile_left + TILEFINCH_TILE_SIZE : viewport_width;
    int y1 = tile_top + TILEFINCH_TILE_SIZE < scroll_y + viewport_height
             ? tile_top + TILEFINCH_TILE_SIZE : scroll_y + viewport_height;
    for (int world_y = y0; world_y < y1; world_y++) {
        int screen_y = world_y - scroll_y;
        int local_y = world_y - tile_top;
        int local_x = x0 - tile_left;
        memcpy(frame + (size_t) screen_y * viewport_width + x0,
               tile->pixels + (size_t) local_y * TILEFINCH_TILE_SIZE + local_x,
               (size_t) (x1 - x0) * sizeof(*frame));
    }
}

/* The classic "not painted yet" pattern: 16 px checks, light greys (dark
   under forced dark). Scrolling never waits for raster; this marks where
   content is still coming. */
static void checkerboard_tile_to_frame(const TileCache *cache, int tile_x,
                                       int tile_y, uint16_t *frame,
                                       int scroll_y, int viewport_width,
                                       int viewport_height)
{
    uint16_t light = cache->forced_dark ? 0x3186u : 0xef7du;
    uint16_t dark = cache->forced_dark ? 0x2104u : 0xd69au;
    int tile_left = tile_x * TILEFINCH_TILE_SIZE;
    int tile_top = tile_y * TILEFINCH_TILE_SIZE;
    int x0 = tile_left < 0 ? 0 : tile_left;
    int y0 = tile_top < scroll_y ? scroll_y : tile_top;
    int x1 = tile_left + TILEFINCH_TILE_SIZE < viewport_width
             ? tile_left + TILEFINCH_TILE_SIZE : viewport_width;
    int y1 = tile_top + TILEFINCH_TILE_SIZE < scroll_y + viewport_height
             ? tile_top + TILEFINCH_TILE_SIZE : scroll_y + viewport_height;
    for (int world_y = y0; world_y < y1; world_y++) {
        uint16_t *row = frame + (size_t) (world_y - scroll_y) * viewport_width;
        for (int x = x0; x < x1; x++) {
            row[x] = (((x >> 4) ^ (world_y >> 4)) & 1) ? dark : light;
        }
    }
}

void tile_cache_cancel_frame_work(TileCache *cache)
{
    if (cache == NULL) return;
    if (cache->frame_work.pending) cache->frame_jobs_cancelled++;
    memset(&cache->frame_work, 0, sizeof(cache->frame_work));
    cache->canvas_paint_pending = false;
    (void) held_image_release(cache);
}

/* A held decode outlives a call only while a frame's bounded tile work is
   still pending (the page's frame job, whose slices run back to back); a
   pass anything else runs (paint-ahead, a frame already complete) frees it
   before the caller's other work can see less free memory. */
static void held_image_end_call(TileCache *cache)
{
    if (!cache->frame_work.pending) (void) held_image_release(cache);
}

void tile_cache_end_paint_pass(TileCache *cache)
{
    if (cache != NULL) (void) held_image_release(cache);
}

void tile_cache_hold_decodes(TileCache *cache, bool enabled)
{
    if (cache == NULL) return;
    cache->hold_decodes = enabled;
    if (!enabled) (void) held_image_release(cache);
}

bool tile_cache_frame_work_pending(const TileCache *cache)
{
    return cache != NULL && cache->frame_work.pending;
}

bool tile_cache_canvas_frame_work_pending(const TileCache *cache)
{
    return cache != NULL
        && (cache->canvas_paint_pending
            || ((cache->frame_work.pending || cache->frame_work.ready)
                && cache->frame_work.canvas_paint));
}

static bool frame_work_matches(const RenderFrameWork *work, int scroll_y,
                               int viewport_width, int viewport_height)
{
    return work != NULL && (work->pending || work->ready)
        && work->scroll_y == scroll_y
        && work->viewport_width == viewport_width
        && work->viewport_height == viewport_height;
}

static void tile_cache_schedule_frame_work(TileCache *cache, int scroll_y,
                                           int viewport_width,
                                           int viewport_height)
{
    RenderFrameWork *work = &cache->frame_work;
    if (frame_work_matches(work, scroll_y, viewport_width, viewport_height)) {
        return;
    }
    bool canvas_paint = cache->canvas_paint_pending;
    tile_cache_cancel_frame_work(cache);
    tile_cache_sync_visual_scroll(cache);
    int first_tx = 0;
    int last_tx = (viewport_width - 1) / TILEFINCH_TILE_SIZE;
    int first_ty = scroll_y / TILEFINCH_TILE_SIZE;
    int last_ty = (scroll_y + viewport_height - 1) / TILEFINCH_TILE_SIZE;
    size_t columns = (size_t) (last_tx - first_tx + 1);
    size_t rows = (size_t) (last_ty - first_ty + 1);
    size_t required = columns * rows;
    size_t selected = required < cache->tile_capacity
        ? required : cache->tile_capacity;
    size_t first = 0;
    if (required > selected
        && (!cache->last_frame_scroll_valid
            || scroll_y >= cache->last_frame_scroll_y)) {
        first = required - selected;
    }
    *work = (RenderFrameWork) {
        .scroll_y = scroll_y,
        .viewport_width = viewport_width,
        .viewport_height = viewport_height,
        .first_tx = first_tx,
        .first_ty = first_ty,
        .columns = columns,
        .required_tiles = required,
        .next_ordinal = first,
        .end_ordinal = first + selected,
        .pending = selected != 0,
        .ready = selected == 0,
        .canvas_paint = canvas_paint
    };
    cache->canvas_paint_pending = false;
    cache->frame_jobs_scheduled++;
    if (work->ready) cache->frame_jobs_completed++;
}

RenderFrameWorkResult tile_cache_prepare_frame_bounded(
    TileCache *cache, int scroll_y, int viewport_width, int viewport_height,
    uint64_t budget_us, size_t maximum_units)
{
    return tile_cache_prepare_frame_bounded_cancelable(
        cache, scroll_y, viewport_width, viewport_height,
        budget_us, maximum_units, NULL);
}

static RenderFrameWorkResult frame_work_run(
    TileCache *cache, int scroll_y, int viewport_width, int viewport_height,
    uint64_t budget_us, size_t maximum_units,
    const TilefinchCancellation *cancellation);

RenderFrameWorkResult tile_cache_prepare_frame_bounded_cancelable(
    TileCache *cache, int scroll_y, int viewport_width, int viewport_height,
    uint64_t budget_us, size_t maximum_units,
    const TilefinchCancellation *cancellation)
{
    RenderFrameWorkResult result = frame_work_run(
        cache, scroll_y, viewport_width, viewport_height, budget_us,
        maximum_units, cancellation);
    if (cache != NULL) held_image_end_call(cache);
    return result;
}

static RenderFrameWorkResult frame_work_run(
    TileCache *cache, int scroll_y, int viewport_width, int viewport_height,
    uint64_t budget_us, size_t maximum_units,
    const TilefinchCancellation *cancellation)
{
    if (cache != NULL && cache->preparation_polling)
        return RENDER_FRAME_WORK_PENDING;
    if (cache == NULL || cache->tiles == NULL || viewport_width <= 0
        || viewport_height <= 0 || scroll_y < 0) {
        return RENDER_FRAME_WORK_FAILED;
    }
    if (tilefinch_cancellation_requested(cancellation)) {
        tile_cache_cancel_frame_work(cache);
        return RENDER_FRAME_WORK_CANCELLED;
    }
    (void) tile_cache_canvas_materialize(cache);
    scroll_y = viewport_css_to_device(
        &cache->source_layout->viewport, scroll_y);
    int maximum_scroll = cache->layout->height - viewport_height;
    if (maximum_scroll < 0) maximum_scroll = 0;
    if (scroll_y > maximum_scroll) scroll_y = maximum_scroll;
    tile_cache_schedule_frame_work(
        cache, scroll_y, viewport_width, viewport_height);
    RenderFrameWork *work = &cache->frame_work;
    if (work->required_tiles > cache->tile_capacity
        && cache->frame_scratch_tile == NULL) {
        cache->frame_scratch_tile = budget_malloc(
            cache->budget, sizeof(*cache->frame_scratch_tile));
        if (cache->frame_scratch_tile == NULL) {
            tile_cache_cancel_frame_work(cache);
            return RENDER_FRAME_WORK_FAILED;
        }
    }
    if (work->ready) return RENDER_FRAME_WORK_READY;
    if (budget_us == 0) {
        return RENDER_FRAME_WORK_PENDING;
    }

    uint64_t started = render_now_us();
    size_t units = 0;
    size_t visits = 0;
    cache->frame_job_slices++;
    while (work->next_ordinal < work->end_ordinal) {
        /* Tiles are coherent here and the composed frame is untouched. A
           queued controller action gets the next owner turn, without
           cancelling a render or discarding completed tile work. */
        if (!render_platform_cooperate(cache, "render-input-boundary", units,
                                       TILEFINCH_COOPERATE_RENDER_INPUT)) break;
        if (tilefinch_cancellation_requested(cancellation)) {
            tile_cache_cancel_frame_work(cache);
            return RENDER_FRAME_WORK_CANCELLED;
        }
        if (visits != 0 && render_now_us() - started >= budget_us) break;
#ifdef TILEFINCH_LIBRARY
        if (tf_turn && tf_turn->phase == TILEFINCH_PHASE_PAINT &&
            !tf_turn_admit(TILEFINCH_PHASE_PAINT)) break;
#endif
        size_t ordinal = work->next_ordinal;
        int tx = work->first_tx + (int) (ordinal % work->columns);
        int ty = work->first_ty + (int) (ordinal / work->columns);
        RenderTile *resident = find_tile(cache, tx, ty);
        visits++;
        if (resident != NULL) {
            /* A warm viewport must not wait one frame per cached tile.
               Only raster misses consume the expensive-unit allowance;
               resident checks still obey the deadline and bounded range. */
            cache->hits++;
            resident->last_used = ++cache->clock;
            work->next_ordinal++;
            continue;
        }
        if (units == maximum_units) break;
        work->next_ordinal++;
        uint64_t unit_started = render_now_us();
        if (render_tile_miss(cache, tx, ty, NULL, true) == NULL) {
            tile_cache_cancel_frame_work(cache);
            return tilefinch_cancellation_requested(cancellation)
                ? RENDER_FRAME_WORK_CANCELLED
                : RENDER_FRAME_WORK_FAILED;
        }
        uint64_t unit_elapsed = render_now_us() - unit_started;
        if (unit_elapsed > cache->max_frame_job_unit_us) {
            cache->max_frame_job_unit_us = unit_elapsed;
        }
        units++;
        cache->frame_job_units++;
#ifdef TILEFINCH_LIBRARY
        if (tf_turn) ++tf_turn->report->raster_tiles;
#endif
        if (tilefinch_cancellation_requested(cancellation)) {
            tile_cache_cancel_frame_work(cache);
            return RENDER_FRAME_WORK_CANCELLED;
        }
    }
    uint64_t elapsed = render_now_us() - started;
    cache->frame_job_us += elapsed;
    if (elapsed > cache->max_frame_job_slice_us) {
        cache->max_frame_job_slice_us = elapsed;
    }
    if (elapsed > budget_us) cache->frame_job_slice_overruns++;
    if (work->next_ordinal == work->end_ordinal) {
        work->pending = false;
        work->ready = true;
        cache->frame_jobs_completed++;
        return RENDER_FRAME_WORK_READY;
    }
    if (elapsed >= budget_us) cache->frame_job_budget_exhaustions++;
    return RENDER_FRAME_WORK_PENDING;
}

bool tile_cache_compose_resident(TileCache *cache, int scroll_y,
                                 int viewport_width, int viewport_height)
{
    if (cache == NULL || cache->tiles == NULL || cache->frame == NULL
        || cache->frame_composing || cache->preparation_polling
        || viewport_width != cache->last_frame_viewport_width
        || viewport_height != cache->last_frame_viewport_height
        || tile_cache_canvas_deferral(cache) != NULL) return false;
    if (scroll_y > cache->last_frame_maximum_scroll)
        scroll_y = cache->last_frame_maximum_scroll;
    if (scroll_y < 0) scroll_y = 0;
    int last_tx = (viewport_width - 1) / TILEFINCH_TILE_SIZE;
    int first_ty = scroll_y / TILEFINCH_TILE_SIZE;
    int last_ty = (scroll_y + viewport_height - 1) / TILEFINCH_TILE_SIZE;
#ifdef TILEFINCH_LIBRARY_DISPLAY
    render_damage_untracked_write(cache);
#endif
    for (int ty = first_ty; ty <= last_ty; ty++) {
        for (int tx = 0; tx <= last_tx; tx++) {
            const RenderTile *tile = find_tile(cache, tx, ty);
            if (tile != NULL)
                copy_tile_to_frame(tile, cache->frame, scroll_y,
                                   viewport_width, viewport_height);
            else
                checkerboard_tile_to_frame(cache, tx, ty, cache->frame,
                                           scroll_y, viewport_width,
                                           viewport_height);
        }
    }
    cache->last_frame_scroll_valid = false;
    return true;
}

bool tile_cache_render_frame(TileCache *cache, int scroll_y,
                             int viewport_width, int viewport_height,
                             const char *output_path)
{
    if (cache != NULL && cache->preparation_polling) return false;
    if (cache == NULL || cache->tiles == NULL || viewport_width <= 0
        || viewport_height <= 0 || viewport_width > TILEFINCH_MAX_WIDTH
        || viewport_height > TILEFINCH_MAX_HEIGHT
        || scroll_y < 0) return false;
    /* Tile composition may keep unchanged frame rows; give them the
       deferred canvas pixels first (or force a full repaint). */
    (void) tile_cache_canvas_materialize(cache);
    cache->placeholder_tiles = 0;
    if (!cache->placeholder_missing) {
        if (cache->frame_work.pending) tile_cache_cancel_frame_work(cache);
        cache->frame_work.ready = false;
    }
    uint64_t started = render_now_us();
    tile_cache_sync_visual_scroll(cache);
    scroll_y = viewport_css_to_device(&cache->source_layout->viewport,
                                      scroll_y);
    int maximum_scroll = cache->layout->height - viewport_height;
    if (maximum_scroll < 0) maximum_scroll = 0;
    if (scroll_y > maximum_scroll) scroll_y = maximum_scroll;
    size_t pixels = (size_t) viewport_width * (size_t) viewport_height;
    bool temporary_frame = cache->frame == NULL;
    uint16_t *frame = temporary_frame
                      ? budget_alloc_array(cache->budget, pixels, sizeof(*frame))
                      : cache->frame;
    if (!temporary_frame && cache->frame_pixels < pixels) return false;
    if (frame == NULL) return false;
    /*
     * Prepare overflow geometry before any optional frame scratch allocation.
     * Besides making the cache available for the overlay pass, this keeps an
     * allocation failure in the geometry accelerator local to that optional
     * accelerator: rendering can then take its exact scan fallback while the
     * independent tile admission path remains free to allocate its scratch.
     */
    if (cache->layout->command_flags != NULL) {
        (void) render_overflow_cache_prepare(cache);
    }
    bool fixed_cached = cache->layout->fixed_count != 0
        && render_build_fixed_cache(cache, viewport_width, viewport_height);
    /* All expensive reusable preparation precedes the first framebuffer
       write. No cooperative presentation may sample a half-composed frame. */
    (void) render_platform_cooperate(cache, "render-compose", 1u,
                                     TILEFINCH_COOPERATE_RENDER_COMPOSE);
    cache->frame_composing = true;
    tilefinch_platform_render_shell_borrow_begin();
    uint64_t phase_started = render_now_us();
    uint64_t phase_elapsed = phase_started - started;
    cache->frame_setup_us += phase_elapsed;
    if (phase_elapsed > cache->max_frame_setup_us) {
        cache->max_frame_setup_us = phase_elapsed;
    }
    bool ok = true;
    int first_tx = 0;
    int last_tx = (viewport_width - 1) / TILEFINCH_TILE_SIZE;
    int first_ty = scroll_y / TILEFINCH_TILE_SIZE;
    int last_ty = (scroll_y + viewport_height - 1) / TILEFINCH_TILE_SIZE;
    size_t columns = (size_t) (last_tx - first_tx + 1);
    size_t rows = (size_t) (last_ty - first_ty + 1);
    size_t required_tiles = columns * rows;
#ifdef TILEFINCH_LIBRARY_DISPLAY
    render_damage_compose_begin(cache, frame, scroll_y, viewport_width,
                         viewport_height, TF_COMPOSE_TILES,
                         cache->layout->fixed_count != 0 && fixed_cached);
#endif
    if (required_tiles > cache->tile_capacity && required_tiles <= 64u) {
        uint64_t resident = 0;
        size_t ordinal = 0;
        for (int ty = first_ty; ty <= last_ty; ty++) {
            for (int tx = first_tx; tx <= last_tx; tx++, ordinal++) {
                RenderTile *tile = find_tile(cache, tx, ty);
                if (tile == NULL) {
                    cache->misses++;
                    continue;
                }
                resident |= UINT64_C(1) << ordinal;
                cache->hits++;
                cache->frame_preserved_tiles++;
                tile->last_used = ++cache->clock;
                copy_tile_to_frame(tile, frame, scroll_y, viewport_width,
                                   viewport_height);
            }
        }
        if (cache->placeholder_missing) {
            ordinal = 0;
            for (int ty = first_ty; ty <= last_ty; ty++) {
                for (int tx = first_tx; tx <= last_tx; tx++, ordinal++) {
                    if ((resident & (UINT64_C(1) << ordinal)) != 0) continue;
                    checkerboard_tile_to_frame(cache, tx, ty, frame, scroll_y,
                                               viewport_width,
                                               viewport_height);
                    cache->placeholder_tiles++;
                }
            }
        } else {
            if (cache->frame_scratch_tile == NULL) {
                cache->frame_scratch_tile = budget_malloc(
                    cache->budget, sizeof(*cache->frame_scratch_tile));
            }
            if (cache->frame_scratch_tile != NULL) {
                uint64_t required_mask = required_tiles == 64u
                    ? UINT64_MAX : (UINT64_C(1) << required_tiles) - 1u;
                uint64_t desired = 0;
                if (cache->last_frame_scroll_valid
                    && scroll_y == cache->last_frame_scroll_y) {
                    desired = resident;
                    size_t desired_count = 0;
                    for (uint64_t bits = desired; bits != 0; bits &= bits - 1u) {
                        desired_count++;
                    }
                    for (size_t at = required_tiles;
                         at != 0 && desired_count < cache->tile_capacity;) {
                        at--;
                        uint64_t bit = UINT64_C(1) << at;
                        if (desired & bit) continue;
                        desired |= bit;
                        desired_count++;
                    }
                } else if (cache->last_frame_scroll_valid
                           && scroll_y < cache->last_frame_scroll_y) {
                    desired = (UINT64_C(1) << cache->tile_capacity) - 1u;
                } else {
                    size_t first_desired = required_tiles - cache->tile_capacity;
                    desired = required_mask
                        & ~((UINT64_C(1) << first_desired) - 1u);
                }
                uint64_t missing = required_mask & ~resident;
                ordinal = 0;
                for (int ty = first_ty; ty <= last_ty && ok; ty++) {
                    for (int tx = first_tx; tx <= last_tx && ok;
                         tx++, ordinal++) {
                        uint64_t bit = UINT64_C(1) << ordinal;
                        if (!(missing & bit) || (desired & bit)) continue;
                        RenderTile *scratch = cache->frame_scratch_tile;
                        scratch->valid = true;
                        scratch->tile_x = tx;
                        scratch->tile_y = ty;
                        scratch->last_used = ++cache->clock;
                        render_rasterize_tile(cache, scratch);
                        copy_tile_to_frame(scratch, frame, scroll_y,
                                           viewport_width, viewport_height);
                    }
                }
                ordinal = 0;
                for (int ty = first_ty; ty <= last_ty && ok; ty++) {
                    for (int tx = first_tx; tx <= last_tx && ok;
                         tx++, ordinal++) {
                        uint64_t bit = UINT64_C(1) << ordinal;
                        if (!(missing & bit) || !(desired & bit)) continue;
                        RenderTile *victim = tile_victim_outside_set(
                            cache, desired, first_tx, first_ty, columns, rows);
                        RenderTile *tile = render_tile_miss(
                            cache, tx, ty, victim, false);
                        if (tile == NULL) { ok = false; break; }
                        copy_tile_to_frame(tile, frame, scroll_y, viewport_width,
                                           viewport_height);
                    }
                }
            } else {
                RenderTile *churn = NULL;
                ordinal = 0;
                for (int ty = first_ty; ty <= last_ty && ok; ty++) {
                    for (int tx = first_tx; tx <= last_tx && ok;
                         tx++, ordinal++) {
                        if ((resident & (UINT64_C(1) << ordinal)) != 0) continue;
                        RenderTile *victim = tile_victim(cache);
                        if (victim != NULL && victim->valid) {
                            if (churn == NULL) churn = victim;
                            victim = churn;
                        }
                        RenderTile *tile = render_tile_miss(
                            cache, tx, ty, victim, false);
                        if (tile == NULL) { ok = false; break; }
                        copy_tile_to_frame(tile, frame, scroll_y, viewport_width,
                                           viewport_height);
                    }
                }
            }
        }
    } else {
        for (int ty = first_ty; ty <= last_ty && ok; ty++) {
            for (int tx = first_tx; tx <= last_tx && ok; tx++) {
                if (cache->placeholder_missing) {
                    RenderTile *resident_tile = find_tile(cache, tx, ty);
                    if (resident_tile == NULL) {
                        checkerboard_tile_to_frame(
                            cache, tx, ty, frame, scroll_y, viewport_width,
                            viewport_height);
                        cache->placeholder_tiles++;
                        continue;
                    }
                    cache->hits++;
                    resident_tile->last_used = ++cache->clock;
                    copy_tile_to_frame(resident_tile, frame, scroll_y,
                                       viewport_width, viewport_height);
                    continue;
                }
                RenderTile *tile = ensure_tile(cache, tx, ty);
                if (tile == NULL) { ok = false; break; }
                copy_tile_to_frame(tile, frame, scroll_y, viewport_width,
                                   viewport_height);
            }
        }
    }
    uint64_t phase_finished = render_now_us();
    phase_elapsed = phase_finished - phase_started;
    cache->frame_tile_us += phase_elapsed;
    if (phase_elapsed > cache->max_frame_tile_us) {
        cache->max_frame_tile_us = phase_elapsed;
    }
    phase_started = phase_finished;
    if (ok) paint_overflow_commands(cache, frame, scroll_y, viewport_width,
                                    viewport_height);
    phase_finished = render_now_us();
    phase_elapsed = phase_finished - phase_started;
    cache->frame_overflow_us += phase_elapsed;
    if (phase_elapsed > cache->max_frame_overflow_us) {
        cache->max_frame_overflow_us = phase_elapsed;
    }
    phase_started = phase_finished;
    if (ok) render_paint_sticky_overlays(cache, frame, scroll_y, viewport_width,
                                  viewport_height, 0);
    phase_finished = render_now_us();
    phase_elapsed = phase_finished - phase_started;
    cache->frame_sticky_us += phase_elapsed;
    if (phase_elapsed > cache->max_frame_sticky_us) {
        cache->max_frame_sticky_us = phase_elapsed;
    }
    phase_started = phase_finished;
    if (ok) render_paint_layers(cache, frame, scroll_y, viewport_width,
                                viewport_height, fixed_cached);
    phase_finished = render_now_us();
    phase_elapsed = phase_finished - phase_started;
    cache->frame_fixed_us += phase_elapsed;
    if (phase_elapsed > cache->max_frame_fixed_us) {
        cache->max_frame_fixed_us = phase_elapsed;
    }
    phase_started = phase_finished;
    if (ok) paint_scroll_indicator(cache, frame, scroll_y, viewport_width,
                                   viewport_height);
    phase_finished = render_now_us();
    cache->frame_indicator_us += phase_finished - phase_started;
#ifdef TILEFINCH_LIBRARY_DISPLAY
    render_damage_compose_end(cache, frame, ok, TF_COMPOSE_TILES);
#endif
    if (ok) {
        cache->last_frame_scroll_y = scroll_y;
        cache->last_frame_maximum_scroll = maximum_scroll;
        cache->last_frame_viewport_width = viewport_width;
        cache->last_frame_viewport_height = viewport_height;
        cache->last_frame_scroll_valid = true;
        cache->presented_scroll_y = scroll_y;
        cache->presented_scroll_valid = true;
    }
    if (ok && output_path != NULL) {
        uint64_t write_started = render_now_us();
        ok = render_write_frame_ppm(
            output_path, frame,
            temporary_frame ? pixels : cache->frame_pixels,
            viewport_width, viewport_height);
        cache->frame_io_us += render_now_us() - write_started;
    }
    if (temporary_frame) budget_free(cache->budget, frame);
    /* The frame's paint pass is over (a placeholder frame, drawn while
       bounded slices still paint its tiles, is not the end of it). */
    if (!cache->frame_work.pending) (void) held_image_release(cache);
    tilefinch_platform_render_shell_borrow_end();
    cache->frame_composing = false;
    (void) render_platform_cooperate(cache, "render-compose", 0u,
                                     TILEFINCH_COOPERATE_RENDER_COMPOSE);
    uint64_t elapsed = render_now_us() - started;
    cache->frame_us += elapsed;
    if (elapsed > cache->max_frame_us) cache->max_frame_us = elapsed;
    cache->frames_rendered++;
    TILEFINCH_WORK_ADD(frames, 1);
    return ok;
}

enum {
    RENDER_IDLE_SCAN_UNIT = 32,
    RENDER_IDLE_MAXIMUM_OVERLAY_CANDIDATES = 512,
    RENDER_IDLE_MAXIMUM_OVERFLOW_CANDIDATES = 512,
    RENDER_IDLE_MAXIMUM_OVERLAY_IMAGE_PREWARMS = 4,
    RENDER_IDLE_MAXIMUM_OVERFLOW_IMAGE_PREWARMS = 4,
    RENDER_IDLE_MAXIMUM_IMAGE_PIXELS = 8192,
    RENDER_IDLE_MAXIMUM_ENCODED_IMAGE_BYTES = 32 * 1024,
    /* One 60 Hz frame period: how long paint-ahead tiles may hold an idle
       turn (tile_cache_run_idle_work). */
    RENDER_IDLE_TILE_TURN_US = 16667
};

static bool idle_image_admitted(TileCache *cache,
                                const ImageResource *image,
                                const DrawCommand *command)
{
    if (cache == NULL || image == NULL || command == NULL
        || image->width <= 0 || image->height <= 0
        || command->width <= 0 || command->height <= 0
        || (size_t) image->width > SIZE_MAX / (size_t) image->height
        || (size_t) command->width > SIZE_MAX / (size_t) command->height) {
        return false;
    }
    size_t source_pixels = (size_t) image->width * (size_t) image->height;
    size_t target_pixels = (size_t) command->width * (size_t) command->height;
    bool admitted = source_pixels <= RENDER_IDLE_MAXIMUM_IMAGE_PIXELS
        && target_pixels <= RENDER_IDLE_MAXIMUM_IMAGE_PIXELS
        && (image->pixels != NULL
            || image->encoded_length
                   <= RENDER_IDLE_MAXIMUM_ENCODED_IMAGE_BYTES);
    if (cache->idle_work.allow_large_images) admitted = true;
    if (!admitted) cache->idle_image_admission_skips++;
    return admitted;
}

static bool prefetch_command_image(TileCache *cache,
                                   const DrawCommand *command,
                                   bool overflow)
{
    if (cache == NULL || command == NULL || command->type != DRAW_IMAGE || command->image == NULL
        || (command->image_fit & LAYOUT_IMAGE_DROP_SHADOW)
        || !image_resource_available(command->image)
        || !idle_image_admitted(cache, command->image, command)) return false;
    size_t builds_before = cache->decoded_image_builds
        + cache->scaled_image_builds;
    int pixel_width = 0, pixel_height = 0;
    unsigned char *temporary = NULL;
    bool grayscale = false;
    bool rgb565 = false;
    const unsigned char *pixels = render_image_pixels_for_command(
        cache, command->image, command, &pixel_width, &pixel_height,
        &temporary, &grayscale, &rgb565);
    image_command_done(cache, pixels, temporary);
    if (cache->decoded_image_builds + cache->scaled_image_builds
        > builds_before) {
        if (overflow) cache->overflow_images_prewarmed++;
        else cache->overlay_images_prewarmed++;
    }
    return true;
}

static bool prefetch_overflow_image(
    TileCache *cache, size_t order, int band_top, int band_bottom,
    size_t *warmed)
{
    if (cache == NULL || warmed == NULL
        || order >= cache->layout->paint_order_count) return false;
    size_t index = cache->layout->paint_order[order];
    if (index >= cache->layout->count
        || !(cache->layout->command_flags[index]
             & LAYOUT_COMMAND_OVERFLOW)) return false;
    const DrawCommand *command = &cache->layout->commands[index];
    int64_t command_bottom = (int64_t) command->y + command->height;
    if (command->type != DRAW_IMAGE || command->image == NULL
        || command->y >= band_bottom
        || command_bottom <= band_top
        || !image_resource_available(command->image)) return false;
    (void) prefetch_command_image(cache, command, true);
    (*warmed)++;
    return true;
}

void tile_cache_cancel_idle_work(TileCache *cache)
{
    if (cache == NULL) return;
    held_image_end_call(cache);
    if (!cache->idle_work.pending) return;
    cache->idle_jobs_cancelled++;
    memset(&cache->idle_work, 0, sizeof(cache->idle_work));
}

bool tile_cache_idle_work_pending(const TileCache *cache)
{
    return cache != NULL && cache->idle_work.pending;
}

static void tile_cache_complete_idle_work(TileCache *cache)
{
    cache->idle_jobs_completed++;
    cache->prefetch_rows++;
    memset(&cache->idle_work, 0, sizeof(cache->idle_work));
}

static void tile_cache_idle_begin_overflow(TileCache *cache)
{
    RenderIdleWork *work = &cache->idle_work;
    if (cache->layout->command_flags == NULL
        || cache->layout->paint_order_count != cache->layout->count) {
        work->stage = RENDER_IDLE_WORK_COMPLETE;
        return;
    }
    if (cache->layout->spatial_band_offsets != NULL
        && work->tile_y >= 0
        && (size_t) work->tile_y < cache->layout->spatial_band_count) {
        work->band_at =
            cache->layout->spatial_band_offsets[work->tile_y];
        work->band_end =
            cache->layout->spatial_band_offsets[work->tile_y + 1];
        work->stage = RENDER_IDLE_WORK_OVERFLOW_BAND;
    } else {
        work->fallback_order = 0;
        work->stage = RENDER_IDLE_WORK_OVERFLOW_FALLBACK;
    }
}

static void tile_cache_idle_advance_overlay_range(TileCache *cache)
{
    RenderIdleWork *work = &cache->idle_work;
    while (work->stage == RENDER_IDLE_WORK_OVERLAY_STICKY
           && work->range_index < cache->layout->sticky_count) {
        const StickyRange *range =
            &cache->layout->sticky_ranges[work->range_index];
        if (work->command_index < range->command_start) {
            work->command_index = range->command_start;
        }
        if (work->command_index < range->command_end
            && work->command_index < cache->layout->count) return;
        work->range_index++;
        work->command_index = 0;
    }
    if (work->stage == RENDER_IDLE_WORK_OVERLAY_STICKY) {
        work->stage = RENDER_IDLE_WORK_OVERLAY_FIXED;
        work->range_index = 0;
        work->command_index = 0;
    }
    while (work->stage == RENDER_IDLE_WORK_OVERLAY_FIXED
           && work->range_index < cache->layout->fixed_count) {
        const FixedRange *range =
            &cache->layout->fixed_ranges[work->range_index];
        if (work->command_index < range->command_start) {
            work->command_index = range->command_start;
        }
        if (work->command_index < range->command_end
            && work->command_index < cache->layout->count) return;
        work->range_index++;
        work->command_index = 0;
    }
    if (work->stage == RENDER_IDLE_WORK_OVERLAY_FIXED) {
        cache->overlay_images_prewarm_complete = true;
        tile_cache_idle_begin_overflow(cache);
    }
}

void tile_cache_schedule_prefetch_row(TileCache *cache, int world_y,
                                      int viewport_width)
{
    if (cache == NULL || cache->layout == NULL
        || cache->source_layout == NULL || world_y < 0
        || viewport_width <= 0) return;
    world_y = viewport_css_to_device(&cache->source_layout->viewport,
                                     world_y);
    int tile_y = world_y / TILEFINCH_TILE_SIZE;
    if (cache->idle_work.pending
        && cache->idle_work.tile_y == tile_y
        && cache->idle_work.viewport_width == viewport_width) return;
    /* tile_cache_prefetch_tile never evicts a viewport-resident tile. A
       cache that cannot hold one presented screen plus one speculative row
       (the PSP's eight tiles against twelve to sixteen on screen) has no
       victim to offer, so the row stage would only walk the tiles and
       count misses. Skip straight to the overlay/glyph stages instead. */
    int last_tile_x = (viewport_width - 1) / TILEFINCH_TILE_SIZE;
    int next_tile_x = 0;
    size_t extra_rows = 0;
    int row_step = 1;
    if (cache->last_frame_scroll_valid) {
        int first_y = cache->last_frame_scroll_y / TILEFINCH_TILE_SIZE;
        int last_y = (int) (((int64_t) cache->last_frame_scroll_y
                             + cache->last_frame_viewport_height - 1)
                            / TILEFINCH_TILE_SIZE);
        int columns = (cache->last_frame_viewport_width - 1)
                      / TILEFINCH_TILE_SIZE + 1;
        size_t resident = (size_t) (last_y - first_y + 1) * (size_t) columns;
        if (cache->tile_capacity <= resident) {
            next_tile_x = last_tile_x + 1;
        } else {
            /* Paint ahead as far as spare slots allow, up to two rows: one
               Page Down moves most of a screen (about two tile rows). */
            size_t rows_ahead = (cache->tile_capacity - resident)
                                / (size_t) columns;
            if (rows_ahead > 2u) rows_ahead = 2u;
            extra_rows = rows_ahead > 1u ? rows_ahead - 1u : 0u;
            if (tile_y < first_y) row_step = -1;
        }
    }
    tile_cache_cancel_idle_work(cache);
    uint64_t generation = cache->idle_work.generation + 1u;
    cache->idle_work = (RenderIdleWork) {
        .stage = RENDER_IDLE_WORK_TILES,
        .tile_y = tile_y,
        .viewport_width = viewport_width,
        .next_tile_x = next_tile_x,
        .last_tile_x = last_tile_x,
        .generation = generation,
        .extra_rows = extra_rows,
        .row_step = row_step,
        .prefetch_scroll_y = cache->last_frame_scroll_y,
        .pending = true
    };
    cache->idle_jobs_scheduled++;
}

static void tile_cache_run_overlay_unit(TileCache *cache)
{
    RenderIdleWork *work = &cache->idle_work;
    size_t scanned = 0;
    while (work->pending && scanned < RENDER_IDLE_SCAN_UNIT
           && work->overlay_candidates
                  < RENDER_IDLE_MAXIMUM_OVERLAY_CANDIDATES
           && work->overlay_images_warmed
                  < RENDER_IDLE_MAXIMUM_OVERLAY_IMAGE_PREWARMS
           && (work->stage == RENDER_IDLE_WORK_OVERLAY_STICKY
               || work->stage == RENDER_IDLE_WORK_OVERLAY_FIXED)) {
        tile_cache_idle_advance_overlay_range(cache);
        if (work->stage != RENDER_IDLE_WORK_OVERLAY_STICKY
            && work->stage != RENDER_IDLE_WORK_OVERLAY_FIXED) break;
        const DrawCommand *command =
            &cache->layout->commands[work->command_index++];
        work->overlay_candidates++;
        scanned++;
        if (prefetch_command_image(cache, command, false)) {
            work->overlay_images_warmed++;
            break;
        }
    }
    if (work->stage == RENDER_IDLE_WORK_OVERLAY_STICKY
        || work->stage == RENDER_IDLE_WORK_OVERLAY_FIXED) {
        if (work->overlay_candidates
                >= RENDER_IDLE_MAXIMUM_OVERLAY_CANDIDATES
            || work->overlay_images_warmed
                >= RENDER_IDLE_MAXIMUM_OVERLAY_IMAGE_PREWARMS) {
            cache->overlay_images_prewarm_complete = true;
            tile_cache_idle_begin_overflow(cache);
        } else {
            tile_cache_idle_advance_overlay_range(cache);
        }
    }
}

static void tile_cache_run_overflow_unit(TileCache *cache)
{
    RenderIdleWork *work = &cache->idle_work;
    int band_top = work->tile_y * TILEFINCH_TILE_SIZE;
    int band_bottom = band_top + TILEFINCH_TILE_SIZE;
    size_t scanned = 0;
    while (work->pending && scanned < RENDER_IDLE_SCAN_UNIT
           && work->overflow_candidates
                  < RENDER_IDLE_MAXIMUM_OVERFLOW_CANDIDATES
           && work->overflow_images_warmed
                  < RENDER_IDLE_MAXIMUM_OVERFLOW_IMAGE_PREWARMS) {
        size_t order = SIZE_MAX;
        if (work->stage == RENDER_IDLE_WORK_OVERFLOW_BAND) {
            if (work->band_at < work->band_end) {
                order = cache->layout->spatial_band_orders[work->band_at++];
            } else {
                work->stage = RENDER_IDLE_WORK_OVERFLOW_GLOBAL;
                continue;
            }
        } else if (work->stage == RENDER_IDLE_WORK_OVERFLOW_GLOBAL) {
            if (work->global_at < cache->layout->spatial_global_count) {
                order = cache->layout->spatial_global_orders[
                    work->global_at++];
            } else {
                work->stage = RENDER_IDLE_WORK_COMPLETE;
                break;
            }
        } else if (work->stage == RENDER_IDLE_WORK_OVERFLOW_FALLBACK) {
            if (work->fallback_order < cache->layout->count) {
                order = work->fallback_order++;
            } else {
                work->stage = RENDER_IDLE_WORK_COMPLETE;
                break;
            }
        } else {
            break;
        }
        work->overflow_candidates++;
        scanned++;
        if (order != SIZE_MAX && prefetch_overflow_image(
                cache, order, band_top, band_bottom,
                &work->overflow_images_warmed)) break;
    }
    if (work->overflow_candidates
            >= RENDER_IDLE_MAXIMUM_OVERFLOW_CANDIDATES
        || work->overflow_images_warmed
            >= RENDER_IDLE_MAXIMUM_OVERFLOW_IMAGE_PREWARMS) {
        work->stage = RENDER_IDLE_WORK_COMPLETE;
    }
}

static void tile_cache_prefetch_tile(TileCache *cache, int tx, int ty)
{
    /* Speculation may use free/stale/offscreen slots, never evict a tile
       retained for the presented viewport. A small cache cannot hold even
       one screen: prefetching into it just repeats that work next frame. */
    if (!cache->last_frame_scroll_valid) {
        (void) ensure_tile(cache, tx, ty);
        return;
    }
    if (find_tile(cache, tx, ty) != NULL) {
        cache->hits++;
        return;
    }
    int first_y = cache->last_frame_scroll_y / TILEFINCH_TILE_SIZE;
    int last_y = (int) (((int64_t) cache->last_frame_scroll_y
                         + cache->last_frame_viewport_height - 1)
                        / TILEFINCH_TILE_SIZE);
    int last_x = (cache->last_frame_viewport_width - 1) / TILEFINCH_TILE_SIZE;
    RenderTile *victim = NULL;
    for (size_t i = 0; i < cache->tile_capacity; i++) {
        RenderTile *tile = cache->tiles[i];
        if (tile == NULL) {
            tile = tile_slot(cache, i);
            if (tile == NULL) continue;
        }
        if (!tile->valid) { victim = tile; break; }
        if (tile->tile_x >= 0 && tile->tile_x <= last_x
            && tile->tile_y >= first_y && tile->tile_y <= last_y) continue;
        if (victim == NULL || tile->last_used < victim->last_used) victim = tile;
    }
    if (victim != NULL) (void) render_tile_miss(cache, tx, ty, victim, true);
}

static void tile_cache_run_idle_unit(TileCache *cache)
{
    RenderIdleWork *work = &cache->idle_work;
    if (work->stage == RENDER_IDLE_WORK_OVERLAY_STICKY
        || work->stage == RENDER_IDLE_WORK_OVERLAY_FIXED) {
        tile_cache_run_overlay_unit(cache);
    } else if (work->stage == RENDER_IDLE_WORK_OVERFLOW_BAND
               || work->stage == RENDER_IDLE_WORK_OVERFLOW_GLOBAL
               || work->stage == RENDER_IDLE_WORK_OVERFLOW_FALLBACK) {
        tile_cache_run_overflow_unit(cache);
    } else if (work->stage == RENDER_IDLE_WORK_TILES) {
        if (work->next_tile_x <= work->last_tile_x) {
            tile_cache_prefetch_tile(cache, work->next_tile_x++, work->tile_y);
        }
        if (work->next_tile_x > work->last_tile_x && work->extra_rows != 0) {
            int next_y = work->tile_y + work->row_step;
            int64_t height = cache->layout == NULL ? 0 : cache->layout->height;
            if (next_y >= 0
                && (int64_t) next_y * TILEFINCH_TILE_SIZE < height) {
                work->tile_y = next_y;
                work->next_tile_x = 0;
            }
            work->extra_rows--;
        }
        if (work->next_tile_x > work->last_tile_x && work->extra_rows == 0) {
            cache->prefetch_done = true;
            cache->prefetch_done_scroll_y = work->prefetch_scroll_y;
        }
        if (work->next_tile_x > work->last_tile_x) {
            if (!cache->overlay_images_prewarm_complete) {
                work->stage = RENDER_IDLE_WORK_OVERLAY_STICKY;
                work->range_index = 0;
                work->command_index = 0;
                tile_cache_idle_advance_overlay_range(cache);
            } else {
                tile_cache_idle_begin_overflow(cache);
            }
        }
    } else if (work->stage == RENDER_IDLE_WORK_COMPLETE) {
        tile_cache_complete_idle_work(cache);
    } else {
        work->stage = RENDER_IDLE_WORK_COMPLETE;
    }
}

static bool idle_work_run(TileCache *cache, uint64_t budget_us,
                          size_t maximum_units);

bool tile_cache_run_idle_work(TileCache *cache, uint64_t budget_us,
                              size_t maximum_units)
{
    bool pending = idle_work_run(cache, budget_us, maximum_units);
    if (cache != NULL) held_image_end_call(cache);
    return pending;
}

static bool idle_work_run(TileCache *cache, uint64_t budget_us,
                          size_t maximum_units)
{
    if (cache == NULL || !cache->idle_work.pending || budget_us == 0
        || maximum_units == 0) return false;
    uint64_t started = render_now_us();
    bool startup = cache->idle_work.startup;
    size_t units = 0;
    while (cache->idle_work.pending && units < maximum_units) {
#ifdef TILEFINCH_LIBRARY
        if (!startup && tf_turn && tf_turn->phase == TILEFINCH_PHASE_IDLE &&
            !tf_turn_admit(TILEFINCH_PHASE_IDLE)) break;
#endif
        /* A tile itself is unbreakable. Input queued during it must defer
           the next unit, without reentering this borrowed render shell. */
        if (!startup && !render_platform_cooperate(
                cache, "render-idle-input", units,
                TILEFINCH_COOPERATE_RENDER_INPUT)) break;
        uint64_t unit_started = render_now_us();
        tile_cache_run_idle_unit(cache);
#ifdef TILEFINCH_LIBRARY
        if (tf_turn) ++tf_turn->report->idle_units;
#endif
        uint64_t unit_elapsed = render_now_us() - unit_started;
        if (startup) {
            if (unit_elapsed > cache->max_startup_visual_unit_us) {
                cache->max_startup_visual_unit_us = unit_elapsed;
            }
        } else if (unit_elapsed > cache->max_idle_unit_us) {
            cache->max_idle_unit_us = unit_elapsed;
        }
        units++;
        /* A paint-ahead tile is one unbreakable unit, longer than the idle
           budget on the PSP, so that budget alone admits one tile per
           vblank-paced turn: a settled page's next screen took four turns
           and a press two turns after settling found it half drawn. Tiles
           keep a quiet turn up to one frame period; the boundary above
           yields to queued presses. Later stages keep the caller's budget. */
        uint64_t turn_us = budget_us;
        if (!startup && cache->idle_work.stage == RENDER_IDLE_WORK_TILES
            && turn_us < RENDER_IDLE_TILE_TURN_US)
            turn_us = RENDER_IDLE_TILE_TURN_US;
        if (render_now_us() - started >= turn_us) {
            if (cache->idle_work.pending) cache->idle_budget_exhaustions++;
            break;
        }
    }
    uint64_t elapsed = render_now_us() - started;
    if (startup) {
        cache->startup_visual_slices++;
        cache->startup_visual_us += elapsed;
        if (elapsed > cache->max_startup_visual_slice_us) {
            cache->max_startup_visual_slice_us = elapsed;
        }
    } else {
        cache->idle_slices++;
        cache->idle_units += units;
        cache->idle_us += elapsed;
        if (elapsed > cache->max_idle_slice_us) {
            cache->max_idle_slice_us = elapsed;
        }
        if (elapsed > budget_us) cache->idle_slice_overruns++;
    }
    /* Preserve the older names in diagnostics while callers migrate. */
    cache->prefetch_us += elapsed;
    if (elapsed > cache->max_prefetch_us) cache->max_prefetch_us = elapsed;
    return cache->idle_work.pending;
}

void tile_cache_prepare_startup_visuals(TileCache *cache, int first_world_y,
                                        int viewport_width,
                                        uint64_t total_budget_us,
                                        size_t maximum_rows)
{
    if (cache == NULL || cache->source_layout == NULL || first_world_y < 0
        || viewport_width <= 0 || total_budget_us == 0
        || maximum_rows == 0) return;
    int css_step = viewport_device_to_css(
        &cache->source_layout->viewport, TILEFINCH_TILE_SIZE);
    if (css_step < 1) css_step = 1;
    uint64_t started = render_now_us();
    int world_y = first_world_y;
    for (size_t row = 0; row < maximum_rows; row++) {
        if (world_y >= cache->source_layout->height) break;
        uint64_t elapsed = render_now_us() - started;
        if (elapsed >= total_budget_us) break;
        tile_cache_schedule_prefetch_row(cache, world_y, viewport_width);
        if (!cache->idle_work.pending) break;
        cache->idle_work.startup = true;
        cache->idle_work.allow_large_images = true;
        (void) idle_work_run(cache, total_budget_us - elapsed, 32);
        if (cache->idle_work.pending) break;
        if (world_y > INT_MAX - css_step) break;
        world_y += css_step;
    }
    held_image_end_call(cache);
    if (cache->idle_work.pending) {
        /*
         * The startup allowance is only a policy for the synchronous
         * first-paint window.  Keep the exact tile/range/glyph cursor so the
         * ordinary idle pump can resume it instead of rescanning the row.
         * Completed tiles and cache admissions were already retained; the
         * remaining units continue under the normal post-paint image bound.
         */
        cache->idle_work.startup = false;
        cache->idle_work.allow_large_images = false;
    }
}

void tile_cache_prefetch_row(TileCache *cache, int world_y, int viewport_width)
{
    tile_cache_schedule_prefetch_row(cache, world_y, viewport_width);
    while (tile_cache_idle_work_pending(cache))
        (void) idle_work_run(cache, UINT64_MAX / 2u, 2048);
    if (cache != NULL) held_image_end_call(cache);
}

bool tile_cache_prefetch_satisfied(const TileCache *cache)
{
    return cache != NULL && cache->prefetch_done
        && cache->last_frame_scroll_valid
        && cache->prefetch_done_scroll_y == cache->last_frame_scroll_y;
}

void tile_cache_invalidate_rect(TileCache *cache, int left, int top,
                                int right, int bottom)
{
    if (cache == NULL || cache->tiles == NULL || right <= left
        || bottom <= top) return;
    tile_cache_cancel_frame_work(cache);
    cache->prefetch_done = false;
    for (size_t i = 0; i < cache->tile_capacity; i++) {
        RenderTile *tile = cache->tiles[i];
        if (tile == NULL || !tile->valid) continue;
        int tile_left = tile->tile_x * TILEFINCH_TILE_SIZE;
        int tile_top = tile->tile_y * TILEFINCH_TILE_SIZE;
        if (tile_left < right && tile_left + TILEFINCH_TILE_SIZE > left
            && tile_top < bottom && tile_top + TILEFINCH_TILE_SIZE > top) {
            tile->valid = false;
        }
    }
    cache->invalidations++;
}

static bool tile_cache_sync_image_pixels(TileCache *cache, int left, int top,
                                         int right, int bottom,
                                         bool document_images, bool arm_canvas)
{
    if (cache == NULL || cache->source_layout == NULL || cache->layout == NULL
        || cache->source_layout->count != cache->layout->count) return false;
    /* Fixed-image arrivals share canvas's same-geometry publication seam.
       The source image table may have moved: rebind the visual clone without
       staging a new display list or discarding unrelated raster/tile caches. */
    if (cache->owns_visual_layout) {
        for (size_t i = 0; i < cache->visual_layout.count; i++) {
            DrawCommand *command = &cache->visual_layout.commands[i];
            if (command->type == DRAW_IMAGE)
                command->image = cache->source_layout->commands[i].image;
            else if (command->type == DRAW_TEXT && (command->radius & LAYOUT_TEXT_IMAGE_ALT) != 0) {
                command->opacity_scale = cache->source_layout->commands[i].opacity_scale;
                command->radius = cache->source_layout->commands[i].radius;
            }
        }
    }
    int visual_left = viewport_css_to_device(
        &cache->source_layout->viewport, left);
    int visual_top = viewport_css_to_device(
        &cache->source_layout->viewport, top);
    int visual_right = viewport_css_to_device(
        &cache->source_layout->viewport, right);
    int visual_bottom = viewport_css_to_device(
        &cache->source_layout->viewport, bottom);
    if (visual_right < INT_MAX) visual_right++;
    if (visual_bottom < INT_MAX) visual_bottom++;
    /* Overflow geometry and ordinary fixed overlays depend on layout, not on
       mutable canvas pixels. A backdrop-filter is the exception because its
       retained pixels sample the page underneath. */
    bool retained_overlay_samples_canvas =
        render_layout_has_css_backdrop_filter(cache->layout);
    for (size_t range = 0;
         !retained_overlay_samples_canvas
             && range < cache->layout->fixed_count;
         range++) {
        const FixedRange *fixed = &cache->layout->fixed_ranges[range];
        size_t end = fixed->command_end < cache->layout->count
            ? fixed->command_end : cache->layout->count;
        for (size_t i = fixed->command_start; i < end; i++) {
            const DrawCommand *command = &cache->layout->commands[i];
            /* Same-geometry publication also admits newly decoded fixed
               document images. Their raster must not retain the placeholder. */
            if (command->type == DRAW_IMAGE
                && intersects(command, visual_left, visual_top,
                              visual_right, visual_bottom)
                && (document_images
                    || (command->image != NULL && command->image->is_canvas))) {
                retained_overlay_samples_canvas = true;
                break;
            }
        }
    }
    if (retained_overlay_samples_canvas) {
        cache->fixed_ready = false;
        cache->fixed_backdrop = false;
        cache->fixed_backdrop_masked = false;
    }
    render_sticky_cache_clear(cache);
    tile_cache_invalidate_rect(
        cache, visual_left, visual_top, visual_right, visual_bottom);
    if (arm_canvas) cache->canvas_paint_pending = true;
    if (document_images && cache->canvas_overlay_ready)
        render_canvas_overlay_cache_clear(cache);
    return true;
}

bool tile_cache_sync_canvas_paint(TileCache *cache, int left, int top,
                                  int right, int bottom)
{
    return tile_cache_sync_image_pixels(cache, left, top, right, bottom, false, true);
}

bool tile_cache_sync_canvas_pixels(TileCache *cache, int left, int top,
                                   int right, int bottom)
{
    return tile_cache_sync_image_pixels(cache, left, top, right, bottom, false, false);
}

bool tile_cache_sync_document_image_paint(TileCache *cache, int left, int top,
                                          int right, int bottom)
{
    return tile_cache_sync_image_pixels(cache, left, top, right, bottom, true, true);
}

void tile_cache_invalidate_image_identity(TileCache *cache,
                                          const void *identity)
{
    if (cache == NULL || identity == NULL) return;
    if (cache->held_image.identity == identity)
        (void) held_image_release(cache);
    for (size_t i = 0; i < TILEFINCH_IMAGE_CACHE_ENTRIES; i++) {
        if (cache->decoded_images[i].valid
            && cache->decoded_images[i].identity == identity) {
            decoded_image_evict(cache, i);
        }
        if (cache->scaled_images[i].valid
            && cache->scaled_images[i].identity == identity) {
            scaled_image_evict(cache, i);
        }
    }
}

static void tile_cache_clear_layout_transients(TileCache *cache, bool retain_images,
                                               bool retain_fixed)
{
    (void) held_image_release(cache);
    /* Its polygon went with the layout; another may get the address. */
    budget_free(cache->budget, cache->mask_layer);
    cache->mask_layer = NULL;
    for (size_t i = 0; i < TILEFINCH_IMAGE_CACHE_ENTRIES; i++) {
        if (!retain_images || cache->scaled_images[i].serial == 0)
            scaled_image_evict(cache, i);
        if (!retain_images || cache->decoded_images[i].serial == 0)
            decoded_image_evict(cache, i);
    }
    budget_free(cache->budget, cache->gradient_cache);
    cache->gradient_cache = NULL;
    render_sticky_cache_clear(cache);
    if (retain_fixed) return;
    budget_free(cache->budget, cache->fixed_alpha);
    budget_free(cache->budget, cache->fixed_pixels);
    budget_free(cache->budget, cache->fixed_row_last);
    budget_free(cache->budget, cache->fixed_row_first);
    cache->fixed_alpha = NULL;
    cache->fixed_pixels = NULL;
    cache->fixed_row_first = NULL;
    cache->fixed_row_last = NULL;
    cache->fixed_ready = false;
    cache->fixed_backdrop = false;
    cache->fixed_backdrop_masked = false;
    cache->fixed_cache_bytes = 0;
}

size_t tile_cache_reclaim_optional(TileCache *cache)
{
    if (cache == NULL || cache->budget == NULL) return 0;
    size_t before = budget_remaining(cache->budget);
    /*
     * Idle prefetch is speculative.  Frame work is deliberately retained:
     * input is only offered after a published frame, and a caller which has
     * explicitly begun a foreground frame remains responsible for cancelling
     * it through the normal cancellation API.
     */
    tile_cache_cancel_idle_work(cache);
    tile_cache_clear_layout_transients(cache, false, false);
    render_canvas_overlay_cache_clear(cache);
    render_glyph_cache_clear(cache, true);
    cache->prefetch_done = false;
    /* Paint-ahead slots are the first tiles to go; the base screen stays. */
    for (size_t i = RENDER_TILE_BASE_CAPACITY;
         cache->tiles != NULL && i < cache->tile_capacity; i++) {
        if (cache->tiles[i] == NULL) continue;
        budget_free(cache->budget, cache->tiles[i]);
        cache->tiles[i] = NULL;
        cache->tiles_allocated--;
    }
    render_overflow_cache_destroy(cache);
    render_overlay_index_release(cache);
    cache->overflow_cache_disabled = false;
    size_t after = budget_remaining(cache->budget);
    return after > before ? after - before : 0;
}

bool tile_cache_stage_layout(TileCache *cache,
                                    const LayoutDocument *layout,
                                    LayoutDocument *visual)
{
    if (cache == NULL || layout == NULL || visual == NULL) return false;
    memset(visual, 0, sizeof(*visual));
    if (viewport_context_is_scaled(&layout->viewport)) {
        if (!layout_clone_visual(visual, layout)) return false;
    }
    return true;
}

void tile_cache_commit_layout(TileCache *cache,
                                     const LayoutDocument *layout,
                                     LayoutDocument *visual, bool retain_fixed)
{
    retain_fixed = retain_fixed
        && cache->fixed_font_generation == font_generation()
        && render_fixed_cache_image_witness(cache, layout, false);
    tile_cache_cancel_idle_work(cache);
    const FontSet *old_fonts = cache->source_layout != NULL
                               ? cache->source_layout->fonts : NULL;
    render_overflow_cache_destroy(cache);
    render_overlay_index_release(cache);
    cache->overflow_cache_disabled = false;
    tile_cache_cancel_frame_work(cache);
    cache->last_frame_scroll_valid = false;
    tile_cache_release_visual_layout(cache);
    cache->source_layout = layout;
    cache->scroll_synced_layout = NULL;
    cache->overflow_scroll_layout = NULL;
    cache->canvas_scan_layout = NULL;
    if (visual->budget != NULL) {
        cache->visual_layout = *visual;
        memset(visual, 0, sizeof(*visual));
        cache->layout = &cache->visual_layout;
        cache->owns_visual_layout = true;
    } else {
        cache->layout = layout;
        cache->owns_visual_layout = false;
    }
    tile_cache_clear_layout_transients(cache, true, retain_fixed);
    if (retain_fixed && cache->fixed_ready) {
        /* Rebuild the new display list's optional clip accelerator now.
           Its fresh-cache path normally retires fixed pixels; this caller
           supplied an exact fixed-context proof. Accelerator refusal uses
           the same exact clip scan and must not retire these valid pixels. */
        tile_cache_sync_visual_scroll(cache);
        (void) render_overflow_cache_prepare(cache);
        cache->fixed_ready = true;
    }
    /* Face lifetime serials reject address reuse without discarding unchanged
       glyphs. Entries own their raster, not the retired font or image body. */
    if (old_fonts != layout->fonts) {
        render_glyph_cache_clear(cache, true);
    }
}

bool tile_cache_replace_layout(TileCache *cache,
                               const LayoutDocument *layout)
{
    if (cache == NULL || layout == NULL) return false;
    LayoutDocument visual = {0};
    if (!tile_cache_stage_layout(cache, layout, &visual)) {
        return false;
    }
    tile_cache_commit_layout(cache, layout, &visual, false);
    render_canvas_overlay_cache_clear(cache);
    for (size_t i = 0; i < cache->tile_capacity; i++) {
        if (cache->tiles[i] != NULL) cache->tiles[i]->valid = false;
    }
    cache->prefetch_done = false;
    cache->invalidations++;
    return true;
}


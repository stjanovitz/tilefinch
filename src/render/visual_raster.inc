/* Only immutable shared bodies have a lifetime identity. Raw buffers keep
   their existing within-layout cache, but are evicted at replacement. */
static uint64_t image_cache_serial(const TileCache *cache,
                                   const ImageResource *image)
{
    const BrowserSharedBody *body = image->pixels != NULL
        ? image->pixel_body : image->encoded_body;
    return !image->is_canvas && body != NULL && body->budget == cache->budget
        ? body->serial : 0;
}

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

/* Frees the held decode unless a command paints from it; returns the bytes
   the Budget got back. Every paint decision that could decode, or that
   reads how much Budget is free, calls this first, so the pass decides
   exactly as one that never held a decode. */
static size_t held_image_release(TileCache *cache)
{
    HeldImageDecode *held = &cache->held_image;
    if (!held->valid || held->borrowed) return 0;
    size_t before = cache->budget->current;
    image_resource_free_decoded(cache->budget, held->pixels);
    memset(held, 0, sizeof(*held));
    return before - cache->budget->current;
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

/* A command has finished painting `pixels`: its temporary decode is freed
   and the held decode may be released again. */
static void image_command_done(TileCache *cache, const unsigned char *pixels,
                               unsigned char *temporary)
{
    image_resource_free_decoded(cache->budget, temporary);
    if (cache->held_image.valid && pixels == cache->held_image.pixels)
        cache->held_image.borrowed = false;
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
                uint16_t *packed = budget_malloc(
                    cache->budget, pixel_count * sizeof(uint16_t));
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

static ScaleStepper image_linear_stepper(int position, int source, int target);
static void image_linear_pixel(const unsigned char *pixels, int width,
    int height, int fx, int fy, unsigned char output[4]);

static uint32_t image_pixel_color(const ImageResource *image,
                                 const unsigned char *pixel)
{
    if (image->canvas_premultiplied && pixel[3] != 255u && pixel[3] != 0u)
        return (tilefinch_unpremultiply_u8(pixel[0], pixel[3]) << 16)
            | (tilefinch_unpremultiply_u8(pixel[1], pixel[3]) << 8)
            | tilefinch_unpremultiply_u8(pixel[2], pixel[3]);
    return ((uint32_t) pixel[0] << 16) | ((uint32_t) pixel[1] << 8) | pixel[2];
}

static const unsigned char *image_pixels_for_command(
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
    int scaled_width = command->width;
    int scaled_height = command->height;
    /* Mutable canvas pixels are replaced every animation frame. Building a
       second, destination-sized RGBA copy makes a viewport canvas pay for a
       full scale allocation and copy immediately before the tile rasterizer
       samples it once and invalidates it. The normal span stepper already
       scales directly from the source surface, so keep immutable network
       images on the reusable cache path and make canvases single-pass. */
    bool wants_scaled = !image->is_canvas
        && command->image_fit == LAYOUT_IMAGE_FIT_STRETCH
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
        && draw_command_rotation_quadrants(command) == 0
        && draw_command_image_clip_radius(command) == 0;
    if (command->image_fit == LAYOUT_IMAGE_FIT_COVER && encoded_raster
        && command->width > 0 && command->height > 0
        && (size_t) command->width
               <= SIZE_MAX / (size_t) image->height
        && (size_t) command->height
               <= SIZE_MAX / (size_t) image->width) {
        size_t width_scale = (size_t) command->width
                             * (size_t) image->height;
        size_t height_scale = (size_t) command->height
                              * (size_t) image->width;
        if (width_scale >= height_scale) {
            size_t product = (size_t) image->height
                             * (size_t) command->width;
            scaled_width = command->width;
            scaled_height = (int) (product / (size_t) image->width
                + (product % (size_t) image->width != 0));
        } else {
            size_t product = (size_t) image->width
                             * (size_t) command->height;
            scaled_width = (int) (product / (size_t) image->height
                + (product % (size_t) image->height != 0));
            scaled_height = command->height;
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
        && draw_command_rotation_quadrants(command) == 0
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
                        if (linear) image_linear_pixel(source,image->width,image->height,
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

typedef struct {
    const StyleGradient *ramp;
    const RenderGradientCacheEntry *setup;
    DrawCommand local;
} ImageMaskGradient;

static void image_mask_gradient_prepare(TileCache *cache,
    const DrawCommand *command, ImageMaskGradient *paint,
    RenderGradientCacheEntry *fallback);
static uint32_t image_mask_gradient_argb(const DrawCommand *command,
    const ImageMaskGradient *paint, int x, int y);

/* A conservative interior: rounded coverage is exactly four here. Keep
   antialiased corners on the original pixel path, including asymmetric radii. */
static void raster_rounded_interior(const DrawCommand *command,
    const int radii[4], int y, int *start, int *end)
{
    int left_inset = 0, right_inset = 0;
    int64_t top = command->y, bottom = top + command->height;
    if ((int64_t) y < top + radii[0]) left_inset = radii[0];
    if ((int64_t) y >= bottom - radii[3] && radii[3] > left_inset)
        left_inset = radii[3];
    if ((int64_t) y < top + radii[1]) right_inset = radii[1];
    if ((int64_t) y >= bottom - radii[2] && radii[2] > right_inset)
        right_inset = radii[2];
    int64_t left = (int64_t) command->x + left_inset;
    int64_t right = (int64_t) command->x + command->width - right_inset;
    int old_start = *start, old_end = *end;
    if (left > *start) *start = left < old_end ? (int) left : old_end;
    if (right < *end) *end = right > old_start ? (int) right : old_start;
}

/* Destination-sized decoded rows need neither scaling nor general color
   resolution. Do not assume opacity from the format: transparent samples
   still use precisely the existing compositing arithmetic. */
static __attribute__((noinline)) void rasterize_image_row(
    RasterTarget *target, size_t index, const unsigned char *pixel, int count)
{
    for (int at = 0; at < count; at++, index++, pixel += 4) {
        if (pixel[3] == 255u) {
            target->pixels[index] = tilefinch_rgb565_pack_u8(
                pixel[0], pixel[1], pixel[2]);
            if (target->alpha != NULL) target->alpha[index] = 255u;
        } else if (pixel[3] != 0u) {
            blend_at_index(target, index, ((uint32_t) pixel[0] << 16)
                | ((uint32_t) pixel[1] << 8) | pixel[2], pixel[3]);
        }
    }
}

static int raster_extent_to_int(int64_t value);

/* Pixel-center mapping, stepped without a division in the pixel loop. */
static ScaleStepper image_linear_stepper(int position, int source, int target)
{
    ScaleStepper step = scale_stepper(position * 2 + 1, source * 128, target);
    step.value -= 128;
    step.quotient = source * 256 / target;
    step.remainder = source * 256 % target;
    return step;
}

static __attribute__((noinline)) void image_linear_pixel(
    const unsigned char *pixels, int width, int height, int fx, int fy,
    unsigned char output[4])
{
    if (fx < 0) fx = 0;
    if (fy < 0) fy = 0;
    int x = fx / 256, y = fy / 256;
    if (x >= width) x = width - 1;
    if (y >= height) y = height - 1;
    unsigned dx = (unsigned) fx & 255u, dy = (unsigned) fy & 255u;
    const unsigned char *p[4];
    p[0] = pixels + ((size_t) y * width + x) * 4u;
    p[1] = p[0] + (x + 1 < width ? 4 : 0);
    p[2] = p[0] + (y + 1 < height ? (size_t) width * 4u : 0u);
    p[3] = p[2] + (x + 1 < width ? 4 : 0);
    unsigned weights[4] = {(256u-dx)*(256u-dy), dx*(256u-dy),
                           (256u-dx)*dy, dx*dy};
    unsigned alpha = 0;
    for (unsigned i = 0; i < 4; i++) alpha += weights[i] * p[i][3];
    output[3] = (unsigned char) ((alpha + 32768u) >> 16);
    bool opaque = alpha == 255u * 65536u;
    for (unsigned c = 0; c < 3; c++) {
        unsigned sum = 0;
        for (unsigned i = 0; i < 4; i++)
            sum += weights[i] * p[i][c] * (opaque ? 1u : p[i][3]);
        output[c] = (unsigned char) (opaque ? (sum + 32768u) >> 16
            : alpha != 0 ? (sum + alpha / 2u) / alpha : 0u);
    }
}

static void rasterize_image_pixels(TileCache *cache, RasterTarget *target,
    const DrawCommand *command, const ImageMaskGradient *mask_gradient)
{
    const ImageResource *image = command->image;
    if (!image_resource_available(image) || image->width <= 0
        || image->height <= 0 || command->width <= 0 || command->height <= 0) {
        return;
    }
    int pixel_width = 0, pixel_height = 0;
    unsigned char *temporary_decoded = NULL;
    bool grayscale = false;
    bool rgb565 = false;
    const unsigned char *pixels = image_pixels_for_command(
        cache, image, command, &pixel_width, &pixel_height,
        &temporary_decoded, &grayscale, &rgb565);
    if (pixels == NULL) {
        image_command_done(cache, pixels, temporary_decoded);
        return;
    }
    if (grayscale) {
        /* The compact decoder only publishes exact command-sized, opaque
           grayscale samples. Ancestor clipping, filters and blend modes
           still pass through the ordinary target/span and blend helpers. */
        int x0, y0, x1, y1;
        raster_command_bounds(target, command, &x0, &y0, &x1, &y1);
        unsigned alpha = 255u * command->opacity_scale / 256u;
        for (int y = y0; y < y1; y++) {
            int left = 0, end = 0;
            size_t index = 0;
            bool rounded = false;
            if (!raster_target_span(target, y, x0, x1, &left, &end, &index,
                                    &rounded))
                continue;
            const unsigned char *row = pixels
                + (size_t) (y - command->y) * pixel_width;
            for (int x = left; x < end; x++, index++) {
                uint32_t value = row[x - command->x];
                blend_at_index(target, index, value * UINT32_C(0x010101),
                               alpha);
            }
        }
        image_command_done(cache, pixels, temporary_decoded);
        return;
    }
    int image_clip_radius = draw_command_image_clip_radius(command);
    bool image_has_clip_radius =
        style_border_radius_maximum(image_clip_radius) > 0;
    int image_clip_radii[4] = {0, 0, 0, 0};
    if (image_has_clip_radius) {
        style_border_radius_resolve_corners(
            image_clip_radius, command->width, command->height,
            image_clip_radii);
    }
    unsigned rotation = draw_command_rotation_quadrants(command);
    if (rotation != 0 && command->image_fit == LAYOUT_IMAGE_FIT_STRETCH) {
        /* Rotated stretch is the one image span this function clamps for
           itself; rasterize_command() has run intersects() before calling. */
        int x0, y0, x1, y1;
        raster_command_bounds(target, command, &x0, &y0, &x1, &y1);
        int source_box_width = (rotation & 1u) != 0
            ? command->height : command->width;
        int source_box_height = (rotation & 1u) != 0
            ? command->width : command->height;
        for (int y = y0; y < y1; y++) {
            int destination_y = y - command->y;
            int span_x0 = 0, span_x1 = 0;
            size_t index = 0;
            bool rounded = false;
            if (!raster_target_span(target, y, x0, x1, &span_x0,
                                    &span_x1, &index, &rounded)) continue;
            ScaleStepper horizontal = scale_stepper(
                span_x0 - command->x,
                rotation == 2u ? pixel_width : pixel_height,
                command->width);
            int fixed_source_x = rotation == 1u
                ? tilefinch_mul_div_int(
                      destination_y, pixel_width, source_box_width)
                : (rotation == 3u
                   ? pixel_width - 1 - tilefinch_mul_div_int(
                         destination_y, pixel_width, source_box_width)
                   : 0);
            int fixed_source_y = rotation == 1u || rotation == 3u
                ? 0
                : pixel_height - 1 - tilefinch_mul_div_int(
                         destination_y, pixel_height, source_box_height);
            for (int x = span_x0; x < span_x1; x++, index++) {
                int source_x = fixed_source_x;
                int source_y = fixed_source_y;
                if (rotation == 1u) {
                    source_y = pixel_height - 1 - horizontal.value;
                } else if (rotation == 2u) {
                    source_x = pixel_width - 1 - horizontal.value;
                } else {
                    source_y = horizontal.value;
                }
                if (source_x < 0) source_x = 0;
                if (source_y < 0) source_y = 0;
                if (source_x >= pixel_width) source_x = pixel_width - 1;
                if (source_y >= pixel_height) source_y = pixel_height - 1;
                const unsigned char *pixel = pixels
                    + ((size_t) source_y * (size_t) pixel_width
                       + (size_t) source_x) * 4u;
                uint32_t color = image->is_mask
                    ? command->color
                    : image_pixel_color(image, pixel);
                unsigned alpha = (unsigned) pixel[3]
                    * command->opacity_scale / 256u;
                if (mask_gradient != NULL && mask_gradient->setup != NULL) {
                    uint32_t argb = image_mask_gradient_argb(
                        command, mask_gradient, x, y);
                    color = argb & UINT32_C(0xffffff);
                    alpha = alpha * (argb >> 24) / 255u;
                }
                if (image_has_clip_radius) {
                    unsigned coverage = rounded_rect_coverage_quarters(
                        x, y, command->x, command->y,
                        command->width, command->height, image_clip_radii);
                    alpha = (alpha * coverage + 2u) / 4u;
                }
                if (alpha != 0) blend_at_index(target, index, color, alpha);
                scale_stepper_advance(&horizontal);
            }
        }
        image_command_done(cache, pixels, temporary_decoded);
        return;
    }
    int draw_x = command->x, draw_y = command->y;
    int draw_width = command->width, draw_height = command->height;
    int source_x_offset = 0, source_y_offset = 0;
    int source_width = pixel_width, source_height = pixel_height;
    uint16_t encoded_x = (uint16_t) draw_command_image_offset_x(command);
    uint16_t encoded_y = (uint16_t) draw_command_image_offset_y(command);
    int position_x = style_object_position_percent(encoded_x);
    int position_y = style_object_position_percent(encoded_y);
    int position_offset_x = style_object_position_offset(encoded_x);
    int position_offset_y = style_object_position_offset(encoded_y);
    bool scale_down = command->image_fit == LAYOUT_IMAGE_FIT_SCALE_DOWN;
    bool use_contain = command->image_fit == LAYOUT_IMAGE_FIT_CONTAIN
        || (scale_down
            && (pixel_width > command->width
                || pixel_height > command->height));
    if (use_contain) {
        if ((int64_t) pixel_width * command->height
            > (int64_t) pixel_height * command->width) {
            draw_height = tilefinch_mul_div_int(
                command->width, pixel_height, pixel_width);
            if (draw_height < 1) draw_height = 1;
            draw_y = render_saturating_add_int(
                draw_y, render_saturating_add_int(
                    tilefinch_mul_div_int(
                        command->height - draw_height, position_y, 100),
                    position_offset_y));
        } else {
            draw_width = tilefinch_mul_div_int(
                command->height, pixel_width, pixel_height);
            if (draw_width < 1) draw_width = 1;
            draw_x = render_saturating_add_int(
                draw_x, render_saturating_add_int(
                    tilefinch_mul_div_int(
                        command->width - draw_width, position_x, 100),
                    position_offset_x));
        }
    } else if (command->image_fit == LAYOUT_IMAGE_FIT_COVER) {
        if ((int64_t) pixel_width * command->height
            > (int64_t) pixel_height * command->width) {
            source_width = tilefinch_mul_div_int(
                pixel_height, command->width, command->height);
            if (source_width < 1) source_width = 1;
            source_x_offset = render_saturating_subtract_int(
                tilefinch_mul_div_int(
                    pixel_width - source_width, position_x, 100),
                position_offset_x);
        } else {
            source_height = tilefinch_mul_div_int(
                pixel_width, command->height, command->width);
            if (source_height < 1) source_height = 1;
            source_y_offset = render_saturating_subtract_int(
                tilefinch_mul_div_int(
                    pixel_height - source_height, position_y, 100),
                position_offset_y);
        }
    } else if (command->image_fit == LAYOUT_IMAGE_FIT_NONE || scale_down) {
        draw_width = pixel_width;
        draw_height = pixel_height;
        draw_x = render_saturating_add_int(
            draw_x, render_saturating_add_int(
                tilefinch_mul_div_int(
                    command->width - draw_width, position_x, 100),
                position_offset_x));
        draw_y = render_saturating_add_int(
            draw_y, render_saturating_add_int(
                tilefinch_mul_div_int(
                    command->height - draw_height, position_y, 100),
                position_offset_y));
    }
    int x0 = draw_x > target->left ? draw_x : target->left;
    int y0 = draw_y > target->top ? draw_y : target->top;
    int64_t draw_right = (int64_t) draw_x + draw_width;
    int64_t draw_bottom = (int64_t) draw_y + draw_height;
    int x1 = draw_right < target->right ? (int) draw_right : target->right;
    int y1 = draw_bottom < target->bottom ? (int) draw_bottom
                                          : target->bottom;
    if (command->image_fit >= LAYOUT_IMAGE_FIT_SPRITE
        && command->image_fit <= LAYOUT_IMAGE_FIT_SPRITE_TILE_XY) {
        bool tile_x = command->image_fit == LAYOUT_IMAGE_FIT_SPRITE_TILE_X
                      || command->image_fit
                         == LAYOUT_IMAGE_FIT_SPRITE_TILE_XY;
        bool tile_y = command->image_fit == LAYOUT_IMAGE_FIT_SPRITE_TILE_Y
                      || command->image_fit
                         == LAYOUT_IMAGE_FIT_SPRITE_TILE_XY;
        /* Sprite crop: sample at the authored background-size (or at the
           natural size when it was omitted); pixels outside a non-repeating
           sheet stay transparent. */
        int offset_x = draw_command_image_offset_x(command);
        int offset_y = draw_command_image_offset_y(command);
        /* Offsets address the image's natural (CSS) pixel grid; the decoded
           copy may have been budget-downsampled, so map through the source
           dimensions.  Under viewport visual scaling the command box is in
           device pixels while the crop is in CSS pixels, so device deltas
           convert back through the scale first. */
        int natural_width = image->source_width > 0 ? image->source_width
                                                    : pixel_width;
        int natural_height = image->source_height > 0 ? image->source_height
                                                      : pixel_height;
        int rendered_width = draw_command_image_sprite_width(command);
        int rendered_height = draw_command_image_sprite_height(command);
        if (rendered_width <= 0) rendered_width = natural_width;
        if (rendered_height <= 0) rendered_height = natural_height;
        const ViewportContext *sprite_viewport =
            &cache->source_layout->viewport;
        int scale_numerator = sprite_viewport->scale_numerator > 0
                              ? sprite_viewport->scale_numerator : 1;
        int scale_denominator = sprite_viewport->scale_denominator > 0
                                ? sprite_viewport->scale_denominator : 1;
        /* The device-to-natural mapping is floor(k * denominator /
           numerator) over a contiguous k, which is exactly what ScaleStepper
           walks with one add per step; the non-tiled blit below already uses
           it.  Both k origins are non-negative because x0/y0 are clamped to
           draw_x/draw_y.  The tile reduction follows the same walk by
           compare-and-subtract, and the natural-to-decoded mapping collapses
           to the identity whenever the decoded copy was not downsampled,
           which is the ordinary background-image case.  What is left is two
           64-bit divisions per row instead of two per pixel. */
        ScaleStepper natural_y_step = scale_stepper(
            y0 - draw_y, scale_denominator, scale_numerator);
        int tiled_y = 0, previous_natural_y = 0;
        bool tiled_y_valid = false;
        for (int y = y0; y < y1;
             y++, scale_stepper_advance(&natural_y_step)) {
            int natural_y = natural_y_step.value - offset_y;
            if (tile_y && rendered_height > 0) {
                if (!tiled_y_valid) {
                    tiled_y = natural_y % rendered_height;
                    if (tiled_y < 0) tiled_y += rendered_height;
                    tiled_y_valid = true;
                } else {
                    tiled_y = sprite_tile_wrap(
                        tiled_y, natural_y - previous_natural_y,
                        rendered_height);
                }
                previous_natural_y = natural_y;
                natural_y = tiled_y;
            }
            if (natural_y < 0 || natural_y >= rendered_height) continue;
            int source_y = pixel_height == rendered_height
                ? natural_y
                : tilefinch_mul_div_int(
                      natural_y, pixel_height, rendered_height);
            if (source_y >= pixel_height) source_y = pixel_height - 1;
            int span_x0 = 0, span_x1 = 0;
            size_t index = 0;
            bool rounded = false;
            if (!raster_target_span(target, y, x0, x1, &span_x0, &span_x1,
                                    &index, &rounded)) continue;
            int unclipped_x0 = span_x0;
            if (style_border_radius_maximum(image_clip_radius) > 0
                && !rounded_rect_clip_row_span(
                    command->x, command->y,
                    command->width, command->height, image_clip_radius,
                    y, &span_x0, &span_x1)) continue;
            index += (size_t) (span_x0 - unclipped_x0);
            ScaleStepper natural_x_step = scale_stepper(
                span_x0 - draw_x, scale_denominator, scale_numerator);
            int tiled_x = 0, previous_natural_x = 0;
            bool tiled_x_valid = false;
            for (int x = span_x0; x < span_x1;
                 x++, index++, scale_stepper_advance(&natural_x_step)) {
                int natural_x = natural_x_step.value - offset_x;
                if (tile_x && rendered_width > 0) {
                    if (!tiled_x_valid) {
                        tiled_x = natural_x % rendered_width;
                        if (tiled_x < 0) tiled_x += rendered_width;
                        tiled_x_valid = true;
                    } else {
                        tiled_x = sprite_tile_wrap(
                            tiled_x, natural_x - previous_natural_x,
                            rendered_width);
                    }
                    previous_natural_x = natural_x;
                    natural_x = tiled_x;
                }
                if (natural_x < 0 || natural_x >= rendered_width) continue;
                int source_x = pixel_width == rendered_width
                    ? natural_x
                    : tilefinch_mul_div_int(
                          natural_x, pixel_width, rendered_width);
                if (source_x >= pixel_width) source_x = pixel_width - 1;
                const unsigned char *pixel = pixels
                    + ((size_t) source_y * (size_t) pixel_width
                       + (size_t) source_x) * 4u;
                uint32_t color = image->is_mask
                                 ? command->color
                                 : image_pixel_color(image, pixel);
                unsigned alpha = (unsigned) pixel[3]
                    * command->opacity_scale / 256u;
                if (mask_gradient != NULL && mask_gradient->setup != NULL) {
                    uint32_t argb = image_mask_gradient_argb(
                        command, mask_gradient, x, y);
                    color = argb & UINT32_C(0xffffff);
                    alpha = alpha * (argb >> 24) / 255u;
                }
                if (image_has_clip_radius) {
                    unsigned coverage = rounded_rect_coverage_quarters(
                        x, y, command->x, command->y,
                        command->width, command->height, image_clip_radii);
                    alpha = (alpha * coverage + 2u) / 4u;
                }
                if (alpha == 0) continue;
                blend_at_index(target, index, color, alpha);
            }
        }
        image_command_done(cache, pixels, temporary_decoded);
        return;
    }
    ScaleStepper source_y_step = scale_stepper(y0 - draw_y, source_height,
                                                draw_height);
    /* Smooth enlarged ordinary photos, not sprite coordinates, masks or
       author canvas pixels. No extra retained surface or paint allocation. */
    bool linear = !rgb565 && !image->is_background && !image->is_mask && !image->is_canvas
        && (source_width < draw_width || source_height < draw_height)
        && source_width <= INT_MAX / 256 && source_height <= INT_MAX / 256
        && draw_width <= INT_MAX / 2 && draw_height <= INT_MAX / 2;
    ScaleStepper linear_y = {0};
    if (linear) linear_y = image_linear_stepper(y0 - draw_y, source_height, draw_height);
    bool row_spans = !linear && source_width == draw_width && !image->is_mask
        && !image->canvas_premultiplied
        && command->opacity_scale == 256u && mask_gradient == NULL
        && target->filter_code == STYLE_FILTER_NONE && !target->forced_dark
        && target->blend_mode == LAYOUT_MIX_BLEND_NORMAL;
#ifdef TILEFINCH_TEST_FAULTS
    row_spans = row_spans && !tilefinch_test_faults()->raster_span_reference;
#endif
    for (int y = y0; y < y1; y++) {
        int source_y = render_saturating_add_int(
            source_y_offset, source_y_step.value);
        if (source_y < 0) source_y = 0;
        if (source_y >= pixel_height) source_y = pixel_height - 1;
        int span_x0 = 0, span_x1 = 0;
        size_t index = 0;
        bool rounded = false;
        if (!raster_target_span(target, y, x0, x1, &span_x0,
                                &span_x1, &index, &rounded)) {
            scale_stepper_advance(&source_y_step);
            if (linear) scale_stepper_advance(&linear_y);
            continue;
        }
        int unclipped_x0 = span_x0;
        if (style_border_radius_maximum(image_clip_radius) > 0
            && !rounded_rect_clip_row_span(
                command->x, command->y,
                command->width, command->height, image_clip_radius,
                y, &span_x0, &span_x1)) {
            scale_stepper_advance(&source_y_step);
            if (linear) scale_stepper_advance(&linear_y);
            continue;
        }
        index += (size_t) (span_x0 - unclipped_x0);
        ScaleStepper source_x_step = scale_stepper(
            span_x0 - draw_x, source_width, draw_width);
        ScaleStepper linear_x = {0};
        if (linear) linear_x = image_linear_stepper(span_x0 - draw_x, source_width, draw_width);
        int interior_start = span_x0, interior_end = span_x1;
        if (image_has_clip_radius)
            raster_rounded_interior(command, image_clip_radii, y,
                                    &interior_start, &interior_end);
        int64_t source_start = (int64_t) source_x_offset
            + interior_start - draw_x;
        if (!row_spans || rounded || source_start < 0
            || source_start > pixel_width
            || interior_end - interior_start > pixel_width - source_start)
            interior_start = interior_end = span_x1;
        for (int x = span_x0; x < span_x1; x++, index++) {
            if (x == interior_start && interior_end > x) {
                int count = interior_end - x;
                if (rgb565) {
                    const uint16_t *src16 = (const uint16_t *) pixels
                        + (size_t) source_y * (size_t) pixel_width
                        + (size_t) source_start;
                    memcpy(target->pixels + index, src16,
                           (size_t) count * sizeof(uint16_t));
                    if (target->alpha != NULL) {
                        memset(target->alpha + index, 255, (size_t) count);
                    }
                } else {
                    rasterize_image_row(target, index, pixels
                        + ((size_t) source_y * (size_t) pixel_width
                           + (size_t) source_start) * 4u, count);
                }
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
                cache->image_span_pixels += (unsigned) count;
#endif
                x += count - 1;
                index += (size_t) count - 1u;
                source_x_step.value += count;
                continue;
            }
            int source_x = render_saturating_add_int(
                source_x_offset, source_x_step.value);
            if (source_x < 0) source_x = 0;
            if (source_x >= pixel_width) source_x = pixel_width - 1;
            uint32_t color = 0;
            unsigned alpha = 0;
            if (rgb565) {
                uint16_t px = ((const uint16_t *) pixels)
                    [(size_t) source_y * (size_t) pixel_width
                     + (size_t) source_x];
                color = ((uint32_t) tilefinch_rgb5_to_u8(
                             tilefinch_rgb565_red_code(px)) << 16)
                      | ((uint32_t) tilefinch_rgb6_to_u8(
                             tilefinch_rgb565_green_code(px)) << 8)
                      | (uint32_t) tilefinch_rgb5_to_u8(
                             tilefinch_rgb565_blue_code(px));
                alpha = 255u * command->opacity_scale / 256u;
            } else {
                const unsigned char *pixel = pixels
                    + ((size_t) source_y * (size_t) pixel_width
                       + (size_t) source_x) * 4u;
                unsigned char interpolated[4];
                if (linear) {
                    image_linear_pixel(pixels, pixel_width, pixel_height,
                        raster_extent_to_int((int64_t) linear_x.value
                            + (int64_t) source_x_offset * 256),
                        raster_extent_to_int((int64_t) linear_y.value
                            + (int64_t) source_y_offset * 256), interpolated);
                    pixel = interpolated;
                    scale_stepper_advance(&linear_x);
                }
                color = image->is_mask
                        ? command->color
                        : image_pixel_color(image, pixel);
                alpha = (unsigned) pixel[3] * command->opacity_scale
                        / 256u;
            }
            if (mask_gradient != NULL && mask_gradient->setup != NULL) {
                uint32_t argb = image_mask_gradient_argb(
                    command, mask_gradient, x, y);
                color = argb & UINT32_C(0xffffff);
                alpha = alpha * (argb >> 24) / 255u;
            }
            if (image_has_clip_radius) {
                unsigned coverage = rounded_rect_coverage_quarters(
                    x, y, command->x, command->y,
                    command->width, command->height, image_clip_radii);
                alpha = (alpha * coverage + 2u) / 4u;
            }
            if (alpha != 0) blend_at_index(target, index, color, alpha);
            scale_stepper_advance(&source_x_step);
        }
        scale_stepper_advance(&source_y_step);
        if (linear) scale_stepper_advance(&linear_y);
    }
    image_command_done(cache, pixels, temporary_decoded);
}

/* Keep the allocation-refusal LUT fallback off ordinary image stacks. */
static __attribute__((noinline)) void rasterize_gradient_mask_image(
    TileCache *cache, RasterTarget *target, const DrawCommand *command)
{
    ImageMaskGradient gradient = {0};
    RenderGradientCacheEntry fallback;
    image_mask_gradient_prepare(cache, command, &gradient, &fallback);
    rasterize_image_pixels(cache, target, command, &gradient);
}

/* Inverse-map only the visible tile, sampling the canvas directly. Local
   offsets are Q10 and the rotation basis Q14, so u/v are Q24. */
static void rasterize_rotated_canvas(RasterTarget *target, const DrawCommand *cmd)
{
    const ImageResource *image = cmd->image;
    int w = draw_command_rotated_width(cmd), h = draw_command_rotated_height(cmd);
    if (!image || !image->is_canvas || !image->pixels || image->width <= 0
        || image->height <= 0 || !w || !h) return;
    int c = draw_command_rotated_cosine(cmd), s = draw_command_rotated_sine(cmd);
    unsigned q = draw_command_rotation_quadrants(cmd);
    int64_t sx = ((int64_t) image->width << 16) / w;
    int64_t sy = ((int64_t) image->height << 16) / h;
    int left, top, right, bottom;
    raster_command_bounds(target, cmd, &left, &top, &right, &bottom);
    for (int y = top; y < bottom; y++) {
        for (int x = left; x < right; x++) {
            int64_t dx = ((int64_t) x - cmd->x) * 1024 + 512;
            int64_t dy = ((int64_t) y - cmd->y) * 1024 + 512;
            int64_t rx = (q & 1u ? dy : dx), ry = (q & 1u ? dx : dy);
            if (q >= 2) rx = (int64_t) (q == 2 ? cmd->width : cmd->height) * 1024 - rx;
            if (q == 1 || q == 2)
                ry = (int64_t) (q == 1 ? cmd->width : cmd->height) * 1024 - ry;
            rx -= cmd->radius;
            ry -= cmd->scale;
            int64_t u = rx * c + ry * s, v = ry * c - rx * s;
            if (u < 0 || v < 0 || u >> 24 >= w || v >> 24 >= h) continue;
            unsigned char pixel[4];
            image_linear_pixel(image->pixels, image->width, image->height,
                (int) (((u >> 8) * sx) >> 24) - 128,
                (int) (((v >> 8) * sy) >> 24) - 128, pixel);
            size_t index;
            if (pixel[3] && raster_target_index(target, x, y, &index))
                blend_at_index(target, index, image_pixel_color(image, pixel),
                               pixel[3] * cmd->opacity_scale / 256u);
        }
    }
}

static void rasterize_image(TileCache *cache, RasterTarget *target,
                            const DrawCommand *command)
{
    if (command->image_fit == LAYOUT_IMAGE_FIT_ROTATED)
        rasterize_rotated_canvas(target, command);
    else if (draw_command_mask_gradient(command, NULL))
        rasterize_gradient_mask_image(cache, target, command);
    else rasterize_image_pixels(cache, target, command, NULL);
}

/* Interpolate two 0xAARRGGBB stops in sRGB.  The rest of this rasterizer
   blends in sRGB as well; introducing a second colour-space convention here
   while gamma-correct text blending is still deferred would make the two
   disagree. */
static uint32_t gradient_mix(uint32_t low, uint32_t high, unsigned fraction)
{
    uint32_t mixed = 0;
    for (unsigned shift = 0; shift <= 24; shift += 8) {
        unsigned a = (low >> shift) & 0xffu;
        unsigned b = (high >> shift) & 0xffu;
        unsigned value = a + ((int) (b - a) * (int) fraction + 127) / 255;
        mixed |= (value & 0xffu) << shift;
    }
    return mixed;
}

/* Axial `linear-gradient()` fill.  The ramp is expanded once per command
   into a 256-entry lookup table, then each span walks the gradient line in
   16.16 fixed point: one add per pixel, no per-pixel stop search, and every
   loop bounded by the already-clipped tile rectangle. */
static void gradient_build_lut(const StyleGradient *ramp, uint32_t lut[256])
{
    unsigned count = ramp->stop_count;
    if (count > STYLE_GRADIENT_STOP_LIMIT) count = STYLE_GRADIENT_STOP_LIMIT;
    for (unsigned i = 0; i < 256u; i++) {
        unsigned high = 0;
        while (high < count && ramp->stop_position[high] < i) high++;
        if (high == 0) {
            lut[i] = ramp->stop_argb[0];
        } else if (high >= count) {
            lut[i] = ramp->stop_argb[count - 1];
        } else {
            unsigned low_position = ramp->stop_position[high - 1];
            unsigned high_position = ramp->stop_position[high];
            unsigned span = high_position - low_position;
            unsigned fraction = span == 0 ? 0u
                : (i - low_position) * 255u / span;
            lut[i] = gradient_mix(ramp->stop_argb[high - 1],
                                  ramp->stop_argb[high], fraction);
        }
    }
}

static void gradient_build_geometry(RenderGradientCacheEntry *entry,
                                    const RenderGradientBox *command,
                                    const StyleGradient *ramp)
{
    if ((ramp->angle & STYLE_GRADIENT_RADIAL) != 0) {
        int width = command->width > 0 ? command->width : 1;
        int height = command->height > 0 ? command->height : 1;
        if ((ramp->angle & STYLE_GRADIENT_RADIAL_CIRCLE) != 0) {
            int large = width > height ? width : height;
            int small = width > height ? height : width;
            int extent = large + (small * 3) / 8;
            entry->step_x = entry->step_y =
                (65536 + extent / 2) / (extent > 0 ? extent : 1);
        } else {
            entry->step_x = (65536 + width / 2) / width;
            entry->step_y = (65536 + height / 2) / height;
        }
        entry->origin = 0;
        return;
    }
    float radians = (float) (ramp->angle & STYLE_GRADIENT_ANGLE_MASK)
                    * 0.017453292f;
    float direction_x = sinf(radians);
    float direction_y = -cosf(radians);
    float line = fabsf((float) command->width * direction_x)
                 + fabsf((float) command->height * direction_y);
    if (line < 1.0f) line = 1.0f;
    float center_x = (float) command->x + (float) command->width / 2.0f;
    float center_y = (float) command->y + (float) command->height / 2.0f;
    entry->step_x = (int32_t) (direction_x / line * 65536.0f);
    entry->step_y = (int32_t) (direction_y / line * 65536.0f);
    entry->origin = (int64_t) ((-center_x * direction_x
                                - center_y * direction_y)
                               / line * 65536.0f) + 32768;
}

static unsigned gradient_lut_index(const StyleGradient *ramp,
                                   int64_t position)
{
    int index = position <= 0 ? 0 : (position >= 65535 ? 255
                                  : (int) (position >> 8));
    if ((ramp->angle & STYLE_GRADIENT_REPEATING) != 0
        && ramp->stop_count >= 2) {
        int first = ramp->stop_position[0];
        int last = ramp->stop_position[ramp->stop_count - 1];
        int period = last - first;
        if (period > 0) {
            int offset = (index - first) % period;
            if (offset < 0) offset += period;
            index = first + offset;
        }
    }
    return (unsigned) index;
}

static int64_t gradient_radial_position(
    const RenderGradientCacheEntry *setup, const DrawCommand *command,
    const StyleGradient *ramp, int x, int y)
{
    int64_t center_x_twice = (int64_t) command->x * 2 + command->width;
    int64_t center_y_twice = (int64_t) command->y * 2 + command->height;
    int64_t dx = (int64_t) x * 2 + 1 - center_x_twice;
    int64_t dy = (int64_t) y * 2 + 1 - center_y_twice;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    dx *= setup->step_x;
    dy *= setup->step_y;
    int64_t large = dx > dy ? dx : dy;
    int64_t small = dx > dy ? dy : dx;
    int64_t approximate = large + (small * 3) / 8;
    if ((ramp->angle & STYLE_GRADIENT_RADIAL_CIRCLE) == 0) {
        approximate = approximate * 186 / 256;
    }
    return approximate;
}

static bool gradient_lut_has_long_runs(const uint32_t *lut)
{
    unsigned equal = 0;
    for (unsigned i = 1; i < 256; i++) equal += lut[i] == lut[i - 1];
    return equal >= 192u;
}

static const RenderGradientCacheEntry *gradient_cached_setup(
    TileCache *cache, const DrawCommand *command, size_t slot,
    const StyleGradient *ramp, RenderGradientCacheEntry *fallback)
{
    /* Scroll and positioned paint pass a translated stack copy of the
       command. Its address identifies neither the command nor its origin.
       Mask callers already pass their unrotated local box. */
    RenderGradientBox box = {command->x, command->y,
                             command->width, command->height};
    if (cache->gradient_cache == NULL) {
        cache->gradient_cache = budget_calloc(
            cache->budget, 1, sizeof(*cache->gradient_cache));
    }
    if (cache->gradient_cache == NULL) {
        memset(fallback, 0, sizeof(*fallback));
        gradient_build_lut(ramp, fallback->lut);
        fallback->long_color_runs = gradient_lut_has_long_runs(fallback->lut);
        gradient_build_geometry(fallback, &box, ramp);
        cache->gradient_lut_builds++;
        return fallback;
    }
    RenderGradientCacheEntry *victim = NULL;
    for (size_t i = 0; i < RENDER_GRADIENT_CACHE_ENTRIES; i++) {
        RenderGradientCacheEntry *entry = &cache->gradient_cache->entries[i];
        if (entry->valid && entry->slot == slot
            && memcmp(&entry->box, &box, sizeof(box)) == 0) {
            entry->last_used = ++cache->gradient_cache->clock;
            cache->gradient_lut_hits++;
            return entry;
        }
        if (!entry->valid
            || victim == NULL || entry->last_used < victim->last_used) {
            victim = entry;
        }
    }
    gradient_build_lut(ramp, victim->lut);
    victim->long_color_runs = gradient_lut_has_long_runs(victim->lut);
    gradient_build_geometry(victim, &box, ramp);
    victim->slot = slot;
    victim->box = box;
    victim->valid = true;
    victim->last_used = ++cache->gradient_cache->clock;
    cache->gradient_lut_builds++;
    return victim;
}

/* Fully covered, opaque linear runs retain the same four world-coordinate
   dither phases. Resolve filter/dark-mode color once per phase and run, not
   once per pixel. Short runs and translucent stops retain the exact blend.
   No pixel surface, palette cache or wider color quantization is introduced. */
__attribute__((noinline))
static void rasterize_gradient_span(TileCache *cache, RasterTarget *target,
    const DrawCommand *command, const StyleGradient *ramp,
    const RenderGradientCacheEntry *setup, int x, int end, int y,
    size_t index, int64_t position)
{
    (void) cache; /* Counters are omitted from ordinary PSP builds. */
    bool raw_color = target->filter_code == STYLE_FILTER_NONE
        && !target->forced_dark;
    while (x < end) {
        uint32_t argb = setup->lut[gradient_lut_index(ramp, position)];
        int run_end = x + 1;
        int64_t next_position = position + setup->step_x;
        while (run_end < end
               && setup->lut[gradient_lut_index(ramp, next_position)] == argb) {
            run_end++;
            next_position += setup->step_x;
        }
        unsigned alpha = argb >> 24;
        uint32_t color = (command->image_fit & LAYOUT_FILL_GRADIENT_AS_MASK) != 0
            ? target->resolved_color_value : argb & 0x00ffffffu;
        if (alpha == 255u && raw_color && run_end - x < 4) {
            /* Short exact-color runs dominate ramps with narrow transitions.
               The span is fully covered and normally blended: no destination
               read or general color/alpha resolution is needed here. */
            for (int at = x; at < run_end; at++, index++) {
                uint32_t source = rgb565_dither_source_inline(color, at, y);
                target->pixels[index] = tilefinch_rgb565_pack_u8(
                    (source >> 16) & 255u, (source >> 8) & 255u, source & 255u);
                if (target->alpha != NULL) target->alpha[index] = 255u;
            }
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
            cache->gradient_direct_pixels += (unsigned) (run_end - x);
#endif
        } else if (alpha == 255u && run_end - x >= 4) {
            uint16_t colors[4];
            for (int lane = 0; lane < 4; lane++) {
                if (raw_color) {
                    uint32_t source = rgb565_dither_source_inline(color, lane, y);
                    colors[lane] = tilefinch_rgb565_pack_u8(
                        (source >> 16) & 255u, (source >> 8) & 255u, source & 255u);
                } else {
                    colors[lane] = rgb565(raster_target_color(target,
                        rgb565_dither_source(color, lane, y)));
                }
            }
            for (int at = x; at < run_end; at++, index++) {
                target->pixels[index] = colors[(unsigned) at & 3u];
                if (target->alpha != NULL) target->alpha[index] = 255u;
            }
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
            cache->gradient_span_pixels += (unsigned) (run_end - x);
            if (raw_color)
                cache->gradient_direct_pixels += (unsigned) (run_end - x);
#endif
        } else {
            for (int at = x; at < run_end; at++, index++)
                if (alpha != 0)
                    blend_at_index(target, index,
                        rgb565_dither_source(color, at, y), alpha);
        }
        x = run_end;
        position = next_position;
    }
}

static void rasterize_gradient_fill(TileCache *cache,
                                    RasterTarget *target,
                                    const DrawCommand *command,
                                    const StyleGradient *ramp,
                                    size_t gradient_slot,
                                    int x0, int y0, int x1, int y1,
                                    int radius, unsigned alpha)
{
    RenderGradientCacheEntry fallback;
    const RenderGradientCacheEntry *setup = gradient_cached_setup(
        cache, command, gradient_slot, ramp, &fallback);
    const uint32_t *lut = setup->lut;
    int corner_radii[4];
    style_border_radius_resolve_corners(
        radius, command->width, command->height, corner_radii);
    bool has_radius = style_border_radius_maximum(radius) > 0;
    /* CSS angles: 0deg points to the top of the box and increases
       clockwise, so the direction in screen space (y down) is
       (sin A, -cos A).  The gradient line length is the CSS projection of
       the box onto that direction. */
    /* Single precision throughout: the PSP FPU is single precision, and
       these are per-command, not per-pixel. */
    int32_t step_x = setup->step_x;
    int32_t step_y = setup->step_y;
    int64_t origin = setup->origin;
    bool radial = (ramp->angle & STYLE_GRADIENT_RADIAL) != 0;
    bool spans = !radial && setup->long_color_runs && alpha == 255u
        && target->blend_mode == LAYOUT_MIX_BLEND_NORMAL;
#ifdef TILEFINCH_TEST_FAULTS
    spans = spans && !tilefinch_test_faults()->raster_span_reference;
#endif
    for (int y = y0; y < y1; y++) {
        int span_x0 = 0, span_x1 = 0;
        size_t index = 0;
        bool rounded = false;
        if (!raster_target_span(target, y, x0, x1, &span_x0, &span_x1,
                                &index, &rounded)) continue;
        int64_t position = origin + (int64_t) step_y * y
                           + (int64_t) step_x * span_x0;
        int interior_start = span_x0, interior_end = span_x1;
        if (has_radius)
            raster_rounded_interior(command, corner_radii, y,
                                    &interior_start, &interior_end);
        if (!spans || rounded) interior_start = interior_end = span_x1;
        /*
         * Square-cornered gradients keep the pre-antialiasing inner loop.
         * Coverage there is 4/4 for every pixel, and (blended * 4 + 2) / 4
         * is blended, so folding the rounded case in would spend a branch
         * and a multiply-divide per pixel to recompute a constant -- on a
         * 333 MHz Allegrex, across every gradient span in the frame. The
         * two bodies are otherwise the same code and must stay so: the
         * output is bit-identical either way.
         */
        if (!has_radius) {
            for (int x = span_x0; x < span_x1; x++, index++,
                                               position += step_x) {
                if (x == interior_start && interior_end > x) {
                    int count = interior_end - x;
                    rasterize_gradient_span(cache, target, command, ramp,
                        setup, x, interior_end, y, index, position);
                    x += count - 1;
                    index += (size_t) count - 1u;
                    position += (int64_t) step_x * (count - 1);
                    continue;
                }
                if (rounded
                    && !point_in_rounded_clips(target->rounded_clips,
                                               target->rounded_clip_count,
                                               x, y)) continue;
                int64_t sample = radial
                    ? gradient_radial_position(setup, command, ramp, x, y)
                    : position;
                uint32_t argb = lut[gradient_lut_index(ramp, sample)];
                unsigned stop_alpha = (argb >> 24) & 0xffu;
                unsigned blended = alpha * stop_alpha / 255u;
                if (blended == 0) continue;
                uint32_t color =
                    (command->image_fit & LAYOUT_FILL_GRADIENT_AS_MASK) != 0
                    ? target->resolved_color_value
                    : argb & 0x00ffffffu;
                blend_at_index(target, index,
                               rgb565_dither_source(color, x, y), blended);
            }
            continue;
        }
        for (int x = span_x0; x < span_x1; x++, index++,
                                           position += step_x) {
            if (x == interior_start && interior_end > x) {
                int count = interior_end - x;
                rasterize_gradient_span(cache, target, command, ramp,
                    setup, x, interior_end, y, index, position);
                x += count - 1;
                index += (size_t) count - 1u;
                position += (int64_t) step_x * (count - 1);
                continue;
            }
            unsigned coverage = rounded_rect_coverage_quarters(
                x, y, command->x, command->y,
                command->width, command->height, corner_radii);
            if (coverage == 0) continue;
            if (rounded
                && !point_in_rounded_clips(target->rounded_clips,
                                           target->rounded_clip_count,
                                           x, y)) continue;
            int64_t sample = radial
                ? gradient_radial_position(setup, command, ramp, x, y)
                : position;
            uint32_t argb = lut[gradient_lut_index(ramp, sample)];
            unsigned stop_alpha = (argb >> 24) & 0xffu;
            unsigned blended = alpha * stop_alpha / 255u;
            blended = (blended * coverage + 2u) / 4u;
            if (blended == 0) continue;
            uint32_t color =
                (command->image_fit & LAYOUT_FILL_GRADIENT_AS_MASK) != 0
                ? target->resolved_color_value
                : argb & 0x00ffffffu;
            blend_at_index(target, index,
                           rgb565_dither_source(color, x, y), blended);
        }
    }
}

static void image_mask_gradient_prepare(TileCache *cache,
    const DrawCommand *command, ImageMaskGradient *paint,
    RenderGradientCacheEntry *fallback)
{
    size_t slot;
    if (!draw_command_mask_gradient(command, &slot)
        || slot >= cache->layout->gradient_count) return;
    paint->ramp = &cache->layout->gradients[slot];
    paint->local = *command;
    paint->local.x = paint->local.y = 0;
    if ((draw_command_rotation_quadrants(command) & 1u) != 0) {
        paint->local.width = command->height;
        paint->local.height = command->width;
    }
    paint->setup = gradient_cached_setup(cache, &paint->local, slot,
                                         paint->ramp, fallback);
}

static uint32_t image_mask_gradient_argb(const DrawCommand *command,
    const ImageMaskGradient *paint, int x, int y)
{
    int local_x = x - command->x, local_y = y - command->y;
    unsigned rotation = draw_command_rotation_quadrants(command);
    int at_x = local_x, at_y = local_y;
    if (rotation == 1u) {
        at_x = local_y;
        at_y = paint->local.height - 1 - local_x;
    } else if (rotation == 2u) {
        at_x = paint->local.width - 1 - local_x;
        at_y = paint->local.height - 1 - local_y;
    } else if (rotation == 3u) {
        at_x = paint->local.width - 1 - local_y;
        at_y = local_x;
    }
    int64_t position = (paint->ramp->angle & STYLE_GRADIENT_RADIAL) != 0
        ? gradient_radial_position(paint->setup, &paint->local,
                                    paint->ramp, at_x, at_y)
        : paint->setup->origin + (int64_t) paint->setup->step_x * at_x
          + (int64_t) paint->setup->step_y * at_y;
    return paint->setup->lut[gradient_lut_index(paint->ramp, position)];
}

static unsigned integer_sqrt(uint32_t value)
{
    return tilefinch_isqrt_u32(value);
}

/* Bound on command->scale wherever it sizes raster geometry: border
   thickness and box-shadow blur. Style output never comes close -- border
   widths are device pixels and blur is capped at
   STYLE_BOX_SHADOW_BLUR_LIMIT -- but scale is a retained-layout field a
   hostile or corrupted command array can set to INT_MAX, and the stroke and
   shadow arms below derive dash periods and box deflations from it. 2^20
   keeps the largest derived term, the six-thickness dash period plus a tile
   coordinate, far inside int. */
#define RASTER_COMMAND_SCALE_LIMIT (1 << 20)

/* Saturating narrowing for command-box sums that are only ever compared
   against tile-bounded pixel coordinates. Saturation preserves the order of
   the true value against anything an int can hold, so every such comparison
   answers the same as the unbounded sum would. */
static int raster_extent_to_int(int64_t value)
{
    if (value > INT32_MAX) return INT32_MAX;
    if (value < INT32_MIN) return INT32_MIN;
    return (int) value;
}

/* Exact signed distance from a pixel CENTRE to a rounded rectangle, in
   half-pixel units, negative inside.  Half-pixel units keep the pixel centre
   (x + 0.5) on the integer grid, so the whole field is integer arithmetic --
   there is no float unit on the PSP.  The square root only runs in the four
   corner quadrants, where both axes are outside their straight edge. */
static int rounded_rect_distance_half(int x, int y, int rect_x, int rect_y,
                                      int width, int height, int radius)
{
    if (radius < 0) radius = 0;
    int maximum = width < height ? width / 2 : height / 2;
    if (radius > maximum) radius = maximum;
    /* The pixel-to-origin offsets are the one place a hostile shadow box
       still meets a tile coordinate in int: rect_x is command->x plus the
       blur, so the subtraction has to widen before it happens, not after. */
    int64_t cx = 2 * ((int64_t) x - rect_x) + 1 - width;
    int64_t cy = 2 * ((int64_t) y - rect_y) + 1 - height;
    if (cx < 0) cx = -cx;
    if (cy < 0) cy = -cy;
    cx -= width - 2 * radius;
    cy -= height - 2 * radius;
    int64_t qx = cx > 0 ? cx : 0;
    int64_t qy = cy > 0 ? cy : 0;
    int64_t outside;
    if (qx == 0) outside = qy;
    else if (qy == 0) outside = qx;
    else {
        /* Past 2^16 half-pixels either square alone saturates the sum, so
           clamping first answers identically and keeps the widened offsets
           from overflowing the 64-bit products. */
        if (qx > 65536) qx = 65536;
        if (qy > 65536) qy = 65536;
        uint64_t sum = (uint64_t) (qx * qx) + (uint64_t) (qy * qy);
        if (sum > UINT32_MAX) sum = UINT32_MAX;
        outside = integer_sqrt((uint32_t) sum);
    }
    int64_t inside = cx > cy ? cx : cy;
    if (inside > 0) inside = 0;
    int64_t distance = outside + inside - 2 * radius;
    if (distance > INT32_MAX) return INT32_MAX;
    if (distance < INT32_MIN) return INT32_MIN;
    return (int) distance;
}

/* `box-shadow` layer.  A true Gaussian blur is far too costly on MIPS and a
   multi-pass box blur would need a scratch buffer this renderer refuses to
   allocate, so the falloff is analytic: coverage is a smoothstep over the
   signed distance field above, ramping across the blur diameter centred on
   the shadow edge.  That matches the CSS definition of the blur radius
   closely enough at PSP resolution, costs no memory, and composes with
   border-radius for free because the distance field already is the rounded
   rect. */
/* Kept out of rasterize_command: shadows are one command kind among five,
   and inlining this body -- the distance field and its smoothstep -- charges
   every fill, stroke and glyph dispatch the I-cache footprint of the
   rarest arm. The hot-symbol ratchet measures that dispatch. */
/* Shadow coverage of one pixel, already scaled by alpha (0 = nothing). */
static unsigned shadow_pixel_alpha(int x, int y, int shadow_x, int shadow_y,
                                   int shadow_width, int shadow_height,
                                   int radius, int blur, unsigned alpha)
{
    int distance = rounded_rect_distance_half(
        x, y, shadow_x, shadow_y, shadow_width, shadow_height, radius);
    unsigned coverage;
    if (blur == 0) {
        if (distance >= 0) return 0;
        coverage = 256u;
    } else {
        /* CSS defines the blur radius as a Gaussian of standard
           deviation blur/2, whose visible transition spans roughly
           one blur radius either side of the shadow edge.  In
           half-pixel units that is [-2*blur, +2*blur], which is also
           exactly how far the command box was inflated. */
        int reach = 2 * blur;
        if (distance >= reach) return 0;
        if (distance <= -reach) coverage = 256u;
        else {
            int t = (reach - distance) * 256 / (2 * reach);
            if (t < 0) t = 0;
            if (t > 256) t = 256;
            coverage = (unsigned) (t * t * (768 - 2 * t)) / 65536u;
            if (coverage > 256u) coverage = 256u;
        }
    }
    unsigned blended = alpha * coverage / 256u;
    return blended > 255u ? 255u : blended;
}

enum { SHADOW_EDGE_TABLE = 128 };

__attribute__((noinline))
static void rasterize_shadow(RasterTarget *target, const DrawCommand *command,
                             int x0, int y0, int x1, int y1, unsigned alpha)
{
    int blur = command->scale;
    if (blur < 0) blur = 0;
    if (blur > RASTER_COMMAND_SCALE_LIMIT) blur = RASTER_COMMAND_SCALE_LIMIT;
    /* The deflation sums are unbounded retained coordinates, the same shape
       as the span clamp in rasterize_command: take them in int64_t. The
       origins can only grow, so they saturate; the sizes can only shrink,
       so a positive result always fits int. */
    int64_t shadow_width64 = (int64_t) command->width - 2 * blur;
    int64_t shadow_height64 = (int64_t) command->height - 2 * blur;
    if (shadow_width64 <= 0 || shadow_height64 <= 0) return;
    int shadow_x = raster_extent_to_int((int64_t) command->x + blur);
    int shadow_y = raster_extent_to_int((int64_t) command->y + blur);
    int shadow_width = (int) shadow_width64;
    int shadow_height = (int) shadow_height64;
    int radius = command->radius;
    /* Separable structure of the distance field. With cx = |2(x -
       shadow_x) + 1 - width| - (width - 2r) (half pixels, likewise cy) and
       T = min(0, 2r - 2*blur), a pixel with cx <= T and cy <= T is fully
       covered (distance <= T - 2r <= -2*blur). Within the rows where
       cy <= T the distance is a function of cx alone, and within the
       columns where cx <= T one of cy alone. So the core is a constant,
       the left and right edges repeat one row of coverage, the top and
       bottom edges one value per row, and only the corners need the
       distance per pixel. Each pixel gets the same blend a per-pixel
       distance evaluation would give it. */
    bool core = blur > 0;
#ifdef TILEFINCH_TEST_FAULTS
    core = core && !tilefinch_test_faults()->shadow_reference_raster;
#endif
    int core_x0 = 0, core_x1 = 0, core_y0 = 0, core_y1 = 0;
    if (core) {
        int64_t r = radius < 0 ? 0 : radius;
        int64_t limit = shadow_width < shadow_height
            ? shadow_width / 2 : shadow_height / 2;
        if (r > limit) r = limit;
        int64_t t = 2 * r - 2 * (int64_t) blur;
        if (t > 0) t = 0;
        /* |2d + 1 - size| <= K, K = T + size - 2r, for d = x - shadow_x:
           d in [ceil((size - 1 - K) / 2), floor((size - 1 + K) / 2)].
           size - 1 - K = 2r - 1 - T >= -1, so (n + 1) / 2 is the ceiling. */
        int64_t kx = t + shadow_width - 2 * r;
        int64_t ky = t + shadow_height - 2 * r;
        int64_t bx = shadow_width - 1 + kx, by = shadow_height - 1 + ky;
        core = kx >= 0 && ky >= 0 && bx >= 0 && by >= 0;
        if (core) {
            core_x0 = raster_extent_to_int(
                shadow_x + (shadow_width - kx) / 2);
            core_x1 = raster_extent_to_int(shadow_x + bx / 2 + 1);
            core_y0 = raster_extent_to_int(
                shadow_y + (shadow_height - ky) / 2);
            core_y1 = raster_extent_to_int(shadow_y + by / 2 + 1);
            core = core_x0 < core_x1 && core_y0 < core_y1;
        }
    }
    /* Left and right edge coverage, filled on first use (any core row). */
    uint8_t edges[2][SHADOW_EDGE_TABLE];
    bool edges_ready = false;
    bool edges_fit = core
        && (int64_t) core_x0 - command->x <= SHADOW_EDGE_TABLE
        && (int64_t) command->x + command->width - core_x1
               <= SHADOW_EDGE_TABLE;
    bool direct = target->alpha != NULL
        && target->blend_mode == LAYOUT_MIX_BLEND_NORMAL;
    /* Clipped to outside the border box (the shadow rect): a pixel keeps
       the share of its shadow the box does not cover, with the box's
       coverage computed exactly as its background fill computes it. Rows
       skip the box's fully covered interior, which holds the whole core. */
    bool outside_box = command->image_fit == LAYOUT_SHADOW_OUTSIDE_BOX;
    int box_x = shadow_x, box_y = shadow_y;
    int box_width = shadow_width, box_height = shadow_height;
    int box_radius = radius;
    if (outside_box) {
        box_x = raster_extent_to_int((int64_t) shadow_x
            - (int16_t) command->text_length);
        box_y = raster_extent_to_int((int64_t) shadow_y
            - (int16_t) (command->text_length >> 16));
    }
    bool skip_interior = outside_box;
#ifdef TILEFINCH_TEST_FAULTS
    skip_interior = skip_interior
        && !tilefinch_test_faults()->shadow_reference_raster;
#endif
    int box_radii[4];
    int64_t box_right = (int64_t) box_x + box_width;
    int64_t box_bottom = (int64_t) box_y + box_height;
    if (outside_box)
        style_border_radius_resolve_corners(
            box_radius, box_width, box_height, box_radii);
    uint32_t sources[4];
    uint16_t resolved[4];
    for (int y = y0; y < y1; y++) {
        int span_x0 = 0, span_x1 = 0;
        size_t index = 0;
        bool rounded = false;
        if (!raster_target_span(target, y, x0, x1, &span_x0, &span_x1,
                                &index, &rounded)) continue;
        for (unsigned k = 0; k < 4u; k++) {
            sources[k] = rgb565_dither_source(command->color, (int) k, y);
            resolved[k] = rgb565(raster_target_color(target, sources[k]));
        }
        bool core_row = core && y >= core_y0 && y < core_y1;
        unsigned row_value = 0;
        if (core && !core_row)
            row_value = shadow_pixel_alpha(
                core_x0, y, shadow_x, shadow_y, shadow_width,
                shadow_height, radius, blur, alpha);
        if (core_row && edges_fit && !edges_ready) {
            for (int at = 0; at < SHADOW_EDGE_TABLE; at++) {
                edges[0][at] = (uint8_t) shadow_pixel_alpha(
                    command->x + at, core_y0, shadow_x, shadow_y,
                    shadow_width, shadow_height, radius, blur, alpha);
                edges[1][at] = (uint8_t) shadow_pixel_alpha(
                    core_x1 + at, core_y0, shadow_x, shadow_y,
                    shadow_width, shadow_height, radius, blur, alpha);
            }
            edges_ready = true;
        }
        /* The core columns carry one coverage on this row: write them as
           one run, with the same per-pixel choice as the loop below. */
        int interior_x0 = span_x1, interior_x1 = span_x1;
        bool box_row = outside_box && y >= box_y && y < box_bottom;
        if (box_row && skip_interior) {
            int left_inset = 0, right_inset = 0;
            if (y < (int64_t) box_y + box_radii[0])
                left_inset = box_radii[0];
            if (y >= box_bottom - box_radii[3] && box_radii[3] > left_inset)
                left_inset = box_radii[3];
            if (y < (int64_t) box_y + box_radii[1])
                right_inset = box_radii[1];
            if (y >= box_bottom - box_radii[2] && box_radii[2] > right_inset)
                right_inset = box_radii[2];
            int64_t left = (int64_t) box_x + left_inset;
            int64_t right = box_right - right_inset;
            if (left < span_x0) left = span_x0;
            if (right > span_x1) right = span_x1;
            if (left < right) {
                interior_x0 = (int) left;
                interior_x1 = (int) right;
            }
        }
        int run_x0 = span_x1, run_x1 = span_x1;
        unsigned run_value = core_row ? alpha : row_value;
        bool runs = true;
#ifdef TILEFINCH_TEST_FAULTS
        runs = !tilefinch_test_faults()->raster_span_reference;
#endif
        if (core && direct && !rounded && run_value != 0 && runs) {
            run_x0 = core_x0 > span_x0 ? core_x0 : span_x0;
            run_x1 = core_x1 < span_x1 ? core_x1 : span_x1;
            if (run_x1 <= run_x0) run_x0 = run_x1 = span_x1;
            /* The core columns of a row through the box lie inside it:
               nothing paints there, so no run. */
            if (box_row) run_x0 = run_x1 = span_x1;
        }
        for (int x = span_x0; x < span_x1; x++, index++) {
            if (x == interior_x0 && interior_x1 > interior_x0) {
                index += (size_t) (interior_x1 - x);
                x = interior_x1;
                x--;
                index--;
                continue;
            }
            if (x == run_x0) {
                for (; x < run_x1; x++, index++) {
                    unsigned phase = (unsigned) x & 3u;
                    if (target->alpha[index] == 0) {
                        target->pixels[index] = resolved[phase];
                        target->alpha[index] = (uint8_t) run_value;
                    } else {
                        blend_at_index(target, index, sources[phase],
                                       run_value);
                    }
                }
                x--;
                index--;
                continue;
            }
            if (rounded
                && !point_in_rounded_clips(target->rounded_clips,
                                           target->rounded_clip_count,
                                           x, y)) continue;
            unsigned blended;
            bool core_column = core && x >= core_x0 && x < core_x1;
            if (core_row && core_column) blended = alpha;
            else if (core_column) blended = row_value;
            else if (core_row && edges_ready)
                blended = x < core_x0 ? edges[0][x - command->x]
                                      : edges[1][x - core_x1];
            else
                blended = shadow_pixel_alpha(
                    x, y, shadow_x, shadow_y, shadow_width, shadow_height,
                    radius, blur, alpha);
            if (blended == 0) continue;
            if (box_row && x >= box_x && x < box_right) {
                unsigned covered = rounded_rect_coverage_quarters(
                    x, y, box_x, box_y, box_width, box_height,
                    box_radii);
                blended = (blended * (4u - covered) + 2u) / 4u;
                if (blended == 0) continue;
            }
            unsigned phase = (unsigned) x & 3u;
            if (direct && target->alpha[index] == 0) {
                /* What blend_at_index stores over a transparent pixel. */
                target->pixels[index] = resolved[phase];
                target->alpha[index] = (uint8_t) blended;
            } else {
                blend_at_index(target, index, sources[phase], blended);
            }
        }
    }
}

/* Kept out of rasterize_command for the same reason rasterize_shadow is:
   the stroke arm derives an inner box, dash phases and the annulus
   coverage of two rounded rectangles, and inlining all of that charges
   every fill, image and glyph dispatch its instruction-cache footprint.
   The hot-symbol ratchet measures that dispatch. */
__attribute__((noinline))
static void rasterize_stroke_rect(TileCache *cache, RasterTarget *target,
                                  const DrawCommand *command,
                                  int x0, int y0, int x1, int y1)
{
    int radius = command->radius;
    int corner_radii[4];
    style_border_radius_resolve_corners(
        radius, command->width, command->height, corner_radii);
    bool has_radius = style_border_radius_maximum(radius) > 0;
    /*
     * Everything this arm derives -- the inner box, the row band that
     * decides which edge a dash belongs to, the dash period itself --
     * is a sum of command->scale with the unbounded command box. One
     * bound on the scale plus int64_t box sums saturated once per
     * command makes the whole arm defined: the saturated edges are only
     * ever compared against tile-bounded pixel coordinates, where
     * saturation preserves every answer, and the dash phase is reduced
     * modulo its period from the clamp origin, which x0/y0 never
     * precede. Hoisting the edges also spares the pixel loop the two
     * sums it used to redo per pixel.
     */
    int thickness = command->scale > 0 ? command->scale : 1;
    if (thickness > RASTER_COMMAND_SCALE_LIMIT) {
        thickness = RASTER_COMMAND_SCALE_LIMIT;
    }
    int top = thickness, right = thickness, bottom = thickness, left = thickness;
    if (command->image_fit == LAYOUT_STROKE_SIDES) {
        top = command->text_length & 65535u;
        right = command->text_length >> 16;
        bottom = (uint32_t) command->font_size & 65535u;
        left = (uint32_t) command->font_size >> 16;
        if (top > RASTER_COMMAND_SCALE_LIMIT) top = RASTER_COMMAND_SCALE_LIMIT;
        if (right > RASTER_COMMAND_SCALE_LIMIT) right = RASTER_COMMAND_SCALE_LIMIT;
        if (bottom > RASTER_COMMAND_SCALE_LIMIT) bottom = RASTER_COMMAND_SCALE_LIMIT;
        if (left > RASTER_COMMAND_SCALE_LIMIT) left = RASTER_COMMAND_SCALE_LIMIT;
    }
    int64_t inner_width64 = (int64_t) command->width - left - right;
    int64_t inner_height64 = (int64_t) command->height - top - bottom;
    bool has_inner = inner_width64 > 0 && inner_height64 > 0;
    int inner_x = 0, inner_y = 0, inner_width = 0, inner_height = 0;
    int inner_right = 0, inner_bottom = 0;
    if (has_inner) {
        /* Both extents are positive here, so every edge can only leave
           the int range upward and the sizes never do at all. */
        int64_t inner_x64 = (int64_t) command->x + left;
        int64_t inner_y64 = (int64_t) command->y + top;
        inner_x = raster_extent_to_int(inner_x64);
        inner_y = raster_extent_to_int(inner_y64);
        inner_width = (int) inner_width64;
        inner_height = (int) inner_height64;
        inner_right = raster_extent_to_int(inner_x64 + inner_width64);
        inner_bottom = raster_extent_to_int(inner_y64 + inner_height64);
    }
    int inner_radius = style_border_radius_adjust(radius, -thickness);
    int inner_corner_radii[4];
    style_border_radius_resolve_corners(
        inner_radius, inner_width, inner_height, inner_corner_radii);
    bool has_inner_radius =
        style_border_radius_maximum(inner_radius) > 0;
    RoundedStrokeGeometry stroke_geometry = {
        .x = command->x,
        .y = command->y,
        .width = command->width,
        .height = command->height,
        .radii = corner_radii,
        .has_inner = has_inner,
        .inner_x = inner_x,
        .inner_y = inner_y,
        .inner_right = inner_right,
        .inner_bottom = inner_bottom,
        .inner_width = inner_width,
        .inner_height = inner_height,
        .has_inner_radius = has_inner_radius,
        .inner_radii = inner_corner_radii
    };
    unsigned alpha = 255u * command->opacity_scale / 256u;
    if (alpha == 0) return;
    bool dashed = command->image_fit == LAYOUT_STROKE_DASHED
                  || command->image_fit == LAYOUT_STROKE_DOTTED;
    int stroke_top = 0, stroke_bottom = 0;
    int period = 1, painted = 1, dash_x = 0, dash_y = 0;
    if (dashed) {
        stroke_top = raster_extent_to_int(
            (int64_t) command->y + thickness);
        stroke_bottom = raster_extent_to_int(
            (int64_t) command->y + command->height - thickness);
        period = command->image_fit == LAYOUT_STROKE_DOTTED
            ? thickness * 2 : thickness * 6;
        painted = command->image_fit == LAYOUT_STROKE_DOTTED
            ? thickness : thickness * 3;
        /* x0 never precedes command->x and their true distance is
           below 2^32, so the wrapping unsigned subtraction is exact
           and a 32-bit remainder replaces the 64-bit one. */
        dash_x = (int) (((uint32_t) x0 - (uint32_t) command->x)
                        % (uint32_t) period);
        dash_y = (int) (((uint32_t) y0 - (uint32_t) command->y)
                        % (uint32_t) period);
    }
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
    uint64_t tested_pixels = 0;
#endif
    int inner_inset = 0;
    for (size_t corner = 0; corner < 4; corner++) {
        if (inner_corner_radii[corner] > inner_inset)
            inner_inset = inner_corner_radii[corner];
    }
    int inner_straight_left = raster_extent_to_int(
        (int64_t) inner_x + inner_inset);
    int inner_straight_right = raster_extent_to_int(
        (int64_t) inner_right - inner_inset);
    /* Rows past every corner band of a rounded box are straight: the outer
       box covers each pixel of the row fully, and the inner box covers its
       whole width fully, so the coverage test can only answer 4 outside
       the inner box and 0 inside it. Corner bands keep the test. */
    bool straight_rows = has_radius && !dashed;
#ifdef TILEFINCH_TEST_FAULTS
    straight_rows = straight_rows
        && !tilefinch_test_faults()->raster_span_reference;
#endif
    int64_t outer_top = command->y;
    int64_t outer_bottom = outer_top + command->height;
    int64_t outer_left = command->x;
    int64_t outer_right = outer_left + command->width;
    for (int y = y0; y < y1; y++) {
        int span_x0 = 0, span_x1 = 0;
        size_t index = 0;
        bool rounded = false;
        if (!raster_target_span(target, y, x0, x1, &span_x0, &span_x1,
                                &index, &rounded)) continue;
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
        tested_pixels += (unsigned) (span_x1 - span_x0);
#endif
        /* The central strip of the inner rounded box has full 4/4
           coverage, so its stroke coverage is exactly zero. Skip it as a
           span instead of evaluating every transparent interior pixel.
           Corners keep the original quarter-sample antialiasing, and dash
           phases remain anchored to x0 rather than the visited pixels. */
        int skip_left = span_x1, skip_right = span_x1;
        /* [full_left, full_right): columns of this row outside every outer
           corner square, where the outer coverage is 4. */
        int64_t full_left = outer_right, full_right = outer_right;
        bool inner_row = has_inner && y >= inner_y && y < inner_bottom;
        if (straight_rows) {
            int left_inset = 0, right_inset = 0;
            if (y < outer_top + corner_radii[0]) left_inset = corner_radii[0];
            if (y >= outer_bottom - corner_radii[3]
                && corner_radii[3] > left_inset) left_inset = corner_radii[3];
            if (y < outer_top + corner_radii[1]) right_inset = corner_radii[1];
            if (y >= outer_bottom - corner_radii[2]
                && corner_radii[2] > right_inset) right_inset = corner_radii[2];
            full_left = outer_left + left_inset;
            full_right = outer_right - right_inset;
        }
        bool inner_straight = straight_rows && inner_row
            && (!has_inner_radius
                || ((int64_t) y >= (int64_t) inner_y
                        + (inner_corner_radii[0] > inner_corner_radii[1]
                           ? inner_corner_radii[0] : inner_corner_radii[1])
                    && (int64_t) y < (int64_t) inner_bottom
                        - (inner_corner_radii[2] > inner_corner_radii[3]
                           ? inner_corner_radii[2] : inner_corner_radii[3])));
        if (inner_row) {
            int straight_left = inner_straight ? inner_x : inner_straight_left;
            int straight_right = inner_straight
                ? inner_right : inner_straight_right;
            skip_left = straight_left > span_x0
                ? straight_left : span_x0;
            skip_right = straight_right < span_x1
                ? straight_right : span_x1;
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
            if (skip_right > skip_left)
                tested_pixels -= (unsigned) (skip_right - skip_left);
#endif
        }
        for (int x = span_x0; x < span_x1; x++, index++) {
            if (x == skip_left && skip_right > skip_left) {
                index += (size_t) (skip_right - x);
                x = skip_right;
                if (x >= span_x1) break;
            }
            /* Square corners never leave the annulus partially covered,
               so they keep the plain box test and the untouched alpha
               the arm has always used. */
            unsigned coverage = 4u;
            if (has_radius && x >= full_left && x < full_right
                && !(inner_row && x >= inner_x && x < inner_right)) {
                /* Outer coverage 4, outside the inner box: 4. */
            } else if (has_radius) {
                coverage = rounded_stroke_coverage_quarters(
                    x, y, &stroke_geometry);
                if (coverage == 0) continue;
            } else if (has_inner
                       && x >= inner_x && x < inner_right
                       && y >= inner_y && y < inner_bottom) {
                continue;
            }
            if (dashed) {
                /* The phase only matters modulo the period, so
                   anchoring it at the clamp origin instead of the
                   command corner keeps it in range for any box; x0/y0
                   never precede the corner, so the residue is the one
                   the corner would give. */
                bool horizontal = y < stroke_top || y >= stroke_bottom;
                int phase = horizontal ? x - x0 + dash_x
                                       : y - y0 + dash_y;
                if (phase % period >= painted) continue;
            }
            if (rounded
                && !point_in_rounded_clips(target->rounded_clips,
                                           target->rounded_clip_count,
                                           x, y)) continue;
            blend_at_index(
                target, index, command->color,
                coverage == 4u ? alpha
                               : (alpha * coverage + 2u) / 4u);
        }
    }
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
    cache->stroke_pixel_tests += tested_pixels;
#else
    (void) cache;
#endif
    return;
}

/* Tile-local separable box blur for translucent fixed/sticky chrome.  The
   command admission below caps the full region, while this helper processes
   at most one 128-pixel strip at a time with seven RGB565 rows (1.75 KiB).
   Ordinary commands never enter it and pay only the radius test. */
__attribute__((noinline))
static void rasterize_small_backdrop_blur(
    RasterTarget *target, const DrawCommand *command,
    int x0, int y0, int x1, int y1, unsigned radius)
{
    if (target == NULL || command == NULL || radius == 0u || radius > 3u
        || x0 >= x1 || y0 >= y1 || command->width <= 0
        || command->height <= 0 || command->height > 96
        || command->width > 24576 / command->height) return;
    uint16_t rows[7][TILEFINCH_TILE_SIZE];
    int corner_radii[4];
    style_border_radius_resolve_corners(
        command->radius, command->width, command->height, corner_radii);
    bool rounded = style_border_radius_maximum(command->radius) > 0;
    for (int chunk_x = x0; chunk_x < x1;
         chunk_x += TILEFINCH_TILE_SIZE) {
        int chunk_right = chunk_x + TILEFINCH_TILE_SIZE;
        if (chunk_right > x1) chunk_right = x1;
        int chunk_width = chunk_right - chunk_x;
        int prepared_through = y0 - 1;
        for (int y = y0; y < y1; y++) {
            int need = y + (int) radius;
            if (need >= y1) need = y1 - 1;
            while (prepared_through < need) {
                prepared_through++;
                uint16_t *output = rows[prepared_through % 7];
                for (int local_x = 0; local_x < chunk_width; local_x++) {
                    int world_x = chunk_x + local_x;
                    unsigned red = 0, green = 0, blue = 0, samples = 0;
                    for (int dx = -(int) radius;
                         dx <= (int) radius; dx++) {
                        int sample_x = world_x + dx;
                        if (sample_x < chunk_x) sample_x = chunk_x;
                        if (sample_x >= chunk_right) sample_x = chunk_right - 1;
                        size_t index = 0;
                        if (!raster_target_index(
                                target, sample_x, prepared_through,
                                &index)) continue;
                        uint16_t pixel = target->pixels[index];
                        red += tilefinch_rgb565_red_code(pixel);
                        green += tilefinch_rgb565_green_code(pixel);
                        blue += tilefinch_rgb565_blue_code(pixel);
                        samples++;
                    }
                    output[local_x] = samples == 0 ? 0
                        : tilefinch_rgb565_pack_codes(
                              (red + samples / 2u) / samples,
                              (green + samples / 2u) / samples,
                              (blue + samples / 2u) / samples);
                }
            }
            for (int local_x = 0; local_x < chunk_width; local_x++) {
                int world_x = chunk_x + local_x;
                if (rounded
                    && rounded_rect_coverage_quarters(
                           world_x, y, command->x, command->y,
                           command->width, command->height,
                           corner_radii) == 0) continue;
                unsigned red = 0, green = 0, blue = 0, samples = 0;
                for (int dy = -(int) radius; dy <= (int) radius; dy++) {
                    int sample_y = y + dy;
                    if (sample_y < y0) sample_y = y0;
                    if (sample_y >= y1) sample_y = y1 - 1;
                    uint16_t pixel = rows[sample_y % 7][local_x];
                    red += tilefinch_rgb565_red_code(pixel);
                    green += tilefinch_rgb565_green_code(pixel);
                    blue += tilefinch_rgb565_blue_code(pixel);
                    samples++;
                }
                size_t index = 0;
                if (samples != 0
                    && raster_target_index(target, world_x, y, &index)) {
                    target->pixels[index] = tilefinch_rgb565_pack_codes(
                        (red + samples / 2u) / samples,
                        (green + samples / 2u) / samples,
                        (blue + samples / 2u) / samples);
                }
            }
        }
    }
}

/* Uncommon solid decorations stay out of the ordinary raster hot path. */
#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
static void rasterize_sheared_fill(RasterTarget *target,
                                  const DrawCommand *command)
{
    unsigned alpha = 255u * command->opacity_scale / 256u;
    bool rotated = command->type == DRAW_ROTATED_FILL;
    if (alpha == 0 || (!rotated && (command->font_size <= 0
        || command->text_length > INT_MAX))) return;
    int left, top, right, bottom;
    raster_command_bounds(target, command, &left, &top, &right, &bottom);
    unsigned rotation = draw_command_rotation_quadrants(command);
    int64_t local_width = (int64_t) ((rotation & 1u)
        ? command->height : command->width) * 1024;
    int64_t local_height = rotated
        ? (int64_t) ((rotation & 1u) ? command->width : command->height) * 1024
        : (int64_t) command->font_size * 1024;
    int cosine = draw_command_rotated_cosine(command);
    int sine = draw_command_rotated_sine(command);
    /* The rotated test is u = trunc(pu / 16384) in [0, U * 1024), likewise
       v. Compare the products directly: trunc(p / 16384) >= 0 exactly when
       p > -16384, and for a positive bound it stays below U * 1024 exactly
       when p < U * 16777216. No 64-bit division per sample on the PSP. */
    int64_t u_limit = (int64_t) draw_command_rotated_width(command) * 16777216;
    int64_t v_limit = (int64_t) draw_command_rotated_height(command) * 16777216;
    if (rotated && (u_limit == 0 || v_limit == 0)) return;
    for (int y = top; y < bottom; y++) {
        for (int x = left; x < right; x++) {
            unsigned covered = 0;
            for (unsigned sample = 0; sample < 4; sample++) {
                int64_t dx = ((int64_t) x - command->x) * 1024
                    + (sample & 1u ? 768 : 256);
                int64_t dy = ((int64_t) y - command->y) * 1024
                    + (sample & 2u ? 768 : 256);
                int64_t lx = rotation == 1u ? dy
                    : (rotation == 2u ? local_width - dx
                       : (rotation == 3u ? local_width - dy : dx));
                int64_t ly = rotation == 1u ? local_height - dx
                    : (rotation == 2u ? local_height - dy
                       : (rotation == 3u ? dx : dy));
                if (rotated) {
                    int64_t rx = lx - command->radius;
                    int64_t ry = ly - command->scale;
                    int64_t u = rx * cosine + ry * sine;
                    int64_t v = -rx * sine + ry * cosine;
                    if (u > -16384 && v > -16384
                        && u < u_limit && v < v_limit)
                        covered++;
                } else {
                    /* Truncating division by 1024, as a shift. */
                    int64_t sheared = (int64_t) command->scale * ly;
                    int64_t edge = command->radius + (sheared >= 0
                        ? sheared >> 10 : -((-sheared) >> 10));
                    if (ly >= 0 && ly < local_height && lx >= edge
                        && lx < edge + (int64_t) command->text_length * 1024)
                        covered++;
                }
            }
            size_t index = 0;
            if (covered != 0 && raster_target_index(target, x, y, &index))
                blend_surface_at_index(target, index, command->color,
                                       (alpha * covered + 2u) / 4u);
        }
    }
}

/* CSS triangles are four border wedges meeting at the zero-sized content
   box. Sample only the clipped tile; no temporary surface or row commands. */
__attribute__((noinline))
static void rasterize_border_triangle(RasterTarget *target,
                                      const DrawCommand *command)
{
    unsigned rotation = draw_command_rotation_quadrants(command);
    int w = (rotation & 1u) ? command->height : command->width;
    int h = (rotation & 1u) ? command->width : command->height;
    if (w <= 0 || h <= 0 || w > 65535 || h > 65535
        || command->text_length > (unsigned) w
        || command->font_size < 0 || command->font_size > h
        || command->image_fit > 3) return;
    unsigned alpha = 255u * command->opacity_scale / 256u;
    if (alpha == 0) return;
    int ax = command->image_fit == 1 || command->image_fit == 2 ? w * 4 : 0;
    int ay = command->image_fit >= 2 ? h * 4 : 0;
    int bx = command->image_fit < 2 ? w * 4 : 0;
    int by = command->image_fit == 0 || command->image_fit == 3 ? 0 : h * 4;
    int cx = (int) command->text_length * 4, cy = command->font_size * 4;
    int x0, y0, x1, y1;
    raster_command_bounds(target, command, &x0, &y0, &x1, &y1);
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) {
        unsigned coverage = 0;
        for (unsigned sample = 0; sample < 4; sample++) {
            int dx = (int) (((int64_t) x - command->x) * 4)
                + ((sample & 1u) ? 3 : 1);
            int dy = (int) (((int64_t) y - command->y) * 4)
                + ((sample & 2u) ? 3 : 1);
            int px = rotation == 1 ? dy : (rotation == 2 ? w * 4 - dx
                : (rotation == 3 ? w * 4 - dy : dx));
            int py = rotation == 1 ? h * 4 - dx : (rotation == 2 ? h * 4 - dy
                : (rotation == 3 ? dx : dy));
            if ((int64_t) (bx - ax) * (py - ay) - (int64_t) (by - ay) * (px - ax) >= 0
                && (int64_t) (cx - bx) * (py - by) - (int64_t) (cy - by) * (px - bx) >= 0
                && (int64_t) (ax - cx) * (py - cy) - (int64_t) (ay - cy) * (px - cx) >= 0)
                coverage++;
        }
        size_t index;
        if (coverage != 0 && raster_target_index(target, x, y, &index))
            blend_surface_at_index(target, index, command->color,
                                   (alpha * coverage + 2u) / 4u);
    }
}

static void rasterize_command(TileCache *cache, RasterTarget *target,
                              const DrawCommand *command)
{
    target->filter_code = (uint8_t) draw_command_filter_code(command);
    target->blend_mode = (uint8_t) draw_command_blend_mode(command);
    target->filter_low_amount =
        (command->font_italic & LAYOUT_COMMAND_FILTER_LOW_AMOUNT) != 0;
    target->forced_dark = cache->forced_dark;
    target->forced_dark_role = command->type == DRAW_IMAGE
        ? FORCED_DARK_NONE
        : (command->type == DRAW_FILL_RECT
               || command->type == DRAW_SHEARED_FILL
               || command->type == DRAW_ROTATED_FILL
               || command->type == DRAW_SHADOW_RECT
             ? FORCED_DARK_SURFACE
             : (command->type == DRAW_STROKE_RECT
                    ? FORCED_DARK_BORDER : FORCED_DARK_INK));
    target->resolved_color_source = command->color;
    target->resolved_color_value = raster_filter_color(
        command->color, target->filter_code, target->filter_low_amount,
        target->forced_dark,
        (ForcedDarkRole) target->forced_dark_role);
    target->resolved_color_valid = true;
    if (!intersects(command, target->left, target->top,
                    target->right, target->bottom)) return;
    if (command->type == DRAW_BORDER_TRIANGLE) {
        target->forced_dark_role = FORCED_DARK_BORDER;
        target->resolved_color_valid = false;
        rasterize_border_triangle(target, command);
        return;
    }
    if (command->type == DRAW_SHEARED_FILL || command->type == DRAW_ROTATED_FILL) {
        rasterize_sheared_fill(target, command);
        return;
    }
    /*
     * One span clamp for every box-shaped command: the shadow, fill,
     * gradient and stroke arms below all reduce the command box to the tile
     * with these same four values (raster_command_bounds).
     *
     * Keep the work behind the type gate. Images and glyphs clamp spans they
     * derive themselves, and text commands dominate article pages; charging
     * their hot dispatch for two widened sums that they never consume is an
     * avoidable Allegrex cost.
     */
    bool box_command = command->type == DRAW_SHADOW_RECT
        || command->type == DRAW_FILL_RECT
        || command->type == DRAW_STROKE_RECT;
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    if (box_command) raster_command_bounds(target, command, &x0, &y0, &x1, &y1);
    if (command->type == DRAW_SHADOW_RECT) {
        unsigned alpha = 255u * command->opacity_scale / 256u;
        if (alpha == 0) return;
        rasterize_shadow(target, command, x0, y0, x1, y1, alpha);
        return;
    }
    if (command->type == DRAW_FILL_RECT) {
        int radius = command->radius;
        int corner_radii[4];
        style_border_radius_resolve_corners(
            radius, command->width, command->height, corner_radii);
        bool has_radius = style_border_radius_maximum(radius) > 0;
        unsigned alpha = 255u * command->opacity_scale / 256u;
        unsigned backdrop_blur = draw_command_backdrop_blur(command);
        if (backdrop_blur != 0u) {
            rasterize_small_backdrop_blur(
                target, command, x0, y0, x1, y1, backdrop_blur);
        }
        size_t gradient_slot = 0;
        if (draw_command_fill_gradient(command, &gradient_slot)
            && cache->layout != NULL
            && gradient_slot < cache->layout->gradient_count) {
            if (alpha == 0) return;
            rasterize_gradient_fill(cache, target, command,
                                    &cache->layout->gradients[gradient_slot],
                                    gradient_slot,
                                    x0, y0, x1, y1, radius, alpha);
            return;
        }
        if (!has_radius && alpha == 255u
            && target->alpha == NULL && target->rounded_clip_count == 0) {
            uint16_t color = rgb565_surface(
                target->resolved_color_value);
            for (int y = y0; y < y1; y++) {
                size_t index = 0;
                if (!raster_target_index(target, x0, y, &index)) continue;
                uint16_t *row = target->pixels + index;
                for (int x = x0; x < x1; x++) *row++ = color;
            }
            return;
        }
        if (alpha == 0) return;
        BlendMemo memo;
        bool spans = true;
#ifdef TILEFINCH_TEST_FAULTS
        spans = !tilefinch_test_faults()->raster_span_reference;
#endif
        blend_memo_reset(&memo);
        int64_t top = command->y;
        int64_t bottom = top + command->height;
        for (int y = y0; y < y1; y++) {
            int span_x0 = 0, span_x1 = 0;
            size_t index = 0;
            bool rounded = false;
            if (!raster_target_span(target, y, x0, x1, &span_x0, &span_x1,
                                    &index, &rounded)) continue;
            /* Columns outside every corner square this row crosses are
               fully covered: the coverage test can only answer 4 there,
               and (alpha * 4 + 2) / 4 is alpha. Square corners cover the
               whole span. Only the corners pay the per-pixel test. */
            int64_t inner_x0 = span_x0, inner_x1 = span_x1;
            if (has_radius) {
                int left_inset = 0, right_inset = 0;
                if (y < top + corner_radii[0]) left_inset = corner_radii[0];
                if (y >= bottom - corner_radii[3]
                    && corner_radii[3] > left_inset)
                    left_inset = corner_radii[3];
                if (y < top + corner_radii[1]) right_inset = corner_radii[1];
                if (y >= bottom - corner_radii[2]
                    && corner_radii[2] > right_inset)
                    right_inset = corner_radii[2];
                int64_t left = (int64_t) command->x + left_inset;
                int64_t right = (int64_t) command->x + command->width
                    - right_inset;
                if (left > inner_x0) inner_x0 = left;
                if (right < inner_x1) inner_x1 = right;
                if (inner_x1 < inner_x0) inner_x1 = inner_x0;
            }
            if (rounded || !spans) inner_x0 = inner_x1 = span_x1;
            for (int x = span_x0; x < span_x1; x++, index++) {
                if (x == inner_x0 && inner_x1 > inner_x0) {
                    /* The interior span, then the far corner. */
                    int count = (int) (inner_x1 - inner_x0);
                    fill_interior_span(target, index, count, command->color,
                                       alpha, &memo);
                    x += count - 1;
                    index += (size_t) count - 1u;
                    continue;
                }
                unsigned coverage = has_radius
                    ? rounded_rect_coverage_quarters(
                          x, y, command->x, command->y,
                          command->width, command->height, corner_radii)
                    : 4u;
                if (coverage == 0) continue;
                if (rounded
                    && !point_in_rounded_clips(target->rounded_clips,
                                               target->rounded_clip_count,
                                               x, y)) continue;
                blend_surface_at_index(
                    target, index, command->color,
                    (alpha * coverage + 2u) / 4u);
            }
        }
        return;
    }
    if (command->type == DRAW_STROKE_RECT) {
        rasterize_stroke_rect(cache, target, command, x0, y0, x1, y1);
        return;
    }
    if (command->type == DRAW_IMAGE) {
        rasterize_image(cache, target, command);
        return;
    }
    if (draw_command_face(cache->layout, command) != NULL) {
        if (draw_command_text_shadow_blur(command) != 0) {
            rasterize_blurred_text_shadow(cache, target, command);
        } else {
            rasterize_truetype_text(cache, target, command);
            rasterize_text_underline(cache, target, command);
        }
        return;
    }
    int fallback_scale = draw_command_text_scale(command);
    if (fallback_scale > TILEFINCH_BITMAP_FONT_SCALE_LIMIT) {
        fallback_scale = TILEFINCH_BITMAP_FONT_SCALE_LIMIT;
    }
    if (fallback_scale <= 0) return;
    unsigned fallback_rotation = draw_command_rotation_quadrants(command);
    int fallback_source_width = (fallback_rotation & 1u) != 0
        ? command->height : command->width;
    int fallback_source_height = (fallback_rotation & 1u) != 0
        ? command->width : command->height;
    int pen_x_fixed = draw_command_text_x_fixed(command);
    for (size_t character = 0; character < command->text_length;) {
        unsigned char glyph = '?';
        size_t advance = utf8_advance(command->text + character,
                                      command->text_length - character,
                                      &glyph);
        character += advance;
        glyph = (unsigned char) draw_command_transform_codepoint(
            command, glyph, character == advance);
        if (glyph >= sizeof(font5x7) / sizeof(font5x7[0])) glyph = '?';
        int pen_x = pen_x_fixed >= 0 ? pen_x_fixed / 64
            : (int) (-((-(int64_t) pen_x_fixed + 63) / 64));
        for (int row = 0; row < 7; row++) {
            uint8_t bits = font5x7[glyph][row];
            for (int column = 0; column < 5; column++) {
                if ((bits & (1u << (4 - column))) == 0) continue;
                for (int sy = 0; sy < fallback_scale; sy++) {
                    for (int sx = 0; sx < fallback_scale; sx++) {
                        int italic_shift = draw_command_font_italic(command)
                                           ? (6 - row) * fallback_scale / 5
                                           : 0;
                        unsigned alpha = 255u * command->opacity_scale / 256u;
                        if (alpha != 0) {
                            int source_x = pen_x - command->x
                                + column * fallback_scale + sx
                                + italic_shift;
                            int source_y = row * fallback_scale + sy;
                            int draw_x = source_x, draw_y = source_y;
                            if (fallback_rotation == 1u) {
                                draw_x = fallback_source_height - 1
                                    - source_y;
                                draw_y = source_x;
                            } else if (fallback_rotation == 2u) {
                                draw_x = fallback_source_width - 1
                                    - source_x;
                                draw_y = fallback_source_height - 1
                                    - source_y;
                            } else if (fallback_rotation == 3u) {
                                draw_x = source_y;
                                draw_y = fallback_source_width - 1
                                    - source_x;
                            }
                            blend_pixel(target, command->x + draw_x,
                                        command->y + draw_y,
                                        command->color, alpha);
                        }
                    }
                }
            }
        }
        pen_x_fixed += 6 * fallback_scale * 64;
        if (character < command->text_length) {
            pen_x_fixed += draw_command_text_letter_spacing_fixed(command);
        }
    }
    rasterize_text_underline(cache, target, command);
}

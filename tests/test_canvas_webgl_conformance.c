#include "tilefinch/browser_profile.h"
#include "tilefinch/budget.h"
#include "tilefinch/budget_quickjs.h"
#include "tilefinch/browser_engine.h"
#include "tilefinch/document.h"
#include "tilefinch/font.h"
#include "tilefinch/gamepad.h"
#include "tilefinch/js_runtime.h"
#include "tilefinch/offline_library.h"
#include "offline_store_fixture.h"
#include "tilefinch/platform.h"
#include "tilefinch/resources.h"
#include "tilefinch/viewport.h"
#include "tilefinch/web_app_manifest.h"

#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../src/js_runtime_internal.h"

#define MIB (1024u * 1024u)
/* The --treadline-features realm: tight enough that a footprint regression
   shows up as a refusal. Every feature fixture peaks at about 7.0 MB live
   (2026-10-07, after the audit cleanup's named constants and tables added
   21.5 KB); 7.5 MiB keeps about 5% headroom. */
#define TREADLINE_FEATURE_REALM_BYTES (7u * MIB + MIB / 2u)

#define CHECK(condition) do {                                                \
    if (!(condition)) {                                                      \
        fprintf(stderr, "check failed at %s:%d: %s\n",                     \
                __FILE__, __LINE__, #condition);                             \
        return false;                                                        \
    }                                                                        \
} while (0)

static char *read_source(const char *relative_path, size_t *length)
{
    char path[1024];
    int written = snprintf(
        path, sizeof(path), "%s/%s", TILEFINCH_TEST_SOURCE_DIR,
        relative_path);
    if (written < 0 || (size_t) written >= sizeof(path)) return NULL;
    FILE *file = fopen(path, "rb");
    if (file == NULL || fseek(file, 0, SEEK_END) != 0) {
        if (file != NULL) fclose(file);
        return NULL;
    }
    long end = ftell(file);
    if (end < 0 || end > 512 * 1024 || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return NULL;
    }
    char *source = malloc((size_t) end + 1u);
    if (source == NULL) {
        fclose(file);
        return NULL;
    }
    size_t read = fread(source, 1, (size_t) end, file);
    bool ok = read == (size_t) end && ferror(file) == 0;
    fclose(file);
    if (!ok) {
        free(source);
        return NULL;
    }
    source[read] = '\0';
    *length = read;
    return source;
}

static char *read_fixture(const char *name, size_t *length)
{
    char relative[256];
    int written = snprintf(
        relative, sizeof(relative),
        "tests/fixtures/canvas-webgl-games/%s", name);
    return written < 0 || (size_t) written >= sizeof(relative)
        ? NULL : read_source(relative, length);
}

static lxb_dom_node_t *find_element_id(
    lxb_dom_node_t *node, const char *wanted)
{
    for (lxb_dom_node_t *at = node; at != NULL; at = at->next) {
        size_t length = 0;
        const char *id = document_attribute(at, "id", &length);
        if (id != NULL && strlen(wanted) == length
            && memcmp(id, wanted, length) == 0) return at;
        lxb_dom_node_t *nested = find_element_id(at->first_child, wanted);
        if (nested != NULL) return nested;
    }
    return NULL;
}

static bool run_webgl_budget_refusal_ownership(void)
{
    static const char html[] =
        "<!doctype html><html><body><canvas id=probe></canvas></body></html>";
    Budget budget;
    budget_init(&budget, 4u * MIB);
    budget_install_lexbor(&budget);
    PocDocument document;
    CHECK(document_parse(&document, &budget, html, sizeof(html) - 1u, 17));
    lxb_dom_node_t *canvas = find_element_id(
        lxb_dom_interface_node(document.html), "probe");
    CHECK(canvas != NULL);
    ImageResources images = {.budget = &budget};
    size_t baseline = budget.current;
    unsigned char *pixels = NULL;
    {
        lxb_dom_node_t layers[17] = {0};
        for (unsigned i = 0; i < 17; i++) {
            CHECK(images_prepare_canvas_surface_bounded(&images, &budget,
                &layers[i], 8, 8, &pixels, 4194304, 8388608)
                == IMAGE_CANVAS_COMMIT_CREATED);
        }
        /* Retained paint commands borrow entry addresses. Reclaiming a
           detached backing layer must never shift the visible surfaces. */
        const ImageResource *visible = &images.items[1];
        for (unsigned i = 0; i < 256; i++) {
            CHECK(images_release_canvas(&images, &budget, &layers[0]));
            CHECK(visible->node == &layers[1]);
            CHECK(images_prepare_canvas_surface_bounded(&images, &budget,
                &layers[0], 8, 8, &pixels, 4194304, 8388608) == IMAGE_CANVAS_COMMIT_CREATED);
            CHECK(images.count == 17 && visible->node == &layers[1]);
        }
        for (unsigned i = 0; i < 17; i++)
            CHECK(images_release_canvas(&images, &budget, &layers[i]));
        CHECK(images.count == 0);
        /* Past the default allowance the page keeps memory for the rest. */
        CHECK(images_prepare_canvas_surface_bounded(&images, &budget,
            &layers[0], 512, 512, &pixels, 4194304, 1048576)
            == IMAGE_CANVAS_COMMIT_CREATED);
        CHECK(images_prepare_canvas_surface_bounded(&images, &budget,
            &layers[1], 512, 512, &pixels, 4194304, 1048576)
            == IMAGE_CANVAS_COMMIT_REFUSED);
        images_destroy(&images);
        CHECK(budget.current == baseline);
    }
    budget_inject_failure_after(&budget, 0);
    CHECK(images_prepare_canvas_surface(
              &images, &budget, canvas, 8, 8, &pixels)
              == IMAGE_CANVAS_COMMIT_REFUSED
          && pixels == NULL && budget.current == baseline
          && images.count == 0);
    budget_clear_failure_injection(&budget);
    CHECK(images_prepare_canvas_surface(
              &images, &budget, canvas, 8, 8, &pixels)
          == IMAGE_CANVAS_COMMIT_CREATED && pixels != NULL);
    size_t color_owned = budget.current;
    uint16_t *depth = NULL;
    budget_inject_failure_after(&budget, 0);
    CHECK(!images_prepare_canvas_depth(
              &images, &budget, canvas, 8, 8, &depth)
          && depth == NULL && budget.current == color_owned
          && images.canvas_depth[0].values == NULL
          && images.canvas_depth[1].values == NULL);
    budget_clear_failure_injection(&budget);
    uint8_t *stencil = NULL;
    CHECK(images_prepare_canvas_attachments(
              &images, &budget, canvas, 8, 8, NULL, &stencil, false)
          && stencil != NULL && stencil[63] == 0);
    stencil[12] = 17;
    size_t stencil_owned = budget.current;
    budget_inject_failure_after(&budget, 0);
    CHECK(!images_prepare_canvas_attachments(
              &images, &budget, canvas, 8, 8, &depth, NULL, false)
          && depth == NULL && budget.current == stencil_owned && stencil[12] == 17);
    budget_clear_failure_injection(&budget);
    CHECK(images_prepare_canvas_attachments(
              &images, &budget, canvas, 8, 8, &depth, &stencil, false)
          && depth != NULL && depth[63] == 0
          && stencil != NULL && stencil[12] == 17);
    depth[63] = UINT16_MAX;
    size_t both_owned = budget.current;
    CHECK(images_prepare_canvas_attachments(
              &images, &budget, canvas, 8, 8, NULL, &stencil, true)
          && stencil != NULL && stencil[12] == 0
          && depth[63] == 0 && budget.current == both_owned);
    CHECK(images_release_canvas(&images, &budget, canvas)
          && images.count == 0);
    images_destroy(&images);
    CHECK(budget.current == baseline);
    document_destroy(&document);
    CHECK(budget.current == 0
          && budget_active_allocations(&budget, NULL) == 0);
    return true;
}

/* A 2D commit used to clear canvas_opaque unconditionally, so every
   canvas frame re-read the alpha byte of every pixel to find out whether
   the fast full-screen path applied (NB-08). The commit now keeps the bit
   exact while reading only what it changed. */
static bool canvas_commit_fill(ImageResources *images, Budget *budget,
                               lxb_dom_node_t *canvas, unsigned char *pixels,
                               int width, int height, int left, int top,
                               int right, int bottom, unsigned char alpha,
                               int hole_x, int hole_y)
{
    for (int y = top; y < bottom; y++)
        for (int x = left; x < right; x++) {
            unsigned char *at = pixels + ((size_t) y * (size_t) width
                                          + (size_t) x) * 4u;
            at[0] = 0x40; at[1] = 0x80; at[2] = 0xc0;
            at[3] = x == hole_x && y == hole_y ? 0u : alpha;
        }
    return images_commit_canvas_surface(
               images, budget, canvas, pixels,
               (size_t) width * (size_t) height * 4u, width, height,
               left, top, right, bottom) != IMAGE_CANVAS_COMMIT_REFUSED;
}

static const ImageResource *canvas_record(const ImageResources *images)
{
    for (size_t i = 0; i < images->count; i++)
        if (images->items[i].is_canvas) return &images->items[i];
    return NULL;
}

static bool run_canvas_commit_opacity(void)
{
    static const char html[] =
        "<!doctype html><html><body><canvas id=probe></canvas></body></html>";
    Budget budget;
    budget_init(&budget, 4u * MIB);
    budget_install_lexbor(&budget);
    PocDocument document;
    CHECK(document_parse(&document, &budget, html, sizeof(html) - 1u, 17));
    lxb_dom_node_t *canvas = find_element_id(
        lxb_dom_interface_node(document.html), "probe");
    CHECK(canvas != NULL);
    ImageResources images = {.budget = &budget};
    static unsigned char pixels[16 * 16 * 4];
    memset(pixels, 0, sizeof(pixels));
    size_t scanned = images_test_canvas_alpha_scan_pixels();
#define SCANNED_SINCE() (images_test_canvas_alpha_scan_pixels() - scanned)
    /* A fresh surface committed in part is transparent elsewhere: no scan. */
    CHECK(canvas_commit_fill(&images, &budget, canvas, pixels, 8, 8,
                             0, 0, 4, 4, 255, -1, -1)
          && !canvas_record(&images)->canvas_opaque && SCANNED_SINCE() == 0);
    /* Fully opaque, then small opaque updates: one scan of the rectangle. */
    scanned = images_test_canvas_alpha_scan_pixels();
    CHECK(canvas_commit_fill(&images, &budget, canvas, pixels, 8, 8,
                             0, 0, 8, 8, 255, -1, -1)
          && canvas_record(&images)->canvas_opaque && SCANNED_SINCE() == 64);
    scanned = images_test_canvas_alpha_scan_pixels();
    CHECK(canvas_commit_fill(&images, &budget, canvas, pixels, 8, 8,
                             1, 1, 3, 3, 255, -1, -1)
          && canvas_record(&images)->canvas_opaque && SCANNED_SINCE() == 4);
    /* A translucent pixel in the rectangle clears it, scanning at most the
       rectangle; a commit elsewhere then needs no scan at all. */
    scanned = images_test_canvas_alpha_scan_pixels();
    CHECK(canvas_commit_fill(&images, &budget, canvas, pixels, 8, 8,
                             4, 4, 6, 6, 255, 5, 5)
          && !canvas_record(&images)->canvas_opaque && SCANNED_SINCE() <= 4);
    scanned = images_test_canvas_alpha_scan_pixels();
    CHECK(canvas_commit_fill(&images, &budget, canvas, pixels, 8, 8,
                             0, 0, 2, 2, 255, -1, -1)
          && !canvas_record(&images)->canvas_opaque && SCANNED_SINCE() == 0);
    /* Covering that pixel with opaque paint makes the canvas opaque again. */
    scanned = images_test_canvas_alpha_scan_pixels();
    CHECK(canvas_commit_fill(&images, &budget, canvas, pixels, 8, 8,
                             4, 4, 6, 6, 255, -1, -1)
          && canvas_record(&images)->canvas_opaque
          && SCANNED_SINCE() == 4 + 64);
    /* Any translucent pixel in a full commit; a resized surface. */
    CHECK(canvas_commit_fill(&images, &budget, canvas, pixels, 8, 8,
                             0, 0, 8, 8, 255, 7, 0)
          && !canvas_record(&images)->canvas_opaque);
    CHECK(canvas_commit_fill(&images, &budget, canvas, pixels, 8, 8,
                             0, 0, 8, 8, 254, -1, -1)
          && !canvas_record(&images)->canvas_opaque);
    CHECK(canvas_commit_fill(&images, &budget, canvas, pixels, 16, 16,
                             0, 0, 16, 16, 255, -1, -1)
          && canvas_record(&images)->canvas_opaque);
    CHECK(canvas_commit_fill(&images, &budget, canvas, pixels, 8, 16,
                             0, 1, 8, 16, 255, -1, -1)
          && !canvas_record(&images)->canvas_opaque);
#undef SCANNED_SINCE
    images_destroy(&images);
    document_destroy(&document);
    CHECK(budget.current == 0
          && budget_active_allocations(&budget, NULL) == 0);
    return true;
}

static bool run_webgl_cache_epoch_admission(void)
{
    DomBridge realm_a = {0}, realm_b = {0};
    CHECK(js_webgl_realm_epoch_advance(&realm_a));
    CHECK(js_webgl_realm_epoch_advance(&realm_b));
    CHECK(realm_a.webgl_realm_epoch_high != realm_b.webgl_realm_epoch_high
          || realm_a.webgl_realm_epoch_low != realm_b.webgl_realm_epoch_low);

    ScriptWebglCacheAdmission cache = {0};
    bool reset = false;
    const int64_t repeated_canvas_handle = INT64_C(0x0000000100000001);
    uint32_t retained_pixel = 0;
    const uint32_t realm_a_pixel = UINT32_C(0xff112233);
    const uint32_t realm_b_pixel = UINT32_C(0xffaabbcc);
    CHECK(script_runtime_webgl_cache_admit(
        &cache, realm_a.webgl_realm_epoch_high,
        realm_a.webgl_realm_epoch_low, repeated_canvas_handle, &reset));
    CHECK(reset && cache.cached_entries == 0 && cache.cached_bytes == 0);
    retained_pixel = realm_a_pixel;
    cache.cached_entries = 1;
    cache.cached_bytes = sizeof(retained_pixel);

    CHECK(script_runtime_webgl_cache_admit(
        &cache, realm_a.webgl_realm_epoch_high,
        realm_a.webgl_realm_epoch_low, repeated_canvas_handle, &reset));
    CHECK(!reset && retained_pixel == realm_a_pixel);
    CHECK(script_runtime_webgl_cache_admit(
        &cache, realm_a.webgl_realm_epoch_high,
        realm_a.webgl_realm_epoch_low, repeated_canvas_handle + 1, &reset));
    CHECK(reset && cache.cached_entries == 0 && cache.cached_bytes == 0);
    CHECK(script_runtime_webgl_cache_admit(
        &cache, realm_a.webgl_realm_epoch_high,
        realm_a.webgl_realm_epoch_low, repeated_canvas_handle, &reset));
    CHECK(reset);
    cache.cached_entries = 1;
    cache.cached_bytes = sizeof(retained_pixel);

    /* Realm B deliberately reuses every page-controlled texture key.  The
       native epoch must force the upload before those keys are consulted. */
    CHECK(script_runtime_webgl_cache_admit(
        &cache, realm_b.webgl_realm_epoch_high,
        realm_b.webgl_realm_epoch_low, repeated_canvas_handle, &reset));
    CHECK(reset && cache.cached_entries == 0 && cache.cached_bytes == 0);
    retained_pixel = realm_b_pixel;
    cache.cached_entries = 1;
    cache.cached_bytes = sizeof(retained_pixel);
    CHECK(retained_pixel == realm_b_pixel);

    uint32_t prior_high = realm_b.webgl_realm_epoch_high;
    uint32_t prior_low = realm_b.webgl_realm_epoch_low;
    CHECK(js_webgl_realm_epoch_advance(&realm_b));
    CHECK(prior_high != realm_b.webgl_realm_epoch_high
          || prior_low != realm_b.webgl_realm_epoch_low);
    CHECK(script_runtime_webgl_cache_admit(
        &cache, realm_b.webgl_realm_epoch_high,
        realm_b.webgl_realm_epoch_low, repeated_canvas_handle, &reset));
    CHECK(reset);
    CHECK(!script_runtime_webgl_cache_admit(
        &cache, 0u, 0u, repeated_canvas_handle, &reset));
    return true;
}

/* The GE texture cache used to empty itself whenever cached entries plus
   the frame's texture count exceeded eight, so a steady scene with five to
   eight textures re-uploaded all of them every frame (NB-07). */
static size_t texture_cache_frame(ScriptWebglTextureCache *cache,
                                  size_t capacity,
                                  const ScriptWebglTextureKey *keys,
                                  size_t count, size_t *uploaded_bytes,
                                  bool *reset, bool *placed)
{
    size_t slots[SCRIPT_WEBGL_TEXTURE_CACHE_ENTRY_LIMIT];
    bool upload[SCRIPT_WEBGL_TEXTURE_CACHE_ENTRY_LIMIT];
    *placed = script_runtime_webgl_texture_cache_place(
        cache, capacity, keys, count, slots, upload, reset);
    size_t uploads = 0;
    *uploaded_bytes = 0;
    if (!*placed) return 0;
    for (size_t i = 0; i < count; i++) {
        const ScriptWebglTextureCacheEntry *entry =
            &cache->entries[slots[i]];
        if (!entry->valid || entry->key.identifier != keys[i].identifier
            || entry->offset > capacity
            || entry->key.bytes > capacity - entry->offset) {
            *placed = false;
            return 0;
        }
        /* No two textures of one frame may share EDRAM bytes. */
        for (size_t j = 0; j < i; j++) {
            const ScriptWebglTextureCacheEntry *other =
                &cache->entries[slots[j]];
            if (slots[j] != slots[i]
                && entry->offset < other->offset + other->key.bytes
                && other->offset < entry->offset + entry->key.bytes) {
                *placed = false;
                return 0;
            }
        }
        if (upload[i]) {
            uploads++;
            *uploaded_bytes += entry->key.bytes;
        }
    }
    return uploads;
}

static bool run_webgl_texture_cache_policy(void)
{
    ScriptWebglTextureKey keys[10];
    for (size_t i = 0; i < 10u; i++)
        keys[i] = (ScriptWebglTextureKey) {
            .identifier = (uint32_t) i + 1u, .generation = 1u,
            .width = 64, .height = 64, .bytes = 64u * 64u * 4u };
    const size_t unit = 64u * 64u * 4u;
    ScriptWebglTextureCache cache = {0};
    size_t bytes = 0;
    bool reset = false, placed = false;
    /* Five and eight steady textures: one upload each, then none. */
    for (size_t steady = 5; steady <= 8; steady += 3) {
        memset(&cache, 0, sizeof(cache));
        CHECK(texture_cache_frame(&cache, 8u * unit, keys, steady, &bytes,
                                  &reset, &placed) == steady
              && placed && !reset && bytes == steady * unit);
        for (int frame = 0; frame < 3; frame++)
            CHECK(texture_cache_frame(&cache, 8u * unit, keys, steady,
                                      &bytes, &reset, &placed) == 0
                  && placed && !reset && bytes == 0);
    }
    /* A changed generation is a new texture; only it is uploaded. */
    ScriptWebglTextureKey changed[5];
    memcpy(changed, keys, sizeof(changed));
    changed[2].generation = 2u;
    CHECK(texture_cache_frame(&cache, 8u * unit, changed, 5, &bytes,
                              &reset, &placed) == 1
          && placed && !reset && bytes == unit);
    /* Room for six: the least recently used texture the frame does not
       use is evicted, never one it does. */
    memset(&cache, 0, sizeof(cache));
    const size_t six = 6u * unit;
    CHECK(texture_cache_frame(&cache, six, keys, 6, &bytes, &reset,
                              &placed) == 6 && placed);
    ScriptWebglTextureKey later[6] = {
        keys[1], keys[2], keys[3], keys[4], keys[5], keys[6] };
    CHECK(texture_cache_frame(&cache, six, later, 6, &bytes, &reset,
                              &placed) == 1
          && placed && !reset && bytes == unit);
    ScriptWebglTextureKey back[6] = {
        keys[0], keys[2], keys[3], keys[4], keys[5], keys[6] };
    /* keys[1] is now the oldest unused entry, so keys[0] takes its place. */
    CHECK(texture_cache_frame(&cache, six, back, 6, &bytes, &reset,
                              &placed) == 1
          && placed && !reset);
    CHECK(texture_cache_frame(&cache, six, later + 1, 5, &bytes, &reset,
                              &placed) == 0 && placed);
    /* A larger texture that no single gap fits evicts unused neighbours
       until one does; the frame's own textures keep their places. */
    memset(&cache, 0, sizeof(cache));
    CHECK(texture_cache_frame(&cache, six, keys, 6, &bytes, &reset,
                              &placed) == 6 && placed);
    ScriptWebglTextureKey wide = {
        .identifier = 99u, .generation = 1u, .width = 128, .height = 64,
        .bytes = 2u * unit };
    ScriptWebglTextureKey with_wide[3] = { keys[0], keys[1], wide };
    CHECK(texture_cache_frame(&cache, six, with_wide, 3, &bytes, &reset,
                              &placed) == 1
          && placed && !reset && bytes == 2u * unit);
    /* When only a repack fits (the frame's textures fragment the window),
       the cache is repacked; when nothing fits, the frame is refused. */
    memset(&cache, 0, sizeof(cache));
    CHECK(texture_cache_frame(&cache, 3u * unit, keys, 3, &bytes, &reset,
                              &placed) == 3 && placed);
    ScriptWebglTextureKey fragmented[2] = { keys[1], wide };
    CHECK(texture_cache_frame(&cache, 3u * unit, fragmented, 2, &bytes,
                              &reset, &placed) == 2
          && placed && reset && bytes == 3u * unit);
    ScriptWebglTextureKey too_big[2] = { wide, wide };
    too_big[1].identifier = 100u;
    CHECK(texture_cache_frame(&cache, 3u * unit, too_big, 2, &bytes,
                              &reset, &placed) == 0 && !placed);
    for (size_t entry = 0; entry < SCRIPT_WEBGL_TEXTURE_CACHE_ENTRY_LIMIT;
         entry++) CHECK(!cache.entries[entry].valid);
    CHECK(!script_runtime_webgl_texture_cache_place(
        &cache, 8u * unit, keys, 9, (size_t[9]) {0}, (bool[9]) {0},
        &reset));
    /* Duplicate textures in one frame share one upload. */
    memset(&cache, 0, sizeof(cache));
    ScriptWebglTextureKey twice[2] = { keys[0], keys[0] };
    CHECK(texture_cache_frame(&cache, 8u * unit, twice, 2, &bytes, &reset,
                              &placed) == 1 && placed && bytes == unit);
    return true;
}

/* A lit draw's index span is kept with its geometry record and recalled
   only while the record and its exact signature survive: the index
   buffer's identity words are in the signature, so any write to it (or
   another buffer bound) misses, and replacement, abandonment or a realm or
   canvas change forgets the span. */
static bool run_webgl_geometry_cache_lit_layout(void)
{
    ScriptWebglGeometryCacheState cache = {0};
    ScriptWebglGeometryCacheSignature lit = {{0}}, written = {{0}};
    lit.words[0] = 21u;
    lit.words[1] = 5u; /* index buffer id */
    lit.words[2] = 2u; /* its content generation */
    written = lit;
    written.words[2] = 3u;
    uint32_t base = 0, vertices = 0, indices = 0;
    size_t slot = SIZE_MAX;
    bool hit = false, reset = false;
    CHECK(!script_runtime_webgl_geometry_cache_lit_layout(
        &cache, 0u, 7u, 41, &lit, &base, &vertices, &indices));
    CHECK(script_runtime_webgl_geometry_cache_admit(
        &cache, 0u, 7u, 41, &lit, 1200u, &slot, &hit, &reset) && !hit);
    /* Admitted without a span: nothing to recall yet. */
    CHECK(!script_runtime_webgl_geometry_cache_lit_layout(
        &cache, 0u, 7u, 41, &lit, &base, &vertices, &indices));
    script_runtime_webgl_geometry_cache_set_lit_layout(&cache, slot, 4u, 30u,
                                                       36u);
    CHECK(script_runtime_webgl_geometry_cache_lit_layout(
        &cache, 0u, 7u, 41, &lit, &base, &vertices, &indices)
          && base == 4u && vertices == 30u && indices == 36u);
    /* The recall trusts the identity words, not the bytes: page script can
       send the same words with other indices, so each rebased index is
       checked against the recalled span (the lit build then expands the
       draw). Frame 1 [0,1,2] -> span (0, 3); frame 2 [0,1,60000]. */
    uint16_t rebased = 0;
    CHECK(script_runtime_webgl_lit_span_index(base, vertices, 4u, &rebased)
          && rebased == 0u);
    CHECK(script_runtime_webgl_lit_span_index(base, vertices, 33u, &rebased)
          && rebased == 29u);
    CHECK(!script_runtime_webgl_lit_span_index(base, vertices, 3u, &rebased));
    CHECK(!script_runtime_webgl_lit_span_index(base, vertices, 34u,
                                               &rebased));
    CHECK(script_runtime_webgl_lit_span_index(0u, 3u, 2u, &rebased)
          && rebased == 2u);
    CHECK(!script_runtime_webgl_lit_span_index(0u, 3u, 60000u, &rebased));
    CHECK(!script_runtime_webgl_lit_span_index(0u, 70000u, 66000u,
                                               &rebased));
    /* A write to the index buffer is a new generation: no span. */
    CHECK(!script_runtime_webgl_geometry_cache_lit_layout(
        &cache, 0u, 7u, 41, &written, &base, &vertices, &indices));
    /* Another realm or canvas never sees it, and admitting there resets
       the cache, span and all. */
    CHECK(!script_runtime_webgl_geometry_cache_lit_layout(
        &cache, 0u, 8u, 41, &lit, &base, &vertices, &indices));
    CHECK(!script_runtime_webgl_geometry_cache_lit_layout(
        &cache, 0u, 7u, 42, &lit, &base, &vertices, &indices));
    CHECK(script_runtime_webgl_geometry_cache_admit(
        &cache, 0u, 7u, 42, &written, 1200u, &slot, &hit, &reset) && reset);
    CHECK(script_runtime_webgl_geometry_cache_admit(
        &cache, 0u, 7u, 41, &lit, 1200u, &slot, &hit, &reset)
          && reset && !hit);
    CHECK(!script_runtime_webgl_geometry_cache_lit_layout(
        &cache, 0u, 7u, 41, &lit, &base, &vertices, &indices));
    /* An evicted record takes its span with it: fill every slot so the
       oldest (the lit record) is replaced. */
    script_runtime_webgl_geometry_cache_set_lit_layout(&cache, slot, 4u, 30u,
                                                       36u);
    for (uint32_t other = 0;
         other < SCRIPT_WEBGL_GEOMETRY_CACHE_ENTRY_LIMIT; other++) {
        ScriptWebglGeometryCacheSignature filler = {{0}};
        filler.words[0] = 100u + other;
        CHECK(script_runtime_webgl_geometry_cache_admit(
            &cache, 0u, 7u, 41, &filler, 1200u, &slot, &hit, &reset)
              && !hit);
    }
    CHECK(!script_runtime_webgl_geometry_cache_lit_layout(
        &cache, 0u, 7u, 41, &lit, &base, &vertices, &indices));
    /* Readmitting the same signature starts without a span again. */
    CHECK(script_runtime_webgl_geometry_cache_admit(
        &cache, 0u, 7u, 41, &lit, 1200u, &slot, &hit, &reset) && !hit);
    CHECK(!script_runtime_webgl_geometry_cache_lit_layout(
        &cache, 0u, 7u, 41, &lit, &base, &vertices, &indices));
    /* An invalid slot is ignored. */
    script_runtime_webgl_geometry_cache_set_lit_layout(
        &cache, SCRIPT_WEBGL_GEOMETRY_CACHE_ENTRY_LIMIT, 1u, 1u, 1u);
    return true;
}

static bool run_webgl_geometry_cache_admission(void)
{
    ScriptWebglGeometryCacheState cache = {0};
    ScriptWebglGeometryCacheSignature first = {{0}}, second = {{0}},
        third = {{0}};
    first.words[0] = 11u;
    second.words[0] = 12u;
    third.words[0] = 13u;
    size_t slot = SIZE_MAX;
    bool hit = true, reset = false;
    CHECK(script_runtime_webgl_geometry_cache_admit(
        &cache, 0u, 7u, 41, &first, 4096u,
        &slot, &hit, &reset));
    CHECK(reset && !hit && slot == 0u && cache.retained_bytes == 4096u);
    CHECK(script_runtime_webgl_geometry_cache_admit(
        &cache, 0u, 7u, 41, &first, 4096u,
        &slot, &hit, &reset));
    CHECK(!reset && hit && slot == 0u);
    CHECK(script_runtime_webgl_geometry_cache_admit(
        &cache, 0u, 7u, 41, &second, 8192u,
        &slot, &hit, &reset));
    CHECK(!reset && !hit && slot == 1u
          && cache.retained_bytes == 12288u);
    CHECK(script_runtime_webgl_geometry_cache_admit(
        &cache, 0u, 7u, 41, &third, 1024u,
        &slot, &hit, &reset));
    CHECK(!reset && !hit && slot == 2u
          && cache.retained_bytes == 13312u);
    ScriptWebglGeometryCacheSignature fourth = {{0}};
    fourth.words[0] = 4u;
    CHECK(script_runtime_webgl_geometry_cache_admit(
        &cache, 0u, 7u, 41, &fourth, 2048u,
        &slot, &hit, &reset));
    CHECK(!reset && !hit && slot == 3u
          && cache.retained_bytes == 15360u);
    /* Immutable scenery, mutable level geometry and two instanced base
       meshes must not evict one another merely by recurring in sequence. */
    CHECK(script_runtime_webgl_geometry_cache_admit(
        &cache, 0u, 7u, 41, &first, 4096u,
        &slot, &hit, &reset));
    CHECK(hit && slot == 0u);
    CHECK(script_runtime_webgl_geometry_cache_admit(
        &cache, 0u, 7u, 41, &second, 8192u,
        &slot, &hit, &reset));
    CHECK(hit && slot == 1u);
    CHECK(script_runtime_webgl_geometry_cache_admit(
        &cache, 0u, 7u, 41, &third, 1024u,
        &slot, &hit, &reset));
    CHECK(hit && slot == 2u);
    CHECK(script_runtime_webgl_geometry_cache_admit(
        &cache, 0u, 7u, 41, &fourth, 2048u,
        &slot, &hit, &reset));
    CHECK(hit && slot == 3u);
    first.words[1] = 99u; /* A buffer-generation change is a new key. */
    CHECK(script_runtime_webgl_geometry_cache_admit(
        &cache, 0u, 7u, 41, &first, 2048u,
        &slot, &hit, &reset));
    CHECK(!hit && slot == 0u && cache.retained_bytes == 13312u);
    CHECK(script_runtime_webgl_geometry_cache_admit(
        &cache, 0u, 8u, 41, &first, 2048u,
        &slot, &hit, &reset));
    CHECK(reset && !hit && slot == 0u && cache.retained_bytes == 2048u);
    CHECK(!script_runtime_webgl_geometry_cache_admit(
        &cache, 0u, 8u, 41, &first,
        SCRIPT_WEBGL_GEOMETRY_CACHE_BYTE_LIMIT + 1u,
        &slot, &hit, &reset));
    return run_webgl_geometry_cache_lit_layout();
}

/* The PSP's geometry cache keys a lit draw's retained block, and the index
   span validated for it, by the draw's wire signature. That is sound only
   while the wire's index identity (id, content generation) changes on every
   write to the bound index buffer: bufferData, bufferSubData, deleting it
   and binding another, on ordinary frames and on repeated command lists. */
static bool run_webgl_index_identity_invalidation(void)
{
    static const char html[] = "<!doctype html><html><body></body></html>";
    Budget budget;
    budget_init(&budget, 24u * MIB);
    budget_install_lexbor(&budget);
    PocDocument document;
    CHECK(document_parse(&document, &budget, html, sizeof(html) - 1u, 17));
    ViewportContext viewport;
    CHECK(viewport_context_init(&viewport, 480, 272, 480, 272));
    ScriptExecutionPolicy policy;
    CHECK(script_execution_policy_for_profile(
        SCRIPT_EXECUTION_PROFILE_PSP_REALISTIC, &policy));
    policy.slow_compile_threshold_us = UINT64_MAX;
    policy.slow_callback_threshold_us = UINT64_MAX;
    ScriptRuntimeOptions options = {
        .viewport = viewport,
        .execution_policy = policy,
        .defer_document_scripts = true
    };
    ScriptResult result;
    ScriptRuntime *runtime = script_runtime_create_configured(
        &document, &budget, 16u * MIB, 8000,
        "https://games.test/index-identity", &options, &result);
    CHECK(runtime != NULL && result.success);
    ImageResources images = {.budget = &budget};
    script_runtime_set_images(runtime, &images);
    bool evaluated = script_runtime_evaluate_diagnostic(
        runtime,
        "const canvas=document.createElement('canvas');"
        "canvas.width=4;canvas.height=4;document.body.appendChild(canvas);"
        "const gl=canvas.getContext('webgl');"
        /* Every indexed draw each flush hands the native renderer: its
           index identity words (64, 65) in the 96-word command records. */
        "const seen=[],flush=gl._flushCurrent;"
        /* through the test seam: a page's own function on the context
           does not stand in for the context's flush */
        "__tilefinchTestBrowserPatch(gl,'_flushCurrent',function(...rest){"
        "const u=this._commandWireU32;"
        "for(let i=0;i<this._commands.length;i++){const b=4+i*96;"
        "if(u[b+4]!==0)seen.push(u[b+64]+':'+u[b+65]);}"
        "return flush.apply(this,rest)});"
        "const shader=(kind,source)=>{const value=gl.createShader(kind);"
        "gl.shaderSource(value,source);gl.compileShader(value);return value};"
        "const program=gl.createProgram();"
        "gl.attachShader(program,shader(gl.VERTEX_SHADER,"
        "'attribute vec2 aPosition;void main(){gl_Position=vec4(aPosition,0.,1.);}'));"
        "gl.attachShader(program,shader(gl.FRAGMENT_SHADER,"
        "'uniform vec4 uColor;void main(){gl_FragColor=uColor;}'));"
        "gl.linkProgram(program);gl.useProgram(program);"
        "gl.uniform4f(gl.getUniformLocation(program,'uColor'),1,0,0,1);"
        "const vertices=gl.createBuffer();gl.bindBuffer(gl.ARRAY_BUFFER,vertices);"
        "gl.bufferData(gl.ARRAY_BUFFER,new Float32Array([-1,-1,1,-1,0,1,1,1]),"
        "gl.STATIC_DRAW);"
        "const position=gl.getAttribLocation(program,'aPosition');"
        "gl.vertexAttribPointer(position,2,gl.FLOAT,false,0,0);"
        "gl.enableVertexAttribArray(position);"
        "const frame=()=>{const at=seen.length;gl.clear(gl.COLOR_BUFFER_BIT);"
        "gl.drawElements(gl.TRIANGLES,3,gl.UNSIGNED_SHORT,0);gl.finish();"
        "return seen.length===at+1?seen[at]:'missing'};"
        "const first=gl.createBuffer();gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER,first);"
        "gl.bufferData(gl.ELEMENT_ARRAY_BUFFER,new Uint16Array([0,1,2]),gl.STATIC_DRAW);"
        "const k=[frame(),frame()];"
        "gl.bufferSubData(gl.ELEMENT_ARRAY_BUFFER,0,new Uint16Array([1,2,3]));"
        "k.push(frame());"
        "gl.bufferData(gl.ELEMENT_ARRAY_BUFFER,new Uint16Array([0,1,2]),gl.STATIC_DRAW);"
        "k.push(frame());"
        "gl.deleteBuffer(first);const second=gl.createBuffer();"
        "gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER,second);"
        "gl.bufferData(gl.ELEMENT_ARRAY_BUFFER,new Uint16Array([0,1,2]),gl.STATIC_DRAW);"
        "k.push(frame());"
        "const third=gl.createBuffer();gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER,third);"
        "gl.bufferData(gl.ELEMENT_ARRAY_BUFFER,new Uint16Array([0,1,2]),gl.STATIC_DRAW);"
        "k.push(frame());gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER,second);k.push(frame());"
        /* A repeated command list patches the live generation. */
        "const ext=gl.getExtension('TILEFINCH_repeated_frame_commands');"
        "ext.begin();gl.clear(gl.COLOR_BUFFER_BIT);"
        "gl.drawElements(gl.TRIANGLES,3,gl.UNSIGNED_SHORT,0);"
        "const list=ext.end(new Uint16Array([3,1]));gl.finish();"
        "const replay=()=>{const at=seen.length;ext.execute(list,new Uint16Array([3,1]));"
        "gl.finish();return seen.length>at?seen[seen.length-1]:'missing'};"
        "k.push(replay());"
        "gl.bufferSubData(gl.ELEMENT_ARRAY_BUFFER,0,new Uint16Array([3,2,1]));"
        "k.push(replay());"
        "const bad=[];const ids=k.map(v=>v.split(':').map(Number));"
        "if(k.some(v=>v==='missing'||v.split(':').some(n=>!(Number(n)>0))))bad.push('zero');"
        "if(k[0]!==k[1])bad.push('unchanged-redraw');"
        "if(ids[2][0]!==ids[0][0]||ids[2][1]===ids[1][1])bad.push('subdata');"
        "if(ids[3][0]!==ids[0][0]||ids[3][1]===ids[2][1])bad.push('data');"
        "if(ids[4][0]===ids[3][0])bad.push('delete-rebind');"
        "if(ids[5][0]===ids[4][0])bad.push('other-buffer');"
        "if(k[6]!==k[4])bad.push('rebind-same');"
        "if(ids[8][1]===ids[7][1]||ids[8][0]!==ids[7][0])bad.push('repeated-subdata');"
        "globalThis.pocSummary=bad.length?'BAD '+bad+' '+k.join(','):"
        "'INDEX-IDENTITY'",
        "<webgl-index-identity>", &result);
    if (!evaluated || strcmp(result.summary, "INDEX-IDENTITY") != 0)
        fprintf(stderr, "index identity: %s (%s)\n", result.summary,
                result.error);
    CHECK(evaluated && strcmp(result.summary, "INDEX-IDENTITY") == 0);
    script_runtime_set_images(runtime, NULL);
    script_runtime_destroy(runtime);
    images_destroy(&images);
    document_destroy(&document);
    CHECK(budget.current == 0
          && budget_active_allocations(&budget, NULL) == 0);
    return true;
}

static bool run_webgl_temporal_matrix_admission(void)
{
    float previous[16] = {0}, current[16] = {0};
    previous[0] = previous[5] = previous[10] = previous[15] = 1.0f;
    memcpy(current, previous, sizeof(current));
    bool moved = true;
    CHECK(script_runtime_webgl_temporal_matrix_admit(
        previous, current, &moved) && !moved);
    current[12] = 0.08f;
    current[1] = 0.01f;
    CHECK(script_runtime_webgl_temporal_matrix_admit(
        previous, current, &moved) && moved);
    current[12] = 0.21f;
    CHECK(!script_runtime_webgl_temporal_matrix_admit(
        previous, current, &moved) && !moved);
    current[12] = 0.0f;
    current[3] = NAN;
    CHECK(!script_runtime_webgl_temporal_matrix_admit(
        previous, current, &moved) && !moved);
    CHECK(script_runtime_webgl_temporal_geometry_admit(false, false));
    CHECK(!script_runtime_webgl_temporal_geometry_admit(true, false));
    CHECK(!script_runtime_webgl_temporal_geometry_admit(false, true));
    return true;
}

static bool run_webgl_depth_readback_policy(void)
{
    CHECK(!script_runtime_webgl_depth_readback_required(
        false, UINT32_C(0x00000100)));
    CHECK(script_runtime_webgl_depth_readback_required(
        true, UINT32_C(0x00000100)));
    CHECK(script_runtime_webgl_depth_readback_required(
        false, UINT32_C(0x00004000)));
    CHECK(script_runtime_webgl_depth_readback_required(false, 0u));
    return true;
}

static bool run_webgl_antialias_edge_policy(void)
{
    CHECK(script_runtime_webgl_antialias_edges_admit(0u, 512u));
    CHECK(!script_runtime_webgl_antialias_edges_admit(0u, 513u));
    CHECK(!script_runtime_webgl_antialias_edges_admit(500u, 13u));
    CHECK(script_runtime_webgl_antialias_edges_admit(384u, 48u));
    /* An oversized earlier mesh consumes nothing, so a later compact draw
       remains eligible instead of losing AA with the large one. */
    size_t admitted = 0u;
    if (script_runtime_webgl_antialias_edges_admit(admitted, 3072u))
        admitted += 3072u;
    CHECK(admitted == 0u);
    CHECK(script_runtime_webgl_antialias_edges_admit(admitted, 48u));
    /* Tiny moving instances must not alternate between a filled primitive
       and a line-smoothed fringe around the old two-pixel boundary. The
       three-pixel threshold retains AA for the primary ball/control shapes. */
    CHECK(!script_runtime_webgl_antialias_radius_admit(3.999f));
    CHECK(!script_runtime_webgl_antialias_radius_admit(4.001f));
    CHECK(!script_runtime_webgl_antialias_radius_admit(8.999f));
    CHECK(script_runtime_webgl_antialias_radius_admit(9.0f));
    CHECK(script_runtime_webgl_antialias_radius_admit(16.0f));
    CHECK(!script_runtime_webgl_antialias_radius_admit(NAN));
    CHECK(!script_runtime_webgl_antialias_radius_admit(INFINITY));
    return true;
}

static bool observe_canvas_game_frames(ScriptRuntime *runtime,
                                       ScriptResult *result,
                                       unsigned *frames)
{
    if (!script_runtime_evaluate_diagnostic(
            runtime,
            "globalThis.pocSummary=String("
            "globalThis.__canvasGameState?.frames"
            "??globalThis.__webglGameFrames??0)",
            "<canvas-game-frame-count>", result)) return false;
    char *end = NULL;
    unsigned long value = strtoul(result->summary, &end, 10);
    if (end == result->summary || *end != '\0' || value > 1000u) return false;
    *frames = (unsigned) value;
    return true;
}

static bool run_fixture(const char *name, const char *expected,
                        bool publish_gamepad, bool test_visibility)
{
    static const char html[] =
        "<!doctype html><html><body><canvas id=game></canvas></body></html>";
    Budget budget;
    budget_init(&budget, 24u * MIB);
    budget_install_lexbor(&budget);
    PocDocument document;
    CHECK(document_parse(&document, &budget, html, sizeof(html) - 1u, 17));
    ViewportContext viewport;
    CHECK(viewport_context_init(&viewport, 480, 272, 480, 272));
    ScriptExecutionPolicy policy;
    CHECK(script_execution_policy_for_profile(
        SCRIPT_EXECUTION_PROFILE_PSP_REALISTIC, &policy));
    policy.slow_compile_threshold_us = UINT64_MAX;
    policy.slow_callback_threshold_us = UINT64_MAX;
    ScriptRuntimeOptions options = {
        .viewport = viewport,
        .execution_policy = policy,
        .defer_document_scripts = true
    };
    ScriptResult result;
    ScriptRuntime *runtime = script_runtime_create_configured(
        &document, &budget, 16u * MIB, 8000,
        "https://games.test/fixture", &options, &result);
    CHECK(runtime != NULL && result.success);
    ImageResources images = {.budget = &budget};
    script_runtime_set_images(runtime, &images);

    if (publish_gamepad) {
        TilefinchGamepadState gamepad = {
            .axes = {INT16_MAX, 0, 0, 0},
            .timestamp_ms = 1,
            .connected = true
        };
        CHECK(script_runtime_set_gamepad_state(runtime, &gamepad));
    }
    size_t source_length = 0;
    char *source = read_fixture(name, &source_length);
    CHECK(source != NULL && source_length != 0);
    bool evaluated = script_runtime_evaluate_diagnostic(
        runtime, source, name, &result);
    free(source);
    if (!evaluated)
        fprintf(stderr, "%s evaluation failed: %s\n", name, result.error);
    CHECK(evaluated);

    if (test_visibility) {
        unsigned initial_frames = 0;
        CHECK(observe_canvas_game_frames(runtime, &result, &initial_frames)
              && initial_frames == 1u);
        CHECK(script_runtime_advance(runtime, 16, 64, &result));
        CHECK(script_runtime_advance(runtime, 16, 64, &result));
        unsigned visible_frames = 0;
        CHECK(observe_canvas_game_frames(runtime, &result, &visible_frames)
              && visible_frames == initial_frames + 2u);
        CHECK(script_runtime_set_page_visibility(runtime, false));
        for (size_t tick = 0; tick < 4; tick++)
            CHECK(script_runtime_advance(runtime, 16, 64, &result));
        unsigned hidden_frames = 0;
        CHECK(observe_canvas_game_frames(runtime, &result, &hidden_frames)
              && hidden_frames == visible_frames);
        CHECK(script_runtime_set_page_visibility(runtime, true));
    }
    for (size_t tick = 0; tick < 24
         && strcmp(result.summary, expected) != 0; tick++) {
        CHECK(script_runtime_advance(runtime, 16, 64, &result));
    }
    bool result_read = script_runtime_evaluate_diagnostic(
        runtime,
        "globalThis.pocSummary=String(globalThis.pocSummary)",
        "<fixture-result>", &result);
    if (!result_read || strcmp(result.summary, expected) != 0)
        fprintf(stderr, "%s result: %s (%s)\n", name, result.summary,
                result.error);
    CHECK(result_read && strcmp(result.summary, expected) == 0);
    if (publish_gamepad) {
        CHECK(script_runtime_evaluate_diagnostic(
                  runtime,
                  "globalThis.pocSummary=__canvasGameState.inputObserved?"
                  "'GAMEPAD-OBSERVED':'GAMEPAD-MISSED'",
                  "<fixture-gamepad-result>", &result)
              && strcmp(result.summary, "GAMEPAD-OBSERVED") == 0);
    }

    script_runtime_set_images(runtime, NULL);
    script_runtime_destroy(runtime);
    images_destroy(&images);
    document_destroy(&document);
    CHECK(budget.current == 0
          && budget_active_allocations(&budget, NULL) == 0);
    return true;
}

static bool run_bitmap_page_reserve(void)
{
    static const char html[] = "<!doctype html><body></body>";
    static const char request[] =
        "createImageBitmap(pixels,{resizeWidth:576,resizeHeight:576,"
        "resizeQuality:'pixelated'}).then(b=>{pocSummary=b.width===576?"
        "'ADMITTED':'RESCALED';b.close()},e=>{pocSummary=e.name});";
    Budget budget;
    budget_init(&budget, 12u * MIB);
    budget_install_lexbor(&budget);
    PocDocument document;
    CHECK(document_parse(&document, &budget, html, sizeof(html) - 1u, 17));
    ScriptResult result;
    ScriptRuntime *runtime = script_runtime_create(
        &document, &budget, 8u * MIB, 8000, "https://graphics.test/", &result);
    CHECK(runtime != NULL && result.success);
    CHECK(script_runtime_evaluate_diagnostic(runtime,
        "globalThis.pixels=new ImageData(2,2);void createImageBitmap",
        "<bitmap-prewarm>", &result));
    const size_t free_bytes = budget_remaining(&budget);
    const size_t remaining = 3u * MIB;
    CHECK(free_bytes > remaining);
    void *reservation = budget_malloc(&budget, free_bytes - remaining);
    CHECK(reservation != NULL);
    size_t failures = budget.failure_count;
    CHECK(script_runtime_evaluate_diagnostic(runtime, request,
                                              "<bitmap-pressure>", &result));
    CHECK(strcmp(result.summary, "QuotaExceededError") == 0
          && budget.failure_count == failures);
    budget_free(&budget, reservation);
    CHECK(script_runtime_evaluate_diagnostic(runtime, request,
                                              "<bitmap-retry>", &result));
    CHECK(strcmp(result.summary, "ADMITTED") == 0);
    CHECK(script_runtime_evaluate_diagnostic(runtime,
        "globalThis.gl=document.createElement('canvas').getContext('webgl',{stencil:true});"
        "gl.bindTexture(gl.TEXTURE_2D,gl.createTexture());"
        "createImageBitmap(pixels,{resizeWidth:576,resizeHeight:576}).then(b=>"
        "{globalThis.largeBitmap=b;pocSummary='BITMAP-READY'})",
        "<bitmap-upload-prewarm>", &result));
    CHECK(strcmp(result.summary, "BITMAP-READY") == 0);
    const size_t upload_free = budget_remaining(&budget);
    CHECK(upload_free > remaining);
    reservation = budget_malloc(&budget, upload_free - remaining);
    CHECK(reservation != NULL);
    failures = budget.failure_count;
    CHECK(script_runtime_evaluate_diagnostic(runtime,
        "gl.texImage2D(gl.TEXTURE_2D,0,gl.RGBA,gl.RGBA,gl.UNSIGNED_BYTE,largeBitmap);"
        "pocSummary=gl.getError()===gl.NO_ERROR?'SHARED':'REFUSED';",
        "<bitmap-upload-pressure>", &result));
    CHECK(strcmp(result.summary, "SHARED") == 0 && budget.failure_count == failures);
    budget_free(&budget, reservation);
    script_runtime_destroy(runtime);
    document_destroy(&document);
    CHECK(budget.current == 0);
    return true;
}

static bool run_deferred_webgl_flush(void)
{
    static const char html[] = "<!doctype html><html><body></body></html>";
    Budget budget;
    budget_init(&budget, 24u * MIB);
    budget_install_lexbor(&budget);
    PocDocument document;
    CHECK(document_parse(&document, &budget, html, sizeof(html) - 1u, 17));
    ViewportContext viewport;
    CHECK(viewport_context_init(&viewport, 480, 272, 480, 272));
    ScriptExecutionPolicy policy;
    CHECK(script_execution_policy_for_profile(
        SCRIPT_EXECUTION_PROFILE_PSP_REALISTIC, &policy));
    policy.slow_compile_threshold_us = UINT64_MAX;
    policy.slow_callback_threshold_us = UINT64_MAX;
    ScriptRuntimeOptions options = {
        .viewport = viewport,
        .execution_policy = policy,
        .defer_document_scripts = true
    };
    ScriptResult result;
    ScriptRuntime *runtime = script_runtime_create_configured(
        &document, &budget, 16u * MIB, 8000,
        "https://games.test/deferred", &options, &result);
    CHECK(runtime != NULL && result.success);

    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "const canvas=document.createElement('canvas');"
              "canvas.width=4;canvas.height=4;document.body.appendChild(canvas);"
              "globalThis.deferredGl=canvas.getContext('webgl');"
              "const shader=(kind,source)=>{const value=deferredGl.createShader(kind);"
              "deferredGl.shaderSource(value,source);deferredGl.compileShader(value);"
              "return value};const program=deferredGl.createProgram();"
              "deferredGl.attachShader(program,shader(deferredGl.VERTEX_SHADER,"
              "'attribute vec2 aPosition;void main(){gl_Position=vec4(aPosition,0.,1.);}'));"
              "deferredGl.attachShader(program,shader(deferredGl.FRAGMENT_SHADER,"
              "'uniform vec4 uColor;void main(){gl_FragColor=uColor;}'));"
              "deferredGl.linkProgram(program);deferredGl.useProgram(program);"
              "deferredGl.uniform4f(deferredGl.getUniformLocation(program,'uColor'),"
              "1,0,0,1);"
              "const buffer=deferredGl.createBuffer();"
              "deferredGl.bindBuffer(deferredGl.ARRAY_BUFFER,buffer);"
              "deferredGl.bufferData(deferredGl.ARRAY_BUFFER,"
              "new Float32Array([-1,-1,1,-1,0,1]),deferredGl.DYNAMIC_DRAW);"
              "const position=deferredGl.getAttribLocation(program,'aPosition');"
              "deferredGl.vertexAttribPointer(position,2,deferredGl.FLOAT,false,0,0);"
              "deferredGl.enableVertexAttribArray(position);"
              "deferredGl.clearColor(0,0,0,1);"
              "deferredGl.clear(deferredGl.COLOR_BUFFER_BIT);"
              "deferredGl.drawArrays(deferredGl.TRIANGLES,0,3);"
              "deferredGl.finish();"
              "deferredGl.bufferSubData(deferredGl.ARRAY_BUFFER,0,"
              "new Float32Array([8,8,9,8,8,9]));"
              "globalThis.pocSummary=!deferredGl.isContextLost()"
              "&&deferredGl.getError()===deferredGl.NO_ERROR"
              "&&__tilefinchWebGLDiagnostics.deferredFlushes>0"
              "?'WEBGL-DEFERRED':'WEBGL-DEFERRED-FAIL'",
              "<webgl-deferred>", &result)
          && strcmp(result.summary, "WEBGL-DEFERRED") == 0);

    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "const inert={kind:'clear',mask:0,color:[0,0,0,0],depth:1,"
              "scissorEnabled:false,scissor:[0,0,4,4]};"
              "while(deferredGl._queuedSources.size<32)"
              "deferredGl._enqueueCommand(inert,[new Uint8Array(1)]);"
              "deferredGl._enqueueCommand(inert,[new Uint8Array(1)]);"
              "const headBefore=deferredGl._commands.length;"
              "deferredGl._enqueueCommand(inert);"
              "deferredGl.finish();"
              "globalThis.pocSummary=!deferredGl.isContextLost()"
              "&&deferredGl.getError()===deferredGl.NO_ERROR"
              "&&headBefore===deferredGl._commands.length"
              "&&deferredGl._tailCommands.length===2"
              "?'WEBGL-DEFERRED-CAP':'WEBGL-DEFERRED-CAP-FAIL:'"
              "+deferredGl._commands.length+'|'+deferredGl._tailCommands.length"
              "+'|'+deferredGl.getError()",
              "<webgl-deferred-cap>", &result)
          && strcmp(result.summary, "WEBGL-DEFERRED-CAP") == 0);

    ImageResources images = {.budget = &budget};
    script_runtime_set_images(runtime, &images);
    bool replayed = script_runtime_evaluate_diagnostic(
              runtime,
              "deferredGl.finish();const before=new Uint8Array(4);"
              "deferredGl.readPixels(2,2,1,1,deferredGl.RGBA,"
              "deferredGl.UNSIGNED_BYTE,before);"
              "deferredGl.clear(deferredGl.COLOR_BUFFER_BIT);"
              "deferredGl.drawArrays(deferredGl.TRIANGLES,0,3);"
              "deferredGl.finish();const after=new Uint8Array(4);"
              "deferredGl.readPixels(2,2,1,1,deferredGl.RGBA,"
              "deferredGl.UNSIGNED_BYTE,after);"
              "globalThis.pocSummary=!deferredGl.isContextLost()"
              "&&before[0]>200&&before[1]<20&&before[2]<20&&before[3]===255"
              "&&after[0]<20&&after[1]<20&&after[2]<20&&after[3]===255"
              "?'WEBGL-DEFERRED-REPLAYED':'WEBGL-DEFERRED-REPLAY-FAIL:'"
              "+Array.from(before)+'|'+Array.from(after)+'|'+deferredGl.getError()",
              "<webgl-deferred-replay>", &result);
    if (!replayed || strcmp(result.summary, "WEBGL-DEFERRED-REPLAYED") != 0)
        fprintf(stderr, "deferred replay failed: %s (%s)\n",
                result.summary, result.error);
    CHECK(replayed && strcmp(result.summary, "WEBGL-DEFERRED-REPLAYED") == 0);

    CHECK(images.count != 0 && images.items[0].pixels != NULL);
    unsigned char original_pixel[4];
    memcpy(original_pixel, images.items[0].pixels, sizeof(original_pixel));
    ImageResources relocated_images = {.budget = &budget};
    script_runtime_set_images(runtime, NULL);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "deferredGl.clearColor(0,0,1,1);"
              "deferredGl.clear(deferredGl.COLOR_BUFFER_BIT);"
              "deferredGl.finish();"
              "globalThis.pocSummary=!deferredGl.isContextLost()?"
              "'WEBGL-RELOCATE-PENDING':'WEBGL-RELOCATE-FAIL'",
              "<webgl-relocate-pending>", &result)
          && strcmp(result.summary, "WEBGL-RELOCATE-PENDING") == 0);
    script_runtime_set_images(runtime, &relocated_images);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "const relocatedPixel=new Uint8Array(4);"
              "deferredGl.readPixels(0,0,1,1,deferredGl.RGBA,"
              "deferredGl.UNSIGNED_BYTE,relocatedPixel);"
              "globalThis.pocSummary=relocatedPixel[2]>200"
              "&&relocatedPixel[3]===255?'WEBGL-RELOCATED':"
              "'WEBGL-RELOCATE-FAIL:'+Array.from(relocatedPixel)",
              "<webgl-relocated>", &result)
          && strcmp(result.summary, "WEBGL-RELOCATED") == 0);
    CHECK(images.items[0].pixels != NULL
          && memcmp(images.items[0].pixels, original_pixel,
                    sizeof(original_pixel)) == 0
          && relocated_images.count != 0);

    bool static_subdata_replayed = script_runtime_evaluate_diagnostic(
              runtime,
              "const staticRepeatExt=deferredGl.getExtension("
              "'TILEFINCH_repeated_frame_commands');"
              "const staticBuffer=deferredGl.createBuffer();"
              "deferredGl.bindBuffer(deferredGl.ARRAY_BUFFER,staticBuffer);"
              "deferredGl.bufferData(deferredGl.ARRAY_BUFFER,"
              "new Float32Array([-1,-1,1,-1,0,1]),deferredGl.STATIC_DRAW);"
              "deferredGl.vertexAttribPointer(position,2,deferredGl.FLOAT,"
              "false,0,0);deferredGl.enableVertexAttribArray(position);"
              /* Warm the ordinary wire-template/source-packet path before
                 capture, matching a game that begins retaining its stable
                 frame after initial admission. */
              "deferredGl.clearColor(0,0,0,1);"
              "deferredGl.clear(deferredGl.COLOR_BUFFER_BIT);"
              "deferredGl.drawArrays(deferredGl.TRIANGLES,0,3);"
              "deferredGl.finish();staticRepeatExt.begin();"
              "deferredGl.clear(deferredGl.COLOR_BUFFER_BIT);"
              "deferredGl.drawArrays(deferredGl.TRIANGLES,0,3);"
              "const staticList=staticRepeatExt.end(new Uint16Array([3,1]));"
              "deferredGl.finish();"
              "const staticStateRevision=deferredGl._repeatedCommandStateRevision;"
              "const staticStorageRevision=deferredGl._bufferStorageRevision;"
              "const staticSourceEpoch=deferredGl._sourcePacketEpoch;"
              "deferredGl.bufferSubData(deferredGl.ARRAY_BUFFER,0,"
              "new Float32Array([8,8,9,8,8,9]));"
              "const staticQueued=staticRepeatExt.execute("
              "staticList,new Uint16Array([3,1]));deferredGl.finish();"
              "const staticAfter=new Uint8Array(4);"
              "deferredGl.readPixels(2,1,1,1,deferredGl.RGBA,"
              "deferredGl.UNSIGNED_BYTE,staticAfter);"
              "globalThis.pocSummary=staticList&&staticQueued"
              "&&deferredGl._repeatedCommandStateRevision===staticStateRevision"
              "&&staticAfter[0]<20&&staticAfter[1]<20"
              "?'WEBGL-REPEAT-STATIC-SUBDATA':"
              "'WEBGL-REPEAT-STATIC-SUBDATA-FAIL:'"
              "+staticQueued+'|'+Array.from(staticAfter)+'|'"
              "+deferredGl._repeatedCommandStateRevision+'|'"
              "+staticStateRevision+'|'+deferredGl._bufferStorageRevision+'|'"
              "+staticStorageRevision+'|'+deferredGl._sourcePacketEpoch+'|'"
              "+staticSourceEpoch+'|'+deferredGl._sourcePacketRetained",
              "<webgl-repeat-static-subdata>", &result);
    if (!static_subdata_replayed
        || strcmp(result.summary, "WEBGL-REPEAT-STATIC-SUBDATA") != 0)
        fprintf(stderr, "static subdata replay failed: %s (%s)\n",
                result.summary, result.error);
    CHECK(static_subdata_replayed
          && strcmp(result.summary, "WEBGL-REPEAT-STATIC-SUBDATA") == 0);

    /* Re-setting an unchanged clear color that is not exactly representable
       as a float (games pass literals such as .012 every frame) keeps the
       retained frame list; an actual change still invalidates it. */
    bool clear_color_kept = script_runtime_evaluate_diagnostic(
              runtime,
              "const ccExt=deferredGl.getExtension("
              "'TILEFINCH_repeated_frame_commands');"
              "deferredGl.clearColor(.012,.031,.037,1);"
              "deferredGl.clear(deferredGl.COLOR_BUFFER_BIT);"
              "deferredGl.drawArrays(deferredGl.TRIANGLES,0,3);"
              "deferredGl.finish();ccExt.begin();"
              "deferredGl.clear(deferredGl.COLOR_BUFFER_BIT);"
              "deferredGl.drawArrays(deferredGl.TRIANGLES,0,3);"
              "const ccList=ccExt.end(new Uint16Array([3,1]));"
              "deferredGl.finish();"
              "const ccRevision=deferredGl._repeatedCommandStateRevision;"
              "deferredGl.clearColor(.012,.031,.037,1);"
              "deferredGl.clearColor(0.012,0.031,0.037,1.0);"
              "const ccKept=deferredGl._repeatedCommandStateRevision"
              "===ccRevision;"
              "const ccQueued=ccExt.execute(ccList,new Uint16Array([3,1]));"
              "deferredGl.finish();"
              "deferredGl.clearColor(.5,.031,.037,1);"
              "const ccMoved=deferredGl._repeatedCommandStateRevision"
              "!==ccRevision;"
              "const ccStale=ccExt.execute(ccList,new Uint16Array([3,1]));"
              "deferredGl.finish();"
              "const ccValue=deferredGl.getParameter("
              "deferredGl.COLOR_CLEAR_VALUE);"
              "deferredGl.clearColor(0,0,0,1);"
              "globalThis.pocSummary=ccList&&ccKept&&ccQueued&&ccMoved"
              "&&!ccStale&&ccValue[0]===.5"
              "&&ccValue[1]===Math.fround(.031)"
              "?'WEBGL-CLEAR-COLOR-RETAINED':"
              "'WEBGL-CLEAR-COLOR-RETAINED-FAIL:'+!!ccList+'|'+ccKept+'|'"
              "+ccQueued+'|'+ccMoved+'|'+ccStale+'|'+Array.from(ccValue)",
              "<webgl-clear-color-retained>", &result);
    if (!clear_color_kept
        || strcmp(result.summary, "WEBGL-CLEAR-COLOR-RETAINED") != 0)
        fprintf(stderr, "clear color retention failed: %s (%s)\n",
                result.summary, result.error);
    CHECK(clear_color_kept
          && strcmp(result.summary, "WEBGL-CLEAR-COLOR-RETAINED") == 0);

    bool repeated_count_restored = script_runtime_evaluate_diagnostic(
              runtime,
              "const countExt=deferredGl.getExtension("
              "'TILEFINCH_repeated_frame_commands');"
              "const countIndices=deferredGl.createBuffer();"
              "deferredGl.bindBuffer(deferredGl.ELEMENT_ARRAY_BUFFER,countIndices);"
              "deferredGl.bufferData(deferredGl.ELEMENT_ARRAY_BUFFER,"
              "new Uint8Array([0,1,2,3,4,5]),deferredGl.STATIC_DRAW);"
              "const countVertices=new Float32Array(["
              "-1,-1,0,-1,-.5,1,0,-1,1,-1,.5,1]);"
              "const countBufferUp=deferredGl.createBuffer();"
              "deferredGl.bindBuffer(deferredGl.ARRAY_BUFFER,countBufferUp);"
              "deferredGl.bufferData(deferredGl.ARRAY_BUFFER,countVertices,"
              "deferredGl.STATIC_DRAW);"
              "deferredGl.vertexAttribPointer(position,2,deferredGl.FLOAT,"
              "false,0,0);deferredGl.enableVertexAttribArray(position);"
              "deferredGl.clearColor(0,0,0,1);"
              "deferredGl.clear(deferredGl.COLOR_BUFFER_BIT);"
              "deferredGl.drawElements(deferredGl.TRIANGLES,3,"
              "deferredGl.UNSIGNED_BYTE,0);deferredGl.finish();"
              /* Capture a three-index draw whose bounded replay may expand to
                 six. Replay patches the live wire count, then the ordinary
                 frame deliberately reuses the same plan and template slot. */
              "countExt.begin();deferredGl.clear(deferredGl.COLOR_BUFFER_BIT);"
              "deferredGl.drawElements(deferredGl.TRIANGLES,3,"
              "deferredGl.UNSIGNED_BYTE,0);"
              "const countListUp=countExt.end(new Uint16Array([6,1]));"
              "deferredGl.finish();"
              "const replayUp=countExt.execute(countListUp,"
              "new Uint16Array([6,1]));deferredGl.finish();"
              "const replayUpPixel=new Uint8Array(4);"
              "deferredGl.readPixels(3,1,1,1,deferredGl.RGBA,"
              "deferredGl.UNSIGNED_BYTE,replayUpPixel);"
              "const upHits=__tilefinchWebGLDiagnostics.commandSlotTemplateHits;"
              "deferredGl.clear(deferredGl.COLOR_BUFFER_BIT);"
              "deferredGl.drawElements(deferredGl.TRIANGLES,3,"
              "deferredGl.UNSIGNED_BYTE,0);deferredGl.finish();"
              "const ordinaryUpPixel=new Uint8Array(4);"
              "deferredGl.readPixels(3,1,1,1,deferredGl.RGBA,"
              "deferredGl.UNSIGNED_BYTE,ordinaryUpPixel);"
              "const upTemplateHit="
              "__tilefinchWebGLDiagnostics.commandSlotTemplateHits>upHits;"
              /* Use a fresh position buffer so the mirror case begins with a
                 newly admitted six-index template rather than inheriting the
                 first case's draw plan. */
              "const countBufferDown=deferredGl.createBuffer();"
              "deferredGl.bindBuffer(deferredGl.ARRAY_BUFFER,countBufferDown);"
              "deferredGl.bufferData(deferredGl.ARRAY_BUFFER,countVertices,"
              "deferredGl.STATIC_DRAW);"
              "deferredGl.vertexAttribPointer(position,2,deferredGl.FLOAT,"
              "false,0,0);deferredGl.enableVertexAttribArray(position);"
              "deferredGl.clear(deferredGl.COLOR_BUFFER_BIT);"
              "deferredGl.drawElements(deferredGl.TRIANGLES,6,"
              "deferredGl.UNSIGNED_BYTE,0);deferredGl.finish();"
              "countExt.begin();deferredGl.clear(deferredGl.COLOR_BUFFER_BIT);"
              "deferredGl.drawElements(deferredGl.TRIANGLES,6,"
              "deferredGl.UNSIGNED_BYTE,0);"
              "const countListDown=countExt.end(new Uint16Array([6,1]));"
              "deferredGl.finish();"
              "const replayDown=countExt.execute(countListDown,"
              "new Uint16Array([3,1]));deferredGl.finish();"
              "const replayDownPixel=new Uint8Array(4);"
              "deferredGl.readPixels(3,1,1,1,deferredGl.RGBA,"
              "deferredGl.UNSIGNED_BYTE,replayDownPixel);"
              "const downHits=__tilefinchWebGLDiagnostics.commandSlotTemplateHits;"
              "deferredGl.clear(deferredGl.COLOR_BUFFER_BIT);"
              "deferredGl.drawElements(deferredGl.TRIANGLES,6,"
              "deferredGl.UNSIGNED_BYTE,0);deferredGl.finish();"
              "const ordinaryDownPixel=new Uint8Array(4);"
              "deferredGl.readPixels(3,1,1,1,deferredGl.RGBA,"
              "deferredGl.UNSIGNED_BYTE,ordinaryDownPixel);"
              "const downTemplateHit="
              "__tilefinchWebGLDiagnostics.commandSlotTemplateHits>downHits;"
              "deferredGl.bindBuffer(deferredGl.ELEMENT_ARRAY_BUFFER,null);"
              "globalThis.pocSummary=countListUp&&countListDown"
              "&&replayUp&&replayDown&&upTemplateHit&&downTemplateHit"
              "&&replayUpPixel[0]>200&&ordinaryUpPixel[0]<20"
              "&&replayDownPixel[0]<20&&ordinaryDownPixel[0]>200"
              "?'WEBGL-REPEAT-COUNT-RESTORED':"
              "'WEBGL-REPEAT-COUNT-FAIL:'+replayUp+'|'"
              "+Array.from(replayUpPixel)+'|'+Array.from(ordinaryUpPixel)"
              "+'|'+replayDown+'|'+Array.from(replayDownPixel)+'|'"
              "+Array.from(ordinaryDownPixel)+'|'"
              "+upTemplateHit+'|'+downTemplateHit+'|'"
              "+deferredGl.getError()",
              "<webgl-repeat-count-restored>", &result);
    if (!repeated_count_restored
        || strcmp(result.summary, "WEBGL-REPEAT-COUNT-RESTORED") != 0)
        fprintf(stderr, "repeat count restore failed: %s (%s)\n",
                result.summary, result.error);
    CHECK(repeated_count_restored
          && strcmp(result.summary, "WEBGL-REPEAT-COUNT-RESTORED") == 0);

    bool repeated_state_hardened = script_runtime_evaluate_diagnostic(
              runtime,
              "const stateExt=deferredGl.getExtension("
              "'TILEFINCH_repeated_frame_commands');"
              "const stateQuad=deferredGl.createBuffer();"
              "deferredGl.bindBuffer(deferredGl.ELEMENT_ARRAY_BUFFER,null);"
              "deferredGl.bindBuffer(deferredGl.ARRAY_BUFFER,stateQuad);"
              "deferredGl.bufferData(deferredGl.ARRAY_BUFFER,new Float32Array(["
              "-1,-1,1,-1,-1,1,-1,1,1,-1,1,1]),deferredGl.STATIC_DRAW);"
              "deferredGl.useProgram(program);"
              "deferredGl.vertexAttribPointer(position,2,deferredGl.FLOAT,"
              "false,0,0);deferredGl.enableVertexAttribArray(position);"
              "deferredGl.uniform4f(deferredGl.getUniformLocation(program,'uColor'),"
              "1,0,0,1);deferredGl.viewport(0,0,4,4);"
              "deferredGl.clearColor(0,0,0,1);"
              "deferredGl.clear(deferredGl.COLOR_BUFFER_BIT);"
              "deferredGl.drawArrays(deferredGl.TRIANGLES,0,6);"
              "deferredGl.finish();"
              "stateExt.begin();deferredGl.clear(deferredGl.COLOR_BUFFER_BIT);"
              "deferredGl.drawArrays(deferredGl.TRIANGLES,0,6);"
              "const clearStateList=stateExt.end(new Uint16Array([6,1]));"
              "deferredGl.finish();"
              "const unchangedStateReplayed=!!clearStateList&&stateExt.execute("
              "clearStateList,new Uint16Array([6,1]));deferredGl.finish();"
              "deferredGl.clearColor(0,0,1,1);"
              "const changedClearRefused=!stateExt.execute(clearStateList,"
              "new Uint16Array([6,1]));deferredGl.finish();"
              "deferredGl.clear(deferredGl.COLOR_BUFFER_BIT);deferredGl.finish();"
              "const clearPixel=new Uint8Array(4);"
              "deferredGl.readPixels(0,0,1,1,deferredGl.RGBA,"
              "deferredGl.UNSIGNED_BYTE,clearPixel);"
              "deferredGl.clearColor(0,0,0,1);deferredGl.viewport(0,0,4,4);"
              "stateExt.begin();deferredGl.clear(deferredGl.COLOR_BUFFER_BIT);"
              "deferredGl.drawArrays(deferredGl.TRIANGLES,0,6);"
              "const viewportStateList=stateExt.end(new Uint16Array([6,1]));"
              "deferredGl.finish();deferredGl.viewport(0,0,2,4);"
              "const changedViewportRefused=!stateExt.execute(viewportStateList,"
              "new Uint16Array([6,1]));deferredGl.finish();"
              "deferredGl.clear(deferredGl.COLOR_BUFFER_BIT);"
              "deferredGl.drawArrays(deferredGl.TRIANGLES,0,6);"
              "deferredGl.finish();const viewportInside=new Uint8Array(4);"
              "const viewportOutside=new Uint8Array(4);"
              "deferredGl.readPixels(0,2,1,1,deferredGl.RGBA,"
              "deferredGl.UNSIGNED_BYTE,viewportInside);"
              "deferredGl.readPixels(3,2,1,1,deferredGl.RGBA,"
              "deferredGl.UNSIGNED_BYTE,viewportOutside);"
              "deferredGl.viewport(0,0,4,4);"
              "const matrixProgram=deferredGl.createProgram();"
              "deferredGl.attachShader(matrixProgram,shader(deferredGl.VERTEX_SHADER,"
              "'attribute vec2 aPosition;uniform mat4 uMatrix;void main(){'"
              "+'gl_Position=uMatrix*vec4(aPosition,0.,1.);}'));"
              "deferredGl.attachShader(matrixProgram,shader("
              "deferredGl.FRAGMENT_SHADER,"
              "'void main(){gl_FragColor=vec4(1.,0.,0.,1.);}'));"
              "deferredGl.linkProgram(matrixProgram);"
              "deferredGl.useProgram(matrixProgram);"
              "const matrixPosition=deferredGl.getAttribLocation("
              "matrixProgram,'aPosition');"
              "deferredGl.bindBuffer(deferredGl.ARRAY_BUFFER,stateQuad);"
              "deferredGl.vertexAttribPointer(matrixPosition,2,deferredGl.FLOAT,"
              "false,0,0);deferredGl.enableVertexAttribArray(matrixPosition);"
              "const matrixLocation=deferredGl.getUniformLocation("
              "matrixProgram,'uMatrix');const identity=new Float32Array(["
              "1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1]);"
              "const translated=new Float32Array(identity);translated[12]=.25;"
              "deferredGl.uniformMatrix4fv(matrixLocation,false,identity);"
              "deferredGl.clear(deferredGl.COLOR_BUFFER_BIT);"
              "deferredGl.drawArrays(deferredGl.TRIANGLES,0,6);"
              "deferredGl.finish();stateExt.begin();"
              "deferredGl.clear(deferredGl.COLOR_BUFFER_BIT);"
              "deferredGl.drawArrays(deferredGl.TRIANGLES,0,6);"
              "deferredGl.uniformMatrix4fv(matrixLocation,false,translated);"
              "deferredGl.drawArrays(deferredGl.TRIANGLES,0,6);"
              "const variedUniformList=stateExt.end();deferredGl.finish();"
              "deferredGl.uniformMatrix4fv(matrixLocation,false,identity);"
              "stateExt.begin();deferredGl.clear(deferredGl.COLOR_BUFFER_BIT);"
              "deferredGl.drawArrays(deferredGl.TRIANGLES,0,6);"
              "deferredGl.drawArrays(deferredGl.TRIANGLES,0,6);"
              "const stableUniformList=stateExt.end();deferredGl.finish();"
              "const stableUniformReplayed=!!stableUniformList&&stateExt.execute("
              "stableUniformList,new Uint16Array([6,1,6,1]));"
              "deferredGl.finish();"
              "const tintProgram=deferredGl.createProgram();"
              "deferredGl.attachShader(tintProgram,shader(deferredGl.VERTEX_SHADER,"
              "'attribute vec2 aPosition;attribute vec4 aColor;varying vec4 vColor;'"
              "+'void main(){vColor=aColor;gl_Position=vec4(aPosition,0.,1.);}'));"
              "deferredGl.attachShader(tintProgram,shader("
              "deferredGl.FRAGMENT_SHADER,"
              "'uniform vec4 uColor;varying vec4 vColor;'"
              "+'void main(){gl_FragColor=uColor*vColor;}'));"
              "deferredGl.linkProgram(tintProgram);deferredGl.useProgram(tintProgram);"
              "const tintPosition=deferredGl.getAttribLocation("
              "tintProgram,'aPosition');const tintColor=deferredGl.getAttribLocation("
              "tintProgram,'aColor');deferredGl.bindBuffer("
              "deferredGl.ARRAY_BUFFER,stateQuad);"
              "deferredGl.vertexAttribPointer(tintPosition,2,deferredGl.FLOAT,"
              "false,0,0);deferredGl.enableVertexAttribArray(tintPosition);"
              "deferredGl.disableVertexAttribArray(tintColor);"
              "deferredGl.vertexAttrib4f(tintColor,.5,.25,1,1);"
              "deferredGl.uniform4f(deferredGl.getUniformLocation("
              "tintProgram,'uColor'),1,1,1,1);"
              "deferredGl.clear(deferredGl.COLOR_BUFFER_BIT);"
              "deferredGl.drawArrays(deferredGl.TRIANGLES,0,6);"
              "deferredGl.finish();stateExt.begin();"
              "deferredGl.clear(deferredGl.COLOR_BUFFER_BIT);"
              "deferredGl.drawArrays(deferredGl.TRIANGLES,0,6);"
              "const tintList=stateExt.end(new Uint16Array([6,1]));"
              "deferredGl.finish();const ordinaryTint=new Uint8Array(4);"
              "deferredGl.readPixels(2,2,1,1,deferredGl.RGBA,"
              "deferredGl.UNSIGNED_BYTE,ordinaryTint);"
              "const tintReplayed=!!tintList&&stateExt.execute("
              "tintList,new Uint16Array([6,1]));deferredGl.finish();"
              "const replayTint=new Uint8Array(4);"
              "deferredGl.readPixels(2,2,1,1,deferredGl.RGBA,"
              "deferredGl.UNSIGNED_BYTE,replayTint);"
              "const tintMatches=tintReplayed&&ordinaryTint.every("
              "(value,index)=>Math.abs(value-replayTint[index])<=1);"
              "deferredGl.useProgram(program);"
              "deferredGl.bindBuffer(deferredGl.ARRAY_BUFFER,buffer);"
              "deferredGl.vertexAttribPointer(position,2,deferredGl.FLOAT,"
              "false,0,0);deferredGl.enableVertexAttribArray(position);"
              "deferredGl.uniform4f(deferredGl.getUniformLocation(program,'uColor'),"
              "1,0,0,1);deferredGl.clearColor(0,0,0,1);"
              "globalThis.pocSummary=unchangedStateReplayed"
              "&&changedClearRefused&&clearPixel[2]>200"
              "&&changedViewportRefused&&viewportInside[0]>200"
              "&&viewportOutside[0]<20&&variedUniformList===null"
              "&&stableUniformReplayed&&ordinaryTint[0]>120"
              "&&ordinaryTint[1]>55&&ordinaryTint[2]>245&&tintMatches"
              "?'WEBGL-REPEAT-STATE-HARDENED':"
              "'WEBGL-REPEAT-STATE-FAIL:'+unchangedStateReplayed+'|'"
              "+changedClearRefused+'|'+Array.from(clearPixel)+'|'"
              "+changedViewportRefused+'|'+Array.from(viewportInside)+'|'"
              "+Array.from(viewportOutside)+'|'+(variedUniformList===null)+'|'"
              "+stableUniformReplayed+'|'+Array.from(ordinaryTint)+'|'"
              "+Array.from(replayTint)+'|'+tintMatches+'|'"
              "+deferredGl.getError()",
              "<webgl-repeat-state-hardened>", &result);
    if (!repeated_state_hardened
        || strcmp(result.summary, "WEBGL-REPEAT-STATE-HARDENED") != 0)
        fprintf(stderr, "repeat state hardening failed: %s (%s)\n",
                result.summary, result.error);
    CHECK(repeated_state_hardened
          && strcmp(result.summary, "WEBGL-REPEAT-STATE-HARDENED") == 0);

    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "globalThis.deferredRepeatExt=deferredGl.getExtension("
              "'TILEFINCH_repeated_frame_commands');"
              "deferredGl.bindBuffer(deferredGl.ARRAY_BUFFER,buffer);"
              "deferredGl.bufferSubData(deferredGl.ARRAY_BUFFER,0,"
              "new Float32Array([-1,-1,1,-1,0,1]));"
              "deferredRepeatExt.begin();"
              "deferredGl.clear(deferredGl.COLOR_BUFFER_BIT);"
              "deferredGl.drawArrays(deferredGl.TRIANGLES,0,3);"
              "globalThis.deferredRepeatList=deferredRepeatExt.end();"
              "deferredGl.finish();"
              "globalThis.deferredRepeatCounts=new Uint16Array([3,1]);"
              "globalThis.deferredRepeatRevision="
              "deferredGl._bufferStorageRevision;"
              "globalThis.pocSummary=deferredRepeatList"
              "&&deferredRepeatList.drawCount===1"
              "?'WEBGL-REPEAT-CAPTURED':'WEBGL-REPEAT-CAPTURE-FAIL'",
              "<webgl-repeat-captured>", &result)
          && strcmp(result.summary, "WEBGL-REPEAT-CAPTURED") == 0);
    script_runtime_set_images(runtime, NULL);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "const queued=deferredRepeatExt.execute("
              "deferredRepeatList,deferredRepeatCounts);"
              "deferredGl.finish();"
              "deferredGl.bufferSubData(deferredGl.ARRAY_BUFFER,0,"
              "new Float32Array([8,8,9,8,8,9]));"
              "globalThis.pocSummary=queued"
              "&&deferredGl._bufferStorageRevision!==deferredRepeatRevision"
              "?'WEBGL-REPEAT-STORAGE-REPLACED':"
              "'WEBGL-REPEAT-STORAGE-FAIL'",
              "<webgl-repeat-storage-replaced>", &result)
          && strcmp(result.summary,
                    "WEBGL-REPEAT-STORAGE-REPLACED") == 0);
    script_runtime_set_images(runtime, &relocated_images);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "deferredGl.finish();"
              "globalThis.pocSummary=!deferredRepeatExt.execute("
              "deferredRepeatList,deferredRepeatCounts)"
              "?'WEBGL-REPEAT-STALE-REFUSED':"
              "'WEBGL-REPEAT-STALE-ACCEPTED'",
              "<webgl-repeat-stale-refused>", &result)
          && strcmp(result.summary,
                    "WEBGL-REPEAT-STALE-REFUSED") == 0);

    uint32_t restore_epoch_high = runtime->bridge.webgl_realm_epoch_high;
    uint32_t restore_epoch_low = runtime->bridge.webgl_realm_epoch_low;
    bool restore_pending = script_runtime_evaluate_diagnostic(
              runtime,
              "globalThis.restoreLost=0;globalThis.restoreDone=0;"
              "globalThis.restoreLostErrors=false;"
              "globalThis.reservationObserved=false;"
              "globalThis.restoreStayedLost=false;"
              "globalThis.oldRestoreBuffer=deferredGl.createBuffer();"
              "deferredGl.canvas.addEventListener('webglcontextlost',e=>{"
              "restoreLost++;e.preventDefault();"
              "restoreLostErrors="
              "deferredGl.getError()===deferredGl.CONTEXT_LOST_WEBGL"
              "&&deferredGl.getError()===deferredGl.NO_ERROR;"
              "const reservedContext=document.createElement('canvas')"
              ".getContext('webgl');"
              "const overLimitContext=document.createElement('canvas')"
              ".getContext('webgl');"
              "reservationObserved=!!reservedContext&&overLimitContext===null;"
              "restoreStayedLost=deferredGl.isContextLost()&&restoreDone===0;"
              "reservedContext?._lose('release reserve')});"
              "deferredGl.canvas.addEventListener('webglcontextrestored',e=>{"
              "if(e instanceof WebGLContextEvent&&e.statusMessage==='')"
              "restoreDone++});deferredGl._lose('canceled restoration test');"
              "globalThis.pocSummary=deferredGl.isContextLost()"
              "&&restoreLost===1&&restoreDone===0&&restoreLostErrors"
              "&&reservationObserved&&restoreStayedLost?"
              "'WEBGL-RESTORE-PENDING':"
              "'WEBGL-RESTORE-PENDING-FAIL:'"
              "+deferredGl.isContextLost()+'|'+restoreLost+'|'"
              "+restoreDone+'|'+restoreLostErrors+'|'"
              "+reservationObserved+'|'+restoreStayedLost",
              "<webgl-restore-pending>", &result);
    if (!restore_pending
        || strcmp(result.summary, "WEBGL-RESTORE-PENDING") != 0)
        fprintf(stderr, "restore pending failed: %s (%s)\n",
                result.summary, result.error);
    CHECK(restore_pending
          && strcmp(result.summary, "WEBGL-RESTORE-PENDING") == 0);
    CHECK(restore_epoch_high != runtime->bridge.webgl_realm_epoch_high
          || restore_epoch_low != runtime->bridge.webgl_realm_epoch_low);
    CHECK(script_runtime_advance(runtime, 0, 64, &result));
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "const sameRestore=deferredGl.canvas.getContext('webgl');"
              "globalThis.pocSummary=sameRestore===deferredGl"
              "&&!deferredGl.isContextLost()&&restoreLost===1&&restoreDone===1"
              "&&oldRestoreBuffer._deleted&&oldRestoreBuffer._data.byteLength===0"
              "&&deferredGl.createBuffer()!==null"
              "?'WEBGL-RESTORED':'WEBGL-RESTORE-FAIL'",
              "<webgl-restored>", &result)
          && strcmp(result.summary, "WEBGL-RESTORED") == 0);

    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "globalThis.invalidRestoreLost=0;"
              "globalThis.invalidRestoreDone=0;"
              "const invalidRestoreCanvas=document.createElement('canvas');"
              "globalThis.invalidRestoreGl="
              "invalidRestoreCanvas.getContext('webgl');"
              "invalidRestoreCanvas.addEventListener('webglcontextlost',e=>{"
              "invalidRestoreLost++;if(invalidRestoreLost===1){"
              "e.preventDefault();Object.defineProperty(invalidRestoreCanvas,"
              "'width',{configurable:true,value:NaN})}});"
              "invalidRestoreCanvas.addEventListener('webglcontextrestored',"
              "()=>invalidRestoreDone++);"
              "invalidRestoreGl._lose('invalid restored dimensions');"
              "globalThis.pocSummary=invalidRestoreGl.isContextLost()?"
              "'WEBGL-INVALID-RESTORE-PENDING':"
              "'WEBGL-INVALID-RESTORE-PENDING-FAIL'",
              "<webgl-invalid-restore-pending>", &result)
          && strcmp(result.summary, "WEBGL-INVALID-RESTORE-PENDING") == 0);
    CHECK(script_runtime_advance(runtime, 0, 64, &result));
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "globalThis.pocSummary=invalidRestoreGl.isContextLost()"
              "&&invalidRestoreLost===2&&invalidRestoreDone===0?"
              "'WEBGL-INVALID-RESTORE-TERMINAL':"
              "'WEBGL-INVALID-RESTORE-FAIL:'"
              "+invalidRestoreLost+'|'+invalidRestoreDone+'|'"
              "+invalidRestoreGl.isContextLost()",
              "<webgl-invalid-restore-terminal>", &result)
          && strcmp(result.summary,
                    "WEBGL-INVALID-RESTORE-TERMINAL") == 0);

    script_runtime_set_images(runtime, NULL);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "deferredGl._lose('detached bridge restoration');"
              "globalThis.pocSummary=deferredGl.isContextLost()"
              "&&deferredGl._restorePending&&deferredGl._nativeReleasePending"
              "?'WEBGL-DETACHED-LOSS':'WEBGL-DETACHED-LOSS-FAIL'",
              "<webgl-detached-loss>", &result)
          && strcmp(result.summary, "WEBGL-DETACHED-LOSS") == 0);
    CHECK(script_runtime_advance(runtime, 0, 64, &result));
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "globalThis.pocSummary=deferredGl.isContextLost()"
              "&&deferredGl._restorePending?'WEBGL-DETACHED-WAIT':"
              "'WEBGL-DETACHED-WAIT-FAIL'",
              "<webgl-detached-wait>", &result)
          && strcmp(result.summary, "WEBGL-DETACHED-WAIT") == 0);
    script_runtime_set_images(runtime, &relocated_images);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "globalThis.pocSummary=!deferredGl.isContextLost()"
              "&&!deferredGl._restorePending&&!deferredGl._nativeReleasePending"
              "?'WEBGL-REBOUND-RESTORED':'WEBGL-REBOUND-RESTORE-FAIL'",
              "<webgl-rebound-restored>", &result)
          && strcmp(result.summary, "WEBGL-REBOUND-RESTORED") == 0);
    for (size_t cycle = 0; cycle < 3u; cycle++) {
        CHECK(script_runtime_evaluate_diagnostic(
                  runtime,
                  "deferredGl._lose('repeat restoration');"
                  "globalThis.pocSummary=deferredGl.isContextLost()?"
                  "'WEBGL-REPEAT-PENDING':'WEBGL-REPEAT-LOSS-FAIL'",
                  "<webgl-repeat-loss>", &result)
              && strcmp(result.summary, "WEBGL-REPEAT-PENDING") == 0);
        CHECK(script_runtime_advance(runtime, 0, 64, &result));
        CHECK(script_runtime_evaluate_diagnostic(
                  runtime,
                  "globalThis.pocSummary=!deferredGl.isContextLost()?"
                  "'WEBGL-REPEAT-RESTORED':'WEBGL-REPEAT-RESTORE-FAIL'",
                  "<webgl-repeat-restored>", &result)
              && strcmp(result.summary, "WEBGL-REPEAT-RESTORED") == 0);
    }
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "globalThis.pocSummary=restoreLost===5&&restoreDone===5?"
              "'WEBGL-REPEAT-COUNT':'WEBGL-REPEAT-COUNT-FAIL:'"
              "+restoreLost+'|'+restoreDone",
              "<webgl-repeat-count>", &result)
          && strcmp(result.summary, "WEBGL-REPEAT-COUNT") == 0);

    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "(()=>{const abandoned=document.createElement('canvas');"
              "abandoned.getContext('webgl');})();"
              "globalThis.pocSummary=document.createElement('canvas')"
              ".getContext('webgl')===null?'WEBGL-CONTEXT-LIMIT':"
              "'WEBGL-CONTEXT-LIMIT-FAIL'",
              "<webgl-context-limit>", &result)
          && strcmp(result.summary, "WEBGL-CONTEXT-LIMIT") == 0);
    CHECK(script_runtime_advance(runtime, 0, 64, &result));
    (void) script_runtime_collect_and_trim(runtime);
    /* FinalizationRegistry cleanup is a task, not part of the following
       diagnostic script's promise checkpoint. Give collected native canvas
       storage a bounded idle turn before admitting its replacement. */
    CHECK(script_runtime_advance(runtime, 0, 64, &result));
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "globalThis.collectedReplacement=document.createElement('canvas')"
              ".getContext('webgl');globalThis.pocSummary=collectedReplacement"
              "?'WEBGL-CONTEXT-COLLECTED':'WEBGL-CONTEXT-STILL-HELD'",
              "<webgl-context-collection>", &result)
          && strcmp(result.summary, "WEBGL-CONTEXT-COLLECTED") == 0);

    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "const terminalCanvas=collectedReplacement.canvas;"
              "collectedReplacement._lose('terminal loss');"
              "const sameTerminal=terminalCanvas.getContext('webgl');"
              "globalThis.detachedCanvas=document.createElement('canvas');"
              "detachedCanvas.width=2;detachedCanvas.height=2;"
              "globalThis.detachedGl=detachedCanvas.getContext('webgl');"
              "globalThis.pocSummary=sameTerminal===collectedReplacement"
              "&&collectedReplacement.isContextLost()"
              "&&collectedReplacement.getError()"
              "===collectedReplacement.CONTEXT_LOST_WEBGL"
              "&&collectedReplacement.getError()===collectedReplacement.NO_ERROR"
              "&&detachedGl?'WEBGL-TERMINAL-RECLAIMED':"
              "'WEBGL-TERMINAL-RECLAIM-FAIL'",
              "<webgl-terminal-reclaim>", &result)
          && strcmp(result.summary, "WEBGL-TERMINAL-RECLAIMED") == 0);
    size_t mutations_before_detached = runtime->bridge.mutations == NULL
        ? 0 : runtime->bridge.mutations->count;
    bool detached_evaluated = script_runtime_evaluate_diagnostic(
              runtime,
              "detachedGl.clearColor(.1,.8,.2,1);"
              "detachedGl.clear(detachedGl.COLOR_BUFFER_BIT);detachedGl.finish();"
              "const detachedPixel=new Uint8Array(4);"
              "detachedGl.readPixels(0,0,1,1,detachedGl.RGBA,"
              "detachedGl.UNSIGNED_BYTE,detachedPixel);"
              "const sampled=document.createElement('canvas');"
              "sampled.width=2;sampled.height=2;"
              "const sampledContext=sampled.getContext('2d');"
              "sampledContext.drawImage(detachedCanvas,0,0);"
              "const sampledPixel=sampledContext.getImageData(0,0,1,1).data;"
              "globalThis.pocSummary=detachedPixel[1]>150&&detachedPixel[3]===255"
              "&&sampledPixel[1]>150&&sampledPixel[3]===255"
              "?'WEBGL-DETACHED':'WEBGL-DETACHED-FAIL:'"
              "+Array.from(detachedPixel)+'|'+Array.from(sampledPixel)+'|'"
              "+detachedGl.isContextLost()+'|'+detachedGl.getError()+'|'"
              "+detachedGl._commands.length+'|'+detachedGl._surfaceReady",
              "<webgl-detached>", &result);
    if (!detached_evaluated || strcmp(result.summary, "WEBGL-DETACHED") != 0)
        fprintf(stderr, "detached WebGL result: %s (%s)\n",
                result.summary, result.error);
    CHECK(detached_evaluated && strcmp(result.summary, "WEBGL-DETACHED") == 0);
    CHECK((runtime->bridge.mutations == NULL
           ? 0 : runtime->bridge.mutations->count)
          == mutations_before_detached);

    script_runtime_set_images(runtime, NULL);
    script_runtime_destroy(runtime);
    images_destroy(&images);
    images_destroy(&relocated_images);
    document_destroy(&document);
    CHECK(budget.current == 0
          && budget_active_allocations(&budget, NULL) == 0);
    return true;
}

/* The __tilefinch* raster natives stay callable from page script, so an
   argument whose toString(), getter or Proxy trap detaches a pixel, command
   or source buffer must not leave the native writing or reading through the
   stale pointer. ArrayBuffer.prototype.transfer() moves the storage into a
   new buffer without copying, so a stale write or read lands in a live
   buffer the script can inspect: no sanitizer is needed to see it. Each case
   has a control call proving that the same arguments do paint. */
static const char native_buffer_detach_script[] =
    "(()=>{const fails=[],W=16,H=16,f64=a=>new Float64Array(a),"
    "ink=b=>new Uint8Array(b).some(v=>v!==0),"
    "call=f=>{try{return f()}catch(error){return 'threw'}};"
    /* Paint batch, text command (R-02): toString runs after the pixel
       pointer was resolved. */
    "const text=t=>[1,t,1,13,12,0,false,false,255,255,255,255,1,1,false,1,"
    "f64([1,0,0,1,0,0]),f64([0,0,W,H]),1,f64([0])];"
    "{const px=new Uint8ClampedArray(W*H*4);"
    "call(()=>__tilefinchCanvasRasterPaintBatch(px,W,H,[text('MW')]));"
    "if(!ink(px.buffer))fails.push('text-control');}"
    "{const px=new Uint8ClampedArray(W*H*4);let moved=null;"
    "const hostile={toString(){moved=px.buffer.transfer();return 'MW'}};"
    "call(()=>__tilefinchCanvasRasterPaintBatch(px,W,H,[text(hostile)]));"
    "if(moved===null)fails.push('text-no-coercion');"
    "else if(ink(moved))fails.push('text-wrote-detached-pixels');}"
    /* Image batch (R-03): the source getter runs after the target and
       command pointers were resolved. */
    "const image=()=>f64([0,4,4,0,0,4,4,0,0,4,4,0,1,1,1,0,0,1,0,0,0,0,W,H]),"
    "source=new Uint8ClampedArray(64).fill(255);"
    "{const px=new Uint8ClampedArray(W*H*4);"
    "call(()=>__tilefinchCanvasRasterImageBatch(px,W,H,[source],image()));"
    "if(!ink(px.buffer))fails.push('image-control');}"
    "{const px=new Uint8ClampedArray(W*H*4);let moved=null;"
    "const sources={get 0(){moved=px.buffer.transfer();return source}};"
    "call(()=>__tilefinchCanvasRasterImageBatch(px,W,H,sources,image()));"
    "if(moved===null)fails.push('image-no-getter');"
    "else if(ink(moved))fails.push('image-wrote-detached-target');}"
    "{const px=new Uint8ClampedArray(W*H*4),commands=image();let moved=null;"
    "const sources={get 0(){moved=commands.buffer.transfer();"
    "new Float64Array(moved)[7]=8;return source}};"
    "call(()=>__tilefinchCanvasRasterImageBatch(px,W,H,sources,commands));"
    "if(moved===null)fails.push('image-commands-no-getter');"
    "else if(ink(px.buffer))fails.push('image-read-detached-commands');}"
    /* WebGL render (R-06): the source list getter runs after the command
       pointer was resolved. One clear command; a stale read would paint
       the colour written into the moved storage. */
    "const canvas=document.createElement('canvas');canvas.width=4;"
    "canvas.height=4;document.body.appendChild(canvas);"
    "const handle=canvas.__handle,"
    "wire=color=>{const u=new Uint32Array(100),f=new Float32Array(u.buffer);"
    "u[0]=0x54465743;u[1]=5;u[2]=96;u[3]=1;u[4]=0;u[5]=0x4000;"
    "f.set(color,6);f[10]=1;u[43]=0;return u},"
    "textures=()=>new Uint32Array([0x54465754,5,9,0]),"
    "pixel=()=>{const shot=__tilefinchWebGLSnapshot(handle);"
    "return shot?Array.from(new Uint8Array(shot.pixels,0,4)).join(','):'none'};"
    "{const r=call(()=>__tilefinchWebGLRender(handle,4,4,wire([0,1,0,1]),"
    "[],textures(),false,false));"
    "if(r!==1||pixel()!=='0,255,0,255')fails.push('webgl-control:'+r+':'+pixel());}"
    "{const commands=wire([0,0,1,1]);let moved=null;"
    "const sources={get length(){moved=commands.buffer.transfer();"
    "new Float32Array(moved)[6]=1;return 0}};"
    "const r=call(()=>__tilefinchWebGLRender(handle,4,4,commands,sources,"
    "textures(),false,false));"
    "if(moved===null)fails.push('webgl-no-getter');"
    "else if(r===1||pixel()!=='0,255,0,255')"
    "fails.push('webgl-read-detached-commands:'+r+':'+pixel());}"
    "{const early=new Uint8Array(16),list=[early];"
    "Object.defineProperty(list,1,{enumerable:true,"
    "get(){early.buffer.transfer();return new Uint8Array(4)}});"
    "const r=call(()=>__tilefinchWebGLRender(handle,4,4,wire([0,1,0,1]),"
    "list,textures(),false,false));"
    "if(!early.buffer.detached)fails.push('webgl-source-no-getter');"
    "else if(r===1)fails.push('webgl-kept-detached-source');}"
    "globalThis.pocSummary=fails.length===0?'NATIVE-DETACH-PASS'"
    ":'NATIVE-DETACH-FAIL:'+fails.join(',');})()";

typedef bool (*NativeRealmPrepare)(PocDocument *document,
                                   ImageResources *images, Budget *budget);
/* Reads the realm's document and image table after the script ran. */
typedef bool (*NativeRealmInspect)(PocDocument *document,
                                   const ImageResources *images,
                                   void *data);

/* One page realm with an image table, as the natives see it on a page:
   evaluates `script` and requires globalThis.pocSummary == `expected`
   (or, with `expected_prefix`, to start with it). */
/* Runs page script without the microtask checkpoint that ends its task, so
   the test sees the canvas as a painter would mid-task. */
static bool frame_publication_eval(ScriptRuntime *runtime, const char *source)
{
    JSValue value = JS_Eval(runtime->context, source, strlen(source),
                            "<webgl-frame-publication>", JS_EVAL_TYPE_GLOBAL);
    bool ok = !JS_IsException(value);
    if (!ok) {
        JSValue exception = JS_GetException(runtime->context);
        const char *text = JS_ToCString(runtime->context, exception);
        fprintf(stderr, "frame publication script: %s\n",
                text != NULL ? text : "?");
        JS_FreeCString(runtime->context, text);
        JS_FreeValue(runtime->context, exception);
    }
    JS_FreeValue(runtime->context, value);
    return ok;
}

static bool frame_publication_end_task(ScriptRuntime *runtime)
{
    JSContext *job_context = NULL;
    for (int jobs = 0; jobs < 64; jobs++) {
        int executed = JS_ExecutePendingJob(
            JS_GetRuntime(runtime->context), &job_context);
        if (executed < 0) return false;
        if (executed == 0) return true;
    }
    return false;
}

/* A WebGL frame flushed in parts inside one task (a buffer upload after a
   draw forces the first part out) is published only by the flush that ends
   the task. Until then the canvas shows the last complete frame, or nothing
   before the first; a frame whose last part was forced is published with
   nothing left to draw. */
typedef struct {
    const ImageResource *image;
    unsigned calls;
    bool handled, valid;
} SnapshotCopyProbe;

static bool snapshot_copy(void *opaque, unsigned char *destination,
    size_t destination_stride, const unsigned char *source,
    size_t source_stride, size_t row_bytes, size_t rows)
{
    SnapshotCopyProbe *probe = opaque;
    probe->calls++;
    probe->valid &= probe->image->canvas_frame_open
        && probe->image->canvas_held_frame == NULL;
    if (!probe->handled) return false;
    for (size_t y = 0; y < rows; y++)
        memcpy(destination + y * destination_stride,
               source + y * source_stride, row_bytes);
    return true;
}

static bool run_snapshot_copy_publication(void)
{
    static _Alignas(16) unsigned char native[512u * 4u * 272u];
    lxb_dom_node_t identity = {0};
    for (unsigned handled = 0; handled < 2; handled++) {
        for (unsigned native_source = 0; native_source < 2; native_source++) {
            Budget budget;
            budget_init(&budget, 4u * MIB);
            ImageResources images = {.budget = &budget};
            unsigned char *live = NULL;
            CHECK(images_prepare_canvas_surface(&images, &budget, &identity,
                      480, 272, &live) != IMAGE_CANVAS_COMMIT_REFUSED);
            CHECK(live != NULL);
            ImageResource *image = &images.items[0];
            for (size_t i = 0; i < 480u * 4u * 272u; i++) live[i] = (unsigned char)i;
            for (size_t i = 0; i < sizeof(native); i++) native[i] = (unsigned char)(i * 197u);
            if (native_source) CHECK(images_set_canvas_native_surface(
                &images, &identity, native, 512u * 4u, 0));
            images_canvas_frame_publish(&images, &identity);
            SnapshotCopyProbe probe = {.image = image, .handled = handled != 0, .valid = true};
            TilefinchPlatformServices services = {.context = &probe, .copy_pixel_rows = snapshot_copy};
            tilefinch_platform_set_services(&services);
            budget_inject_failure_after(&budget, 0);
            images_canvas_frame_hold(&images, &budget, &identity);
            CHECK(image->canvas_frame_open && image->canvas_held_frame == NULL
                  && probe.calls == 0);
            CHECK(images_canvas_frame_publish(&images, &identity));
            budget_clear_failure_injection(&budget);
            images_canvas_frame_hold(&images, &budget, &identity);
            CHECK(probe.calls == 1 && probe.valid && image->canvas_frame_open
                  && image->canvas_held_frame != NULL);
            const unsigned char *source = native_source ? native : live;
            size_t stride = native_source ? 512u * 4u : 480u * 4u;
            for (size_t y = 0; y < 272u; y++) CHECK(memcmp(
                image->canvas_held_frame + y * 480u * 4u,
                source + y * stride, 480u * 4u) == 0);
            unsigned char first = image->canvas_held_frame[0];
            live[0] ^= 255u; native[0] ^= 255u;
            images_canvas_frame_hold(&images, &budget, &identity);
            CHECK(probe.calls == 1 && image->canvas_held_frame[0] == first);
            CHECK(images_canvas_frame_publish(&images, &identity));
            CHECK(!image->canvas_frame_open && image->canvas_held_frame == NULL);
            tilefinch_platform_set_services(NULL);
            images_destroy(&images);
            CHECK(budget.current == 0);
        }
    }
    return true;
}

/* A page's canvases are drawn into a staging table that commit moves by
   value into the page, after which the staging storage is freed and reused.
   The native surface record must move with its resource: nothing may still
   read or clear it through the old storage. */
static bool run_native_surface_table_move(void)
{
    static _Alignas(16) unsigned char native[512u * 4u * 4u];
    lxb_dom_node_t identity[3] = {{0}};
    Budget budget;
    budget_init(&budget, 4u * MIB);
    ImageResources *staging = budget_calloc(&budget, 1, sizeof(*staging));
    CHECK(staging != NULL);
    staging->budget = &budget;
    for (size_t i = 0; i < 3u; i++) {
        unsigned char *live = NULL;
        CHECK(images_prepare_canvas_surface(staging, &budget, &identity[i],
                  480, 4, &live) != IMAGE_CANVAS_COMMIT_REFUSED);
        CHECK(live != NULL);
    }
    /* At most two canvases of a table borrow a native surface. */
    CHECK(images_set_canvas_native_surface(staging, &identity[0], native,
                                           512u * 4u, 0));
    CHECK(images_set_canvas_native_surface(staging, &identity[1], native,
                                           512u * 4u, 0));
    CHECK(!images_set_canvas_native_surface(staging, &identity[2], native,
                                            512u * 4u, 0));
    CHECK(images_set_canvas_native_surface(staging, &identity[0], native,
                                           512u * 4u, 0));
    ImageResources page = *staging;
    memset(staging, 0xa5, sizeof(*staging));
    const ImageResource *moved = NULL;
    for (size_t i = 0; i < page.count; i++)
        if (page.items[i].node == &identity[0]) moved = &page.items[i];
    CHECK(moved != NULL);
    const unsigned char *source = NULL;
    size_t stride = 0;
    CHECK(image_resource_native_canvas_source(moved, &source, &stride)
          && source == native && stride == 512u * 4u);
    CHECK(images_materialize_canvas_native_surface(&page, &identity[0]));
    CHECK(!image_resource_native_canvas_source(moved, &source, &stride));
    for (size_t i = 0; i < sizeof(*staging); i++)
        CHECK(((const unsigned char *) staging)[i] == 0xa5u);
    /* The materialized record made room for the third canvas. */
    CHECK(images_set_canvas_native_surface(&page, &identity[2], native,
                                           512u * 4u, 0));
    budget_free(&budget, staging);

    /* Commit saves the old page by value, puts the new page's table at the
       same address, then destroys the saved copy: that must leave the new
       page's records alone. */
    ImageResources previous = page;
    memset(&page, 0, sizeof(page));
    page.budget = &budget;
    lxb_dom_node_t next = {0};
    unsigned char *live = NULL;
    CHECK(images_prepare_canvas_surface(&page, &budget, &next, 480, 4,
                                        &live) != IMAGE_CANVAS_COMMIT_REFUSED);
    CHECK(images_set_canvas_native_surface(&page, &next, native, 512u * 4u,
                                           0));
    images_destroy(&previous);
    CHECK(page.count == 1u
          && image_resource_native_canvas_source(&page.items[0], &source,
                                                 &stride)
          && source == native && stride == 512u * 4u);
    images_destroy(&page);
    CHECK(budget.current == 0);
    return true;
}

static bool run_webgl_frame_publication(void)
{
    static const char html[] =
        "<!doctype html><html><body><canvas id=gl width=4 height=4></canvas>"
        "</body></html>";
    Budget budget;
    budget_init(&budget, 24u * MIB);
    budget_install_lexbor(&budget);
    PocDocument document;
    CHECK(document_parse(&document, &budget, html, sizeof(html) - 1u, 17));
    lxb_dom_node_t *canvas = find_element_id(
        lxb_dom_interface_node(document.html), "gl");
    CHECK(canvas != NULL);
    ViewportContext viewport;
    CHECK(viewport_context_init(&viewport, 480, 272, 480, 272));
    ScriptExecutionPolicy policy;
    CHECK(script_execution_policy_for_profile(
        SCRIPT_EXECUTION_PROFILE_PSP_REALISTIC, &policy));
    policy.slow_compile_threshold_us = UINT64_MAX;
    policy.slow_callback_threshold_us = UINT64_MAX;
    ScriptRuntimeOptions options = {
        .viewport = viewport, .execution_policy = policy
    };
    ScriptResult result;
    ScriptRuntime *runtime = script_runtime_create_configured(
        &document, &budget, 16u * MIB, 8000,
        "https://games.test/frames", &options, &result);
    CHECK(runtime != NULL && result.success);
    ImageResources images = {.budget = &budget};
    script_runtime_set_images(runtime, &images);
    /* First frame, in the task that sets the context up: red, then an
       upload forces it out, then green. Nothing was complete before it. */
    CHECK(frame_publication_eval(runtime,
              "const gl=document.getElementById('gl').getContext('webgl');"
              "const shader=(kind,source)=>{const value=gl.createShader(kind);"
              "gl.shaderSource(value,source);gl.compileShader(value);"
              "return value};const program=gl.createProgram();"
              "gl.attachShader(program,shader(gl.VERTEX_SHADER,"
              "'attribute vec2 aPosition;void main(){gl_Position=vec4(aPosition,0.,1.);}'));"
              "gl.attachShader(program,shader(gl.FRAGMENT_SHADER,"
              "'precision mediump float;uniform vec4 uColor;"
              "void main(){gl_FragColor=uColor;}'));"
              "gl.linkProgram(program);gl.useProgram(program);"
              "const color=gl.getUniformLocation(program,'uColor');"
              "const position=gl.getAttribLocation(program,'aPosition');"
              "const cover=new Float32Array([-1,-1,3,-1,-1,3]);"
              "const buffers=[gl.createBuffer(),gl.createBuffer()];"
              "for(const b of buffers){gl.bindBuffer(gl.ARRAY_BUFFER,b);"
              "gl.bufferData(gl.ARRAY_BUFFER,cover,gl.DYNAMIC_DRAW);}"
              "gl.enableVertexAttribArray(position);"
              "globalThis.paint=(b,r,g,bl)=>{gl.bindBuffer(gl.ARRAY_BUFFER,buffers[b]);"
              "gl.vertexAttribPointer(position,2,gl.FLOAT,false,0,0);"
              "gl.uniform4f(color,r,g,bl,1);gl.drawArrays(gl.TRIANGLES,0,3)};"
              "globalThis.upload=(b)=>{gl.bindBuffer(gl.ARRAY_BUFFER,buffers[b]);"
              "gl.bufferSubData(gl.ARRAY_BUFFER,0,cover)};"
              "gl.clearColor(0,0,0,1);gl.clear(gl.COLOR_BUFFER_BIT);"
              "paint(0,1,0,0);upload(1);paint(1,0,1,0);"));
    const ImageResource *image = images_find_node(&images, canvas);
    CHECK(image != NULL && image->is_canvas && image->pixels != NULL
          && image->canvas_frame_open && image->canvas_held_frame == NULL
          && image->pixels[0] == 255 && image->pixels[1] == 0);
    CHECK(frame_publication_end_task(runtime));
    image = images_find_node(&images, canvas);
    CHECK(image != NULL && !image->canvas_frame_open
          && image->canvas_frame_published
          && image->pixels[0] == 0 && image->pixels[1] == 255);
    /* Second frame: its forced part (blue) is drawn while the green frame
       stays shown. */
    CHECK(frame_publication_eval(
        runtime, "gl.clear(gl.COLOR_BUFFER_BIT);paint(0,0,0,1);upload(1);"
                 "paint(1,1,1,0);"));
    image = images_find_node(&images, canvas);
    CHECK(image != NULL && image->canvas_frame_open
          && image->canvas_held_frame != NULL
          && image->canvas_held_frame[0] == 0
          && image->canvas_held_frame[1] == 255
          && image->canvas_held_frame[2] == 0
          && image->pixels[2] == 255 && image->pixels[1] == 0);
    /* An image table adopted inside the task (a relayout the script's own
       geometry read started) flushes the rest without ending the frame. */
    script_runtime_set_images(runtime, &images);
    image = images_find_node(&images, canvas);
    CHECK(image != NULL && image->canvas_frame_open
          && image->canvas_held_frame != NULL
          && image->canvas_held_frame[1] == 255
          && image->pixels[0] == 255 && image->pixels[1] == 255);
    CHECK(frame_publication_end_task(runtime));
    image = images_find_node(&images, canvas);
    CHECK(image != NULL && !image->canvas_frame_open
          && image->canvas_held_frame == NULL
          && image->pixels[0] == 255 && image->pixels[1] == 255);
    /* Third frame: the forced part is all of it. */
    CHECK(frame_publication_eval(
        runtime, "gl.clear(gl.COLOR_BUFFER_BIT);paint(0,1,0,1);upload(0);"));
    image = images_find_node(&images, canvas);
    CHECK(image != NULL && image->canvas_frame_open
          && image->canvas_held_frame != NULL
          && image->canvas_held_frame[0] == 255
          && image->canvas_held_frame[1] == 255);
    CHECK(frame_publication_end_task(runtime));
    image = images_find_node(&images, canvas);
    CHECK(image != NULL && !image->canvas_frame_open
          && image->pixels[0] == 255 && image->pixels[2] == 255
          && image->pixels[1] == 0);
    /* An ordinary frame is drawn in one flush and never held. */
    CHECK(frame_publication_eval(
        runtime, "gl.clear(gl.COLOR_BUFFER_BIT);paint(1,0,1,1);"));
    image = images_find_node(&images, canvas);
    CHECK(image != NULL && !image->canvas_frame_open);
    CHECK(frame_publication_end_task(runtime));
    image = images_find_node(&images, canvas);
    CHECK(image != NULL && !image->canvas_frame_open
          && image->pixels[0] == 0 && image->pixels[1] == 255);
    script_runtime_destroy(runtime);
    images_destroy(&images);
    document_destroy(&document);
    CHECK(budget.current == 0
          && budget_active_allocations(&budget, NULL) == 0);
    return true;
}

/* Set: native realm scripts run without the interface snapshot. */
static bool native_realm_no_snapshot;

static bool run_native_realm_inspect(const char *html, const char *script,
                                     const char *label, const char *expected,
                                     bool expected_prefix,
                                     NativeRealmPrepare prepare,
                                     NativeRealmInspect inspect,
                                     void *inspect_data)
{
    Budget budget;
    budget_init(&budget, 24u * MIB);
    budget_install_lexbor(&budget);
    char sans[1024], serif[1024], italic[1024], bold[1024], serif_bold[1024];
    snprintf(sans, sizeof(sans), "%s/fonts/DejaVuSans-Latin.ttf",
             TILEFINCH_TEST_SOURCE_DIR);
    snprintf(serif, sizeof(serif), "%s/fonts/DejaVuSerif-Latin.ttf",
             TILEFINCH_TEST_SOURCE_DIR);
    snprintf(italic, sizeof(italic), "%s/fonts/DejaVuSans-Oblique-Latin.ttf",
             TILEFINCH_TEST_SOURCE_DIR);
    snprintf(bold, sizeof(bold), "%s/fonts/DejaVuSans-Bold-Latin.ttf",
             TILEFINCH_TEST_SOURCE_DIR);
    snprintf(serif_bold, sizeof(serif_bold),
             "%s/fonts/DejaVuSerif-Bold-Latin.ttf", TILEFINCH_TEST_SOURCE_DIR);
    FontSet fonts = {0};
    CHECK(font_set_load(&fonts, &budget, sans, serif, italic, bold,
                        serif_bold, NULL, NULL, 2u * MIB));
    PocDocument document;
    CHECK(document_parse(&document, &budget, html, strlen(html), 17));
    ViewportContext viewport;
    CHECK(viewport_context_init(&viewport, 480, 272, 480, 272));
    ScriptExecutionPolicy policy;
    CHECK(script_execution_policy_for_profile(
        SCRIPT_EXECUTION_PROFILE_PSP_REALISTIC, &policy));
    policy.slow_compile_threshold_us = UINT64_MAX;
    policy.slow_callback_threshold_us = UINT64_MAX;
    ScriptRuntimeOptions options = {
        .viewport = viewport,
        .execution_policy = policy,
        .fonts = &fonts,
        .interface_snapshot_disabled = native_realm_no_snapshot
    };
    ScriptResult result;
    ScriptRuntime *runtime = script_runtime_create_configured(
        &document, &budget, 16u * MIB, 8000,
        "https://games.test/detach", &options, &result);
    CHECK(runtime != NULL && result.success);
    ImageResources images = {.budget = &budget};
    if (prepare != NULL) CHECK(prepare(&document, &images, &budget));
    script_runtime_set_images(runtime, &images);
    bool evaluated = script_runtime_evaluate_diagnostic(
        runtime, script, label, &result);
    bool matched = evaluated && (expected_prefix
        ? strncmp(result.summary, expected, strlen(expected)) == 0
        : strcmp(result.summary, expected) == 0);
    if (!matched)
        fprintf(stderr, "%s: %s (%s)\n", label,
                result.summary, result.error);
    else if (expected_prefix)
        fprintf(stderr, "%s: %s\n", label, result.summary);
    CHECK(matched);
    if (inspect != NULL) CHECK(inspect(&document, &images, inspect_data));
    script_runtime_destroy(runtime);
    images_destroy(&images);
    document_destroy(&document);
    font_set_destroy(&fonts);
    CHECK(budget.current == 0
          && budget_active_allocations(&budget, NULL) == 0);
    return true;
}

static bool run_native_realm_script(const char *html, const char *script,
                                    const char *label, const char *expected,
                                    NativeRealmPrepare prepare)
{
    return run_native_realm_inspect(html, script, label, expected, false,
                                    prepare, NULL, NULL);
}

static bool inspect_small_webgl_scratch(PocDocument *document,
    const ImageResources *images, void *data)
{
    (void) document;
    BudgetCategoryStats render = images->budget->categories[BUDGET_CATEGORY_RENDER];
    const size_t maximum_allocations = *(const size_t *) data;
    printf("small WebGL packet: render allocations=%zu, peak=%zu bytes\n",
           render.allocation_count, render.peak);
    CHECK(render.allocation_count <= maximum_allocations);
    CHECK(render.peak < 4096u);
    return true;
}

static bool run_small_webgl_scratch(void)
{
    static const char html[] =
        "<!doctype html><canvas id=c width=8 height=8></canvas>";
    static const char clear[] =
        "const g=c.getContext('webgl',{stencil:true,depth:false});"
        "g.clear(g.COLOR_BUFFER_BIT);g.finish();"
        "pocSummary=g.getError()?'FAIL':'CLEAR';";
    static const char draw[] =
        "const g=c.getContext('webgl',{stencil:true,depth:false});"
        "const p=g.createProgram();"
        "for(const [kind,code] of [[g.VERTEX_SHADER,"
        "'attribute vec2 a;void main(){gl_Position=vec4(a,0.,1.);}'],"
        "[g.FRAGMENT_SHADER,'void main(){gl_FragColor=vec4(1.);}']]){"
        "const s=g.createShader(kind);g.shaderSource(s,code);g.compileShader(s);"
        "g.attachShader(p,s);}g.linkProgram(p);g.useProgram(p);"
        "g.bindBuffer(g.ARRAY_BUFFER,g.createBuffer());"
        "g.bufferData(g.ARRAY_BUFFER,new Float32Array([-1,-1,3,-1,-1,3]),g.STATIC_DRAW);"
        "const a=g.getAttribLocation(p,'a');"
        "g.enableVertexAttribArray(a);g.vertexAttribPointer(a,2,g.FLOAT,false,0,0);"
        "g.drawArrays(g.TRIANGLES,0,3);g.finish();"
        "pocSummary=g.getError()?'FAIL':'DRAW';";
    size_t clear_allocations = 1u, draw_allocations = 2u;
    return run_native_realm_inspect(html, clear, "<stencil-clear-scratch>",
               "CLEAR", false, NULL, inspect_small_webgl_scratch, &clear_allocations)
        && run_native_realm_inspect(html, draw, "<stencil-draw-scratch>",
               "DRAW", false, NULL, inspect_small_webgl_scratch, &draw_allocations);
}

static bool run_webgl_paint_boundary(void)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0}</style>"
        "<canvas id=c width=8 height=8></canvas>";
    BrowserConfig config;
    browser_config_init(&config, NULL);
    CHECK(browser_config_apply_psp_memory_profile(
        &config, BROWSER_PSP_MEMORY_REALISTIC));
    config.javascript.enabled = true;
    char error[256] = {0};
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    CHECK(engine != NULL);
    CHECK(browser_engine_commit_html(
        engine, "https://games.test/paint", html, sizeof(html) - 1u, true));
    ScriptRuntime *runtime = browser_engine_navigation(engine)->page.runtime;
    CHECK(runtime != NULL);
    ScriptResult result;
    CHECK(script_runtime_evaluate_diagnostic(runtime,
        "const g=c.getContext('webgl',{stencil:true,alpha:true});"
        "const p=new Uint8Array(4);const read=()=>{"
        "g.readPixels(4,4,1,1,g.RGBA,g.UNSIGNED_BYTE,p);return String(p)};"
        "const cp=document.createElement('canvas').getContext('2d');"
        "const snapshot=()=>{cp.clearRect(0,0,8,8);cp.drawImage(c,0,0);"
        "return String(cp.getImageData(4,4,1,1).data)};"
        "g.clearColor(1,0,0,1);g.clear(g.COLOR_BUFFER_BIT);"
        "pocSummary=read()+';'+snapshot();", "<before-paint>", &result));
    CHECK(strcmp(result.summary, "255,0,0,255;255,0,0,255") == 0);
    bool changed = false;
    CHECK(browser_engine_advance_runtime(engine, 16, 64, &changed));
    CHECK(browser_engine_render_frame(engine, NULL));
    CHECK(script_runtime_evaluate_diagnostic(runtime, "pocSummary=read()+';'+snapshot();",
        "<after-paint>", &result));
    CHECK(strcmp(result.summary, "0,0,0,0;0,0,0,0") == 0);
    CHECK(script_runtime_evaluate_diagnostic(runtime,
        "g.enable(g.SCISSOR_TEST);g.scissor(0,0,1,1);"
        "g.clearColor(0,1,0,1);g.clear(g.COLOR_BUFFER_BIT);pocSummary=read();",
        "<after-discard-scissored-draw>", &result));
    CHECK(strcmp(result.summary, "0,0,0,0") == 0);
    browser_engine_destroy(engine);
    return true;
}

static bool run_native_buffer_detach(void)
{
    return run_native_realm_script(
        "<!doctype html><html><body></body></html>",
        native_buffer_detach_script, "<native-detach>",
        "NATIVE-DETACH-PASS", NULL);
}

static const char canvas_integer_blit_script[] =
    "(()=>{const W=256,H=256,f64=a=>new Float64Array(a),"
    "seed=new Uint8ClampedArray(W*H*4),source=seed.slice();"
    "for(let y=0;y<H;y++)for(let x=0;x<W;x++){const p=(y*W+x)*4;"
    "source.set([(x*13+y*67)&255,(x+y)&255,(x-y)&255,x],p);"
    "seed.set([(x*37+y*17)&255,(x^y)&255,(x*53-y)&255,y],p);}"
    "const draw=(dst,src,op,t,clip,one,rect)=>{const a=rect||[0,0,W,H,0,0,W,H];"
    "return one?__tilefinchCanvasRasterImage(dst,W,H,src,W,H,...a,"
    "false,1,op,f64(t),f64(clip),f64([])):__tilefinchCanvasRasterImageBatch("
    "dst,W,H,[src],f64([0,W,H,...a,0,1,op,...t,...clip]));};"
    "const fails=[];"
    "for(const [op,tx,ty,clip,rect,alias] of ["
    "[17,0,0,[0,0,W,H]],[1,0,0,[0,0,W,H]],"
    "[17,-8,17,[4,8,200,205],[7,10,217,200,-4,-26,217,200]],"
    "[1,11,-4,[4,8,200,205],[7,9,217,211,0,3,217,211]],"
    "[17,0,0,[1,0,W,H],null,true]])for(const one of [false,true]){"
    "const fast=alias?new Uint8ClampedArray(seed.length+1):seed.slice();"
    "if(alias)fast.set(seed);const ref=fast.slice();"
    "const input=buf=>alias?buf.subarray(0,seed.length):source;"
    "const output=buf=>alias?buf.subarray(1):buf;"
    /* Shifting by a quarter pixel cannot change nearest sampling or
       coverage at pixel centres for these 1:1 integer rectangles. It
       forces the affine reference path, including for aliased views. */
    "const a=draw(output(fast),input(fast),op,[1,0,0,1,tx,ty],clip,one,rect),"
    "b=draw(output(ref),input(ref),op,[1,0,0,1,tx+0.25,ty+0.25],clip,one,rect);"
    "if(a!==1||b!==1)fails.push('return:'+a+':'+b);"
    "const diff=fast.findIndex((v,i)=>v!==ref[i]);"
    "if(diff!==-1)fails.push('pixel:'+op+':'+one+':'+diff);"
    "}"
    /* Keep the same sample centres but move a pixel of translation into
       the transform to force the reference path. Include a hole, two
       intersecting clips, fractional edge crossings and transparent RGB. */
    "for(const [w,h,path] of [[256,256,[]],[379,183,[]],"
    "[215,337,[2,1,18,0,0,251,0,251,250,0,250,NaN,NaN,"
    "20,20,90,20,90,80,20,80,0,8,0,0,255,255,0,255,255,0]],"
    "...[4,19].map(n=>[407,216,[4,...Array(4).fill([0,2*(5+n),1,1,200,2,"
    "223,59,225,230,154,237,...Array(n).fill([10,220]).flat()]).flat()]])]){"
    "const a=seed.slice(),b=seed.slice();"
    "for(const [dst,t] of [[a,0],[b,1]]){"
    "if(__tilefinchCanvasRasterImage(dst,W,H,source,W,H,0,0,W,H,"
    "-7-t,3,w,h,true,1,1,f64([1,0,0,1,t,0]),f64([1,0,241,206]),"
    "f64(path))!==(path.length>100?2:1))fails.push('smooth return');}"
    "if(a.some((v,i)=>v!==b[i]))fails.push('smooth:'+w);}"
    "globalThis.pocSummary=fails.length?'INTEGER-BLIT-FAIL:'+fails.join(',')"
    ":'INTEGER-BLIT-PASS';})()";

static bool run_canvas_integer_blit(void)
{
    script_runtime_canvas_image_measure(false, true);
    bool ok = run_native_realm_script(
        "<!doctype html><html><body></body></html>", canvas_integer_blit_script,
        "<integer-blit>", "INTEGER-BLIT-PASS", NULL);
    ScriptCanvasImageMetrics m = script_runtime_canvas_image_metrics();
    script_runtime_canvas_image_measure(false, false);
    CHECK(ok);
    CHECK(m.integer_commands == 15u && m.integer_pixels > 400000u
          && m.commands == 30u && m.batches == 10u && m.singles == 20u);
    return true;
}

/* Natives that build a result object must not run page code while they do
   (NB-01, NB-09). An Object.prototype setter for a result field used to run
   inside the native: for the image source it shrank the committed surface
   while the native still held the old pointer and length, and the returned
   ArrayBuffer carried 65,532 bytes from past the new four-byte block. The
   setter here records every call and shrinks the surface, so either symptom
   fails the stage. */
static const char native_result_builder_script[] =
    "(()=>{const fails=[],canvas=document.createElement('canvas');"
    "canvas.width=128;canvas.height=128;document.body.appendChild(canvas);"
    "const handle=canvas.__handle,fired=[];"
    "const commitBig=()=>__tilefinchCommitCanvasSurface(handle,128,128,"
    "new Uint8Array(128*128*4).fill(0x11),0,0,128,128);"
    "const hook=names=>{for(const name of names)"
    "Object.defineProperty(Object.prototype,name,{configurable:true,"
    "set(value){fired.push(name);"
    "__tilefinchCommitCanvasSurface(handle,1,1,new Uint8Array(4).fill(0x22),"
    "0,0,1,1);for(let i=0;i<12;i++){const extra=document.createElement("
    "'canvas');document.body.appendChild(extra);"
    "__tilefinchCommitCanvasSurface(extra.__handle,2,2,new Uint8Array(16),"
    "0,0,2,2);}"
    "Object.defineProperty(this,name,{value,writable:true,configurable:true,"
    "enumerable:true});}})},"
    "unhook=names=>{for(const name of names)delete Object.prototype[name]};"
    "const fields=['width','height','sameOrigin','pixels','ascent','descent'];"
    "const intact=(label,result)=>{if(!result){fails.push(label+'-null');"
    "return}const bytes=new Uint8Array(result.pixels);"
    "if(result.width!==128||result.height!==128||bytes.length!==128*128*4)"
    "fails.push(label+'-shape:'+result.width+'x'+result.height+':'"
    "+bytes.length);"
    "else if(bytes.some(v=>v!==0x11))fails.push(label+'-foreign-bytes');};"
    "if(!commitBig())fails.push('commit');"
    "hook(fields);let source;"
    "try{source=__tilefinchCanvasImageSource(handle)}finally{unhook(fields)}"
    "intact('image-source',source);"
    "if(fired.length)fails.push('image-source-ran:'+fired.join('/'));"
    "fired.length=0;"
    "if(!commitBig())fails.push('recommit');"
    "hook(fields);let shot;"
    "try{shot=__tilefinchWebGLSnapshot(handle)}finally{unhook(fields)}"
    "intact('snapshot',shot);"
    "if(fired.length)fails.push('snapshot-ran:'+fired.join('/'));"
    "fired.length=0;"
    "hook(fields);let metrics;"
    "try{metrics=__tilefinchCanvasMeasureText('MW',12,0,false,false)}"
    "finally{unhook(fields)}"
    "if(!metrics||!(metrics.width>0)||!(metrics.ascent>0))"
    "fails.push('measure-text-shape');"
    "if(fired.length)fails.push('measure-text-ran:'+fired.join('/'));"
    "globalThis.pocSummary=fails.length===0?'NATIVE-RESULT-PASS'"
    ":'NATIVE-RESULT-FAIL:'+fails.join(',');})()";

static bool run_native_result_builders(void)
{
    return run_native_realm_script(
        "<!doctype html><html><body></body></html>",
        native_result_builder_script, "<native-result>",
        "NATIVE-RESULT-PASS", NULL);
}

/* A no-CORS cross-origin image may be drawn, but its pixels must never
   reach page script (NB-04). The only check used to be a sameOrigin field
   canvas.js read back from a native result, which an Object.prototype
   accessor forged, and the native itself returned the pixels to any
   caller. Taint now lives in native state: natives that return a canvas's
   pixels refuse a tainted one, and every readback gate asks it. #x is
   cross-origin (0x5a), #y same-origin (0x33). */
static bool prepare_origin_images(PocDocument *document,
                                  ImageResources *images, Budget *budget)
{
    lxb_dom_node_t *root = lxb_dom_interface_node(document->html);
    const char *ids[2] = {"x", "y"};
    for (size_t i = 0; i < 2u; i++) {
        lxb_dom_node_t *node = find_element_id(root, ids[i]);
        CHECK(node != NULL);
        unsigned char *pixels = budget_malloc(budget, 4u * 4u * 4u);
        CHECK(pixels != NULL);
        for (size_t at = 0; at < 64u; at++)
            pixels[at] = (at % 4u) == 3u ? 0xffu : (i == 0 ? 0x5au : 0x33u);
        CHECK(images_adopt_decoded_surface(images, budget, node, pixels, 4, 4));
        images->items[images->count - 1u].cross_origin = i == 0;
    }
    return true;
}

static const char canvas_origin_clean_script[] =
    "(()=>{const fails=[],x=document.getElementById('x'),"
    "y=document.getElementById('y');"
    "const make=()=>{const c=document.createElement('canvas');c.width=4;"
    "c.height=4;document.body.appendChild(c);return c};"
    "const threw=f=>{try{f();return false}catch(e){"
    "return !!e&&e.name==='SecurityError'}};"
    "const unclean=v=>v===null||(v.sameOrigin===false&&!('pixels' in v));"
    "if(!unclean(__tilefinchCanvasImageSource(x.__handle)))"
    "fails.push('direct-cross-origin-pixels');"
    "if(!__tilefinchCanvasImageSource(y.__handle))"
    "fails.push('direct-same-origin-control');"
    /* Control: a same-origin draw stays readable. */
    "const clean=make(),cc=clean.getContext('2d');cc.drawImage(y,0,0);"
    "try{const d=cc.getImageData(0,0,1,1).data;"
    "if(d[0]!==0x33)fails.push('control-pixel:'+d[0])}"
    "catch(e){fails.push('control-threw:'+e)}"
    "for(const name of ['__tilefinchCanvasPrivateImageSource',"
    "'__tilefinchCanvasTaint','__tilefinchCanvasOriginClean',"
    "'__tilefinchCanvasNativeSurface','__tilefinchCanvasBitmapSurface',"
    "'__tilefinchCanvasFont','__tilefinchCanvasPngChecksum'])"
    "if(name in globalThis)fails.push('exposed:'+name);"
    /* A forged sameOrigin answer must not keep the canvas clean. */
    "Object.defineProperty(Object.prototype,'sameOrigin',{configurable:true,"
    "get(){return true},set(value){}});"
    "const a=make(),ac=a.getContext('2d');"
    "try{ac.drawImage(x,0,0)}finally{delete Object.prototype.sameOrigin}"
    "if(!threw(()=>ac.getImageData(0,0,1,1)))fails.push('getImageData');"
    "if(!threw(()=>a.toDataURL()))fails.push('toDataURL');"
    "if(!threw(()=>a.toBlob(()=>{})))fails.push('toBlob');"
    /* Its committed surface is not readable through any native. */
    "__tilefinchFlushCanvasSurfaces();__tilefinchFlushCanvasSurfaces();"
    "if(!unclean(__tilefinchCanvasImageSource(a.__handle)))"
    "fails.push('surface-image-source');"
    "if(__tilefinchWebGLSnapshot(a.__handle)!==null)"
    "fails.push('surface-snapshot');"
    "if(__tilefinchWebGLReadPixels(a.__handle,0,0,1,1,new Uint8Array(4),1)"
    "!==false)fails.push('surface-read-pixels');"
    "__tilefinchFlushCanvasSurfaces();"
    "if(!__tilefinchWebGLSnapshot(clean.__handle))"
    "fails.push('surface-control');"
    "if(globalThis.__tilefinchCanvasReadbackState?.(a))"
    "fails.push('readback-hook');"
    /* Resetting the bitmap does not make it clean again (HTML). */
    "a.width=4;if(!threw(()=>ac.getImageData(0,0,1,1)))"
    "fails.push('reset-cleared-taint');"
    /* Pattern internals stay private, and painting with one taints. */
    "const pattern=make().getContext('2d').createPattern(x,'repeat');"
    "if(!pattern)fails.push('pattern-null');"
    "else for(const key of Object.getOwnPropertyNames(pattern))"
    "fails.push('pattern-own:'+key);"
    "const b=make(),bc=b.getContext('2d');bc.fillStyle=pattern;"
    "bc.fillRect(0,0,4,4);"
    "if(!threw(()=>bc.getImageData(0,0,1,1)))fails.push('pattern-target');"
    /* A canvas-backed pattern follows its live source's taint. */
    "const src=make(),sc=src.getContext('2d');sc.fillStyle='#00f';"
    "sc.fillRect(0,0,4,4);"
    "const live=make().getContext('2d').createPattern(src,'repeat');"
    "sc.drawImage(x,0,0);"
    "const d=make(),dc=d.getContext('2d');dc.fillStyle=live;"
    "dc.fillRect(0,0,4,4);"
    "if(!threw(()=>dc.getImageData(0,0,1,1)))fails.push('live-pattern');"
    "const e=make(),ec=e.getContext('2d');ec.drawImage(a,0,0);"
    "if(!threw(()=>ec.getImageData(0,0,1,1)))fails.push('canvas-copy');"
    "globalThis.pocSummary=fails.length===0?'ORIGIN-CLEAN-PASS'"
    ":'ORIGIN-CLEAN-FAIL:'+fails.join(',');})()";

static const char canvas_coercion_taint_script[] =
    /* Argument conversion can run script after source lookup. The second
       origin check must see the newly tainted canvas, and the draw must
       name the new native store, not the old script-owned buffer. */
    "(()=>{const fails=[],x=document.getElementById('x');"
    "const make=()=>{const c=document.createElement('canvas');c.width=4;"
    "c.height=4;document.body.appendChild(c);return c};"
    "const threw=f=>{try{f();return false}catch(e){return e.name==='SecurityError'}};"
    "const unclean=v=>v===null||(v.sameOrigin===false&&!('pixels' in v));"
    "make().getContext('2d');const probe=globalThis.__tilefinchCanvasDiagnostics;"
    "for(const reference of [true,false]){"
    "if(probe)probe.referenceImageSource=reference;"
    "const s=make(),cs=s.getContext('2d'),dest=make(),cd=dest.getContext('2d');"
    "dest.id='coercion-'+reference;"
    "cs.fillStyle='#118833';cs.fillRect(0,0,4,4);"
    "cd.drawImage(s,{valueOf(){cs.drawImage(x,0,0);"
    "__tilefinchFlushCanvasSurfaces();return 0}},0);"
    "if(!threw(()=>cd.getImageData(0,0,1,1)))fails.push('coercion-taint:'+reference);"
    "__tilefinchFlushCanvasSurfaces();__tilefinchFlushCanvasSurfaces();"
    "if(!unclean(__tilefinchCanvasImageSource(dest.__handle)))"
    "fails.push('coercion-surface:'+reference);"
    "if(probe)probe.referenceImageSource=false;"
    "}"
    "globalThis.pocSummary=fails.length===0?'COERCION-TAINT-PASS'"
    ":'COERCION-TAINT-FAIL:'+fails.join(',');})()";

static bool inspect_coercion_canvas(PocDocument *document,
                                  const ImageResources *images, void *data)
{
    (void) data;
    lxb_dom_node_t *root = lxb_dom_interface_node(document->html);
    const char *ids[] = {"coercion-true", "coercion-false"};
    for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
        lxb_dom_node_t *node = find_element_id(root, ids[i]);
        CHECK(node != NULL);
        const ImageResource *image = images_find_node(images, node);
        CHECK(image != NULL && image->pixels != NULL
              && image->width == 4 && image->height == 4);
        for (size_t at = 0; at < 64u; at++)
            CHECK(image->pixels[at] == (at % 4u == 3u ? 255u : 0x5au));
    }
    return true;
}

static bool run_canvas_origin_clean(void)
{
    static const char html[] = "<!doctype html><html><body>"
        "<img id=x src=\"https://other.test/x.png\" width=4 height=4>"
        "<img id=y src=\"https://games.test/y.png\" width=4 height=4>"
        "</body></html>";
    CHECK(run_native_realm_script(html, canvas_origin_clean_script,
        "<origin-clean>", "ORIGIN-CLEAN-PASS", prepare_origin_images));
    return run_native_realm_inspect(html, canvas_coercion_taint_script,
        "<coercion-taint>", "COERCION-TAINT-PASS", false, prepare_origin_images,
        inspect_coercion_canvas, NULL);
}

/* NB-04, tainted canvases: a canvas that drew cross-origin pixels keeps
   them in native memory only, so a scene drawn tainted commits exactly
   what it commits drawn clean, every readback refuses, and no builtin a
   hostile page traps ever sees the image's bytes. #x is a 16x16 image
   with a distinctive pattern, cross-origin or not per run. */
static bool taint_scene_cross_origin;

static uint8_t taint_fixture_channel(size_t pixel, size_t channel)
{
    switch (channel) {
    case 0: return (uint8_t) ((pixel * 53u + 7u) & 255u);
    case 1: return (uint8_t) ((pixel * 97u + 131u) & 255u);
    case 2: return (uint8_t) ((pixel * 29u + 211u) & 255u);
    default: return 255u;
    }
}

static bool prepare_taint_image(PocDocument *document,
                                ImageResources *images, Budget *budget)
{
    lxb_dom_node_t *node = find_element_id(
        lxb_dom_interface_node(document->html), "x");
    CHECK(node != NULL);
    unsigned char *pixels = budget_malloc(budget, 16u * 16u * 4u);
    CHECK(pixels != NULL);
    for (size_t at = 0; at < 16u * 16u * 4u; at++)
        pixels[at] = taint_fixture_channel(at / 4u, at % 4u);
    CHECK(images_adopt_decoded_surface(images, budget, node, pixels, 16, 16));
    images->items[images->count - 1u].cross_origin = taint_scene_cross_origin;
    return true;
}

typedef struct {
    uint64_t hashes[32];
    size_t count;
    bool plain_matches;
} TaintSceneSurfaces;

/* FNV-1a of every committed canvas surface in document order; the first
   canvas holds the image alone and must equal it byte for byte. */
static void taint_collect(lxb_dom_node_t *node, const ImageResources *images,
                          TaintSceneSurfaces *surfaces)
{
    for (lxb_dom_node_t *at = node; at != NULL; at = at->next) {
        if (at->type == LXB_DOM_NODE_TYPE_ELEMENT
            && at->local_name == LXB_TAG_CANVAS && surfaces->count < 32u) {
            const ImageResource *image = images_find_node(images, at);
            uint64_t hash = UINT64_C(14695981039346656037);
            if (image != NULL && image->pixels != NULL) {
                size_t length = (size_t) image->width
                    * (size_t) image->height * 4u;
                hash ^= (uint64_t) image->width << 16 ^ image->height;
                for (size_t i = 0; i < length; i++) {
                    hash ^= image->pixels[i];
                    hash *= UINT64_C(1099511628211);
                }
                if (surfaces->count == 0u && image->width == 16
                    && image->height == 16) {
                    surfaces->plain_matches = true;
                    for (size_t i = 0; i < length; i++)
                        if (image->pixels[i]
                            != taint_fixture_channel(i / 4u, i % 4u))
                            surfaces->plain_matches = false;
                }
            }
            surfaces->hashes[surfaces->count++] = hash;
        }
        taint_collect(at->first_child, images, surfaces);
    }
}

static bool taint_inspect(PocDocument *document,
                          const ImageResources *images, void *data)
{
    TaintSceneSurfaces *surfaces = data;
    memset(surfaces, 0, sizeof(*surfaces));
    taint_collect(lxb_dom_interface_node(document->html), images, surfaces);
    return true;
}

static const char taint_scene_html[] =
    "<!doctype html><html><body>"
    "<img id=x src=\"https://other.test/x.png\" width=16 height=16>"
    "</body></html>";

static bool run_author_canvas_font(void)
{
    static const char html[] = "<!doctype html><body></body>";
    static const char prefix[] = "(async()=>{const hex='";
    static const char suffix[] = "';const bytes=new Uint8Array(hex.length/2);"
        "for(let i=0;i<bytes.length;i++)bytes[i]=parseInt(hex.slice(i*2,i*2+2),16);"
        "const fs=document.fonts,initial=fs.ready;"
        "const face=new FontFace('Canvas Fixture',bytes);fs.add(face);"
        "const active=fs.ready;let ready=false;active.then(()=>{ready=true});"
        "if(active===initial||active!==fs.ready||fs.status!=='loading')throw Error('font set did not enter loading');"
        "await Promise.resolve();if(ready)throw Error('fonts.ready resolved before load');"
        "await face.loaded;if(await active!==fs||fs.status!=='loaded')throw Error('font set did not settle');"
        "const broken=new FontFace('Invalid Fixture',new Uint8Array(16));"
        "const error=broken.loaded.catch(e=>e.name);fs.add(broken);"
        "const failed=fs.ready;if(failed===active||fs.status!=='loading')throw Error('font set did not rearm');"
        "if(await error!=='NetworkError'||await failed!==fs)throw Error('failed load stranded fonts.ready');"
        "fs.delete(broken);"
        "const unobserved=new FontFace('Unobserved Fixture','invalid source');"
        "fs.add(unobserved);const before=fs.ready;"
        "try{await fs.load('24px Unobserved Fixture')}catch(e){"
        "if(e.name!=='NetworkError')throw e;}"
        "if(fs.ready===before||await fs.ready!==fs)throw Error('unobserved font load did not rearm ready');"
        "fs.delete(unobserved);const finished=fs.ready;fs.add(unobserved);"
        "if(fs.ready!==finished)throw Error('adding a settled face rearmed ready');"
        "fs.delete(unobserved);"
        "const bold=new FontFace('Canvas Fixture','invalid source',{weight:'700'});"
        "const italic=new FontFace('Canvas Fixture','invalid source',{style:'italic'});"
        "fs.add(bold);fs.add(italic);"
        "if(!fs.check('400 24px Canvas Fixture'))throw Error('regular check selected an unused face');"
        "if(fs.check('700 24px Canvas Fixture')||"
        "fs.check('italic 24px Canvas Fixture'))throw Error('check ignored the requested face');"
        "const loaded=await fs.load('400 24px Canvas Fixture');"
        "if(loaded.length!==1||loaded[0]!==face||bold.status!=='unloaded'||italic.status!=='unloaded')"
        "throw Error('regular load selected an unused face');"
        "fs.delete(bold);fs.delete(italic);"
        "const c=document.createElement('canvas').getContext('2d');"
        "c.font='24px sans-serif';const fallback=c.measureText('MMMM iiii').width;"
        "c.font='24px Canvas Fixture';const author=c.measureText('MMMM iiii').width;"
        "const paint=general=>{const canvas=document.createElement('canvas');"
        "canvas.width=60;canvas.height=42;const x=canvas.getContext('2d');"
        "if(general){x.moveTo(0,0);x.lineTo(25,0);x.lineTo(60,0);"
        "x.lineTo(60,42);x.lineTo(0,42);x.closePath();x.clip();}"
        "x.font='24px Canvas Fixture';x.setTransform(1.5,0,0,1.25,-2.125,1.25);"
        "x.fillStyle='#427c10';x.fillText('SW',0.25,22,26);"
        "x.fillStyle='#ae43d0';x.fillText('S',7.4,18);"
        "return x.getImageData(0,0,60,42).data;};"
        "const mapped=paint(false),scalar=paint(true);"
        "const same=mapped.some((v,i)=>(i&3)===3&&v>0&&v<255)"
        "&&mapped.every((v,i)=>v===scalar[i]);"
        "document.fonts.delete(face);const after=c.measureText('MMMM iiii').width;"
        "pocSummary=(same&&author!==fallback&&after===fallback&&face.status==='loaded')"
        "?'AUTHOR-FONT-OK':`FONT-FAIL ${fallback}/${author}/${after} paint=${same}`;"
        "})().catch(e=>{pocSummary=String(e)});";
    static const char policy_suffix[] = "';const bytes=new Uint8Array(hex.length/2);"
        "for(let i=0;i<bytes.length;i++)bytes[i]=parseInt(hex.slice(i*2,i*2+2),16);"
        "const face=new FontFace('Policy Fixture',bytes);document.fonts.add(face);"
        "try{await face.loaded;pocSummary='LOADED'}catch(e){pocSummary=e.name}"
        "globalThis.fontPolicyProbe=()=>new FontFace('Fresh Fixture',bytes);"
        "globalThis.fontPolicyMeasure=()=>{const c=document.createElement('canvas').getContext('2d');"
        "c.font='24px sans-serif';const fallback=c.measureText('MMMM iiii').width;"
        "c.font='24px Policy Fixture';return c.measureText('MMMM iiii').width===fallback};"
        "})();";
    FILE *font = fopen(TILEFINCH_TEST_SOURCE_DIR "/fonts/DejaVuSerif-Latin.ttf", "rb");
    CHECK(font != NULL);
    const size_t maximum = 128u * 1024u;
    char *source = malloc(sizeof(prefix) + maximum * 2u
        + sizeof(suffix) + sizeof(policy_suffix));
    if (source == NULL) { fclose(font); return false; }
    memcpy(source, prefix, sizeof(prefix) - 1u);
    char *out = source + sizeof(prefix) - 1u;
    const char digits[] = "0123456789abcdef";
    for (size_t at = 0; at < maximum; at++) {
        int byte = fgetc(font);
        if (byte == EOF) break;
        *out++ = digits[(unsigned) byte >> 4u];
        *out++ = digits[(unsigned) byte & 15u];
    }
    bool complete = feof(font) != 0 && ferror(font) == 0;
    fclose(font);
    memcpy(out, suffix, sizeof(suffix));
    bool ok = complete && run_native_realm_script(html, source,
        "<author-canvas-font>", "AUTHOR-FONT-OK", NULL);
    if (ok) {
        memcpy(out, policy_suffix, sizeof(policy_suffix));
        BrowserConfig config;
        browser_config_init(&config, NULL);
        config.javascript.enabled = true;
        CHECK(browser_config_apply_psp_memory_profile(
            &config, BROWSER_PSP_MEMORY_REALISTIC));
        config.resources.web_font_mode = WEB_FONTS_ON;
        char error[256] = {0};
        BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
        CHECK(engine != NULL);
        CHECK(browser_engine_commit_html(engine, "https://games.test/fonts",
            html, sizeof(html) - 1u, true));
        ScriptRuntime *runtime = browser_engine_navigation(engine)->page.runtime;
        CHECK(runtime != NULL);
        ScriptResult result;
        CHECK(script_runtime_evaluate_diagnostic(runtime, source,
            "<author-font-on>", &result) && strcmp(result.summary, "LOADED") == 0);
        CHECK(script_runtime_evaluate_diagnostic(runtime,
            "pocSummary=String(fontPolicyMeasure());", "<author-font-measure>", &result)
            && strcmp(result.summary, "false") == 0);
        CHECK(browser_engine_set_web_font_mode(engine, WEB_FONTS_SMART));
        NavigationSession *nav = browser_engine_navigation(engine);
        CHECK(!nav->page.web_font_pressure_fallback);
        CHECK(script_runtime_evaluate_diagnostic(runtime,
            "pocSummary=String(fontPolicyMeasure());", "<author-font-smart>", &result)
            && strcmp(result.summary, "false") == 0);
        /* Model a completed pressure fallback after optional storage was
           returned, so the live reserve test alone would now admit fonts. */
        nav->page.web_font_pressure_fallback = true;
        CHECK(script_runtime_evaluate_diagnostic(runtime,
            "const p=fontPolicyProbe();p.loaded.then(()=>{pocSummary='UNEXPECTED'},"
            "e=>{pocSummary=e.name+':'+fontPolicyMeasure()});", "<author-font-smart-latched>", &result)
            && strcmp(result.summary, "NetworkError:true") == 0);
        CHECK(browser_engine_commit_html(engine, "https://games.test/fonts-revisit",
            html, sizeof(html) - 1u, true));
        runtime = nav->page.runtime;
        CHECK(!nav->page.web_font_pressure_fallback && runtime != NULL
            && script_runtime_evaluate_diagnostic(runtime, source,
                "<author-font-smart-revisit>", &result) && strcmp(result.summary, "LOADED") == 0);
        CHECK(browser_engine_set_web_font_mode(engine, WEB_FONTS_OFF));
        CHECK(script_runtime_evaluate_diagnostic(runtime,
            "const b=fontPolicyProbe();b.loaded.then(()=>{pocSummary='UNEXPECTED'},"
            "e=>{pocSummary=e.name+':'+fontPolicyMeasure()});", "<author-font-off>", &result)
            && strcmp(result.summary, "NetworkError:true") == 0);
        /* A fresh document must use the same setting; with its FontFace
           registered from the beginning, no previously decoded data exists. */
        CHECK(browser_engine_commit_html(engine, "https://games.test/fonts-off",
            html, sizeof(html) - 1u, true));
        runtime = browser_engine_navigation(engine)->page.runtime;
        CHECK(runtime != NULL && script_runtime_evaluate_diagnostic(runtime,
            source, "<new-page-author-font-off>", &result)
            && strcmp(result.summary, "NetworkError") == 0);
        browser_engine_destroy(engine);
    }
    free(source);
    return ok;
}

#include "suites/variable_font_fixture.inc"

static bool run_weighted_canvas_font(void)
{
    static const char prefix[] = "(async()=>{const hex='";
    static const char suffix[] = "';const bytes=new Uint8Array(hex.length/2);"
        "for(let i=0;i<bytes.length;i++)bytes[i]=parseInt(hex.slice(i*2,i*2+2),16);"
        "const add=async weight=>{const face=new FontFace('Weighted Fixture',bytes,{weight});"
        "await face.loaded;document.fonts.add(face);return face};"
        "const face=await add('400 700');const canvas=document.createElement('canvas');"
        "canvas.width=96;canvas.height=40;const c=canvas.getContext('2d');"
        "const draw=weight=>{c.clearRect(0,0,96,40);c.font=weight+' 32px Weighted Fixture';"
        "const width=c.measureText('AV').width;c.fillText('AV',0,30);"
        "const pixels=c.getImageData(0,0,96,40).data;let ink=0;"
        "for(let i=3;i<pixels.length;i+=4)ink+=pixels[i];return [width,ink]};"
        "const [regular,lightInk]=draw(400),[semibold,mediumInk]=draw(600),"
        "[heavy,heavyInk]=draw(700);document.fonts.delete(face);"
        "await add('700');await add('600');const [matched,matchedInk]=draw(500);"
        "pocSummary=heavy>regular&&heavyInk>lightInk&&matched===semibold&&matchedInk===mediumInk"
        "?'WEIGHTS-OK':`WEIGHTS-FAIL ${regular}/${semibold}/${heavy}/${matched} "
        "${lightInk}/${mediumInk}/${heavyInk}/${matchedInk}`;"
        "})().catch(e=>{pocSummary=String(e)});";
    char source[sizeof(prefix) + sizeof(variable_font_fixture) * 2u + sizeof(suffix)];
    memcpy(source, prefix, sizeof(prefix) - 1u);
    char *out = source + sizeof(prefix) - 1u;
    const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < sizeof(variable_font_fixture); i++) {
        unsigned byte = variable_font_fixture[i];
        *out++ = digits[byte >> 4u];
        *out++ = digits[byte & 15u];
    }
    memcpy(out, suffix, sizeof(suffix));
    return run_native_realm_script("<!doctype html><body></body>", source,
        "<weighted-canvas-font>", "WEIGHTS-OK", NULL);
}

static bool run_bitmap_texture_origin(void)
{
    static const char upload[] =
        "createImageBitmap(document.getElementById('x')).then(bitmap=>{"
        "const canvas=document.createElement('canvas');"
        "canvas.width=canvas.height=8;document.body.appendChild(canvas);"
        "const gl=canvas.getContext('webgl',{stencil:true});"
        "gl.bindTexture(gl.TEXTURE_2D,gl.createTexture());let error='';"
        "gl.texImage2D(gl.TEXTURE_2D,0,gl.RGBA,16,16,0,gl.RGBA,gl.UNSIGNED_BYTE,null);"
        "try{gl.texImage2D(gl.TEXTURE_2D,0,gl.RGBA,gl.RGBA,gl.UNSIGNED_BYTE,bitmap)}"
        "catch(e){error=e.name}"
        "const update=document.createElement('canvas');update.width=update.height=16;"
        "update.getContext('2d').drawImage(document.getElementById('x'),0,0);"
        "let subError='';"
        "try{gl.texSubImage2D(gl.TEXTURE_2D,0,0,0,gl.RGBA,gl.UNSIGNED_BYTE,update)}"
        "catch(e){subError=e.name}"
        "pocSummary=(globalThis.__tilefinchCanvasUploads===undefined&&"
        "gl.getError()===gl.NO_ERROR&&error===subError)?(error||'ADMITTED'):'UPLOAD-FAILED';"
        "bitmap.close();});";
    taint_scene_cross_origin = false;
    CHECK(run_native_realm_script(taint_scene_html, upload,
        "<clean-bitmap-texture>", "ADMITTED", prepare_taint_image));
    taint_scene_cross_origin = true;
    CHECK(run_native_realm_script(taint_scene_html, upload,
        "<unclean-bitmap-texture>", "SecurityError", prepare_taint_image));
    return true;
}

static bool prepare_reduced_svg(PocDocument *document, ImageResources *images,
                               Budget *budget)
{
    static const char svg[] =
        "<svg xmlns='http://www.w3.org/2000/svg' width='16' height='16'>"
        "<rect width='16' height='16' fill='#00ff00'/></svg>";
    taint_scene_cross_origin = false;
    CHECK(prepare_taint_image(document, images, budget));
    ImageResource *image = &images->items[images->count - 1u];
    image->encoded = budget_malloc(budget, sizeof(svg));
    CHECK(image->encoded != NULL);
    memcpy(image->encoded, svg, sizeof(svg));
    image->owns_encoded = true;
    image->encoded_length = sizeof(svg) - 1u;
    image->width = image->height = 8;
    image->full_width = image->full_height = 16;
    image->retarget_flags = IMAGE_RETARGET_VECTOR;
    return true;
}

static bool inspect_reduced_svg(PocDocument *document,
                               const ImageResources *images, void *opaque)
{
    (void) opaque;
    const ImageResource *image = images_find_node(images, find_element_id(
        lxb_dom_interface_node(document->html), "x"));
    CHECK(image != NULL && image->width == 8 && image->height == 8
          && !(image->retarget_flags & IMAGE_RETARGET_PINNED));
    return true;
}

static bool run_bitmap_reduced_svg(void)
{
    static const char script[] =
        "(async()=>{const img=document.getElementById('x');"
        "const bitmap=await createImageBitmap(img);"
        "const canvas=document.createElement('canvas');canvas.width=16;"
        "canvas.height=16;const c=canvas.getContext('2d');c.drawImage(bitmap,0,0);"
        "const pixel=c.getImageData(15,15,1,1).data.join(',');"
        "pocSummary=bitmap.width===16&&bitmap.height===16&&pixel==='0,255,0,255'"
        "?'SVG-BITMAP-OK':`${bitmap.width}x${bitmap.height}: ${pixel}`;"
        "bitmap.close();})().catch(e=>{pocSummary=String(e)});";
    return run_native_realm_inspect(taint_scene_html, script,
        "<reduced-svg-bitmap>", "SVG-BITMAP-OK", false,
        prepare_reduced_svg, inspect_reduced_svg, NULL);
}

/* The scene (optionally behind the hostile prelude), with #x cross-origin
   or not; its committed surfaces land in `surfaces`. */
static bool run_taint_scene_once(bool cross_origin, bool hostile,
                                 const char *expected, bool prefix,
                                 TaintSceneSurfaces *surfaces)
{
    size_t scene_length = 0, hostile_length = 0;
    char *scene = read_fixture("canvas-taint-scene.js", &scene_length);
    char *prelude = hostile
        ? read_fixture("canvas-taint-hostile.js", &hostile_length) : NULL;
    CHECK(scene != NULL && (!hostile || prelude != NULL));
    const char *mode = cross_origin
        ? "globalThis.expectTainted=true;\n"
        : "globalThis.expectTainted=false;\n";
    size_t length = strlen(mode) + hostile_length + scene_length + 2u;
    char *script = malloc(length);
    CHECK(script != NULL);
    snprintf(script, length, "%s%s\n%s", mode, prelude ? prelude : "", scene);
    free(scene);
    free(prelude);
    taint_scene_cross_origin = cross_origin;
    bool ok = run_native_realm_inspect(
        taint_scene_html, script,
        hostile ? "<canvas-taint-hostile>" : "<canvas-taint-scene>",
        expected, prefix, prepare_taint_image, taint_inspect, surfaces);
    free(script);
    return ok;
}

static bool run_canvas_taint_scene(void)
{
    TaintSceneSurfaces clean, tainted;
    CHECK(run_taint_scene_once(false, false, "TAINT-SCENE-PASS", false,
                               &clean));
    CHECK(run_taint_scene_once(true, false, "TAINT-SCENE-PASS", false,
                               &tainted));
    CHECK(clean.count >= 8u && clean.count == tainted.count);
    CHECK(clean.plain_matches && tainted.plain_matches);
    bool same = true;
    for (size_t i = 0; i < clean.count; i++) {
        if (clean.hashes[i] != tainted.hashes[i]) {
            fprintf(stderr, "canvas %zu: clean %016llx tainted %016llx\n", i,
                    (unsigned long long) clean.hashes[i],
                    (unsigned long long) tainted.hashes[i]);
            same = false;
        }
    }
    CHECK(same);
    /* Each scene canvas drew something distinct. */
    for (size_t i = 1; i < 8u; i++)
        CHECK(clean.hashes[i] != clean.hashes[0]);
    return true;
}

static bool run_canvas_taint_hostile(void)
{
    TaintSceneSurfaces surfaces;
    /* Control: with #x same-origin its bytes do reach script, and the
       traps see them, so a quiet run means they never went there. The
       scene runs with the interface snapshot, where the browser's own
       script never meets the traps, and again without it, where the
       traps see the browser's work too: only that pass shows the
       bootstrap moves no tainted pixel through a builtin a page can
       replace (the defence when boot.cfg turns the snapshot off). */
    bool ok = true;
    for (int pass = 0; pass < 2 && ok; pass++) {
        native_realm_no_snapshot = pass == 1;
        ok = run_taint_scene_once(false, true, "TAINT-HOSTILE-SEEN:", true,
                                  &surfaces)
            && run_taint_scene_once(true, true, "TAINT-HOSTILE-PASS:", true,
                                    &surfaces);
    }
    native_realm_no_snapshot = false;
    return ok;
}

/* Every program a shipping example links (including its instancing
   variants, which link at load) must translate exactly: no refusal and no
   approximation warning. */
#define WEBGL_SHADERS_EXACT_PROBE \
    "(()=>{const stats=__tilefinchWebGLDiagnostics;" \
    "globalThis.pocSummary=stats.shaderWarnings===0" \
    "&&stats.shaderRefusals===0?'WEBGL-SHADERS-EXACT':'WEBGL-SHADERS:'" \
    "+stats.shaderWarnings+'/'+stats.shaderRefusals;})()"

/* The GE runs a fixed-function colour (texture * vertex colour * one colour
   uniform), not the page's GLSL. Logic it cannot run must be visible: a
   per-pixel branch fails the link with the line named, math the GE drops
   links with a WARNING log and one console warning, and a constant colour is
   applied exactly. Supported shapes stay silent. */
static bool run_webgl_shader_diagnostics(void)
{
    static const char html[] = "<!doctype html><html><body></body></html>";
    Budget budget;
    budget_init(&budget, 24u * MIB);
    budget_install_lexbor(&budget);
    PocDocument document;
    CHECK(document_parse(&document, &budget, html, sizeof(html) - 1u, 17));
    ViewportContext viewport;
    CHECK(viewport_context_init(&viewport, 480, 272, 480, 272));
    ScriptExecutionPolicy policy;
    CHECK(script_execution_policy_for_profile(
        SCRIPT_EXECUTION_PROFILE_PSP_REALISTIC, &policy));
    policy.slow_compile_threshold_us = UINT64_MAX;
    policy.slow_callback_threshold_us = UINT64_MAX;
    ScriptRuntimeOptions options = {
        .viewport = viewport,
        .execution_policy = policy,
        .defer_document_scripts = true
    };
    ScriptResult result;
    ScriptRuntime *runtime = script_runtime_create_configured(
        &document, &budget, 16u * MIB, 8000,
        "https://games.test/shader-diagnostics", &options, &result);
    CHECK(runtime != NULL && result.success);
    ImageResources images = {.budget = &budget};
    script_runtime_set_images(runtime, &images);

    static const char probe[] =
        "(()=>{const canvas=document.createElement('canvas');"
        "canvas.width=4;canvas.height=4;document.body.appendChild(canvas);"
        "const gl=canvas.getContext('webgl'),stats=__tilefinchWebGLDiagnostics,"
        "warned=[],failures=[];globalThis.__tilefinchTestConsoleSink=(level,...args)=>{if(level==='warn')warned.push(args.join(' '))};"
        "const build=(vs,fs)=>{const program=gl.createProgram();"
        "for(const [kind,source] of [[gl.VERTEX_SHADER,vs],[gl.FRAGMENT_SHADER,fs]]){"
        "const shader=gl.createShader(kind);gl.shaderSource(shader,source);"
        "gl.compileShader(shader);gl.attachShader(program,shader);"
        "gl.deleteShader(shader);}gl.linkProgram(program);return program;};"
        "const expect=(label,vs,fs,linked,pattern)=>{const before=warned.length,"
        "program=build(vs,fs),log=gl.getProgramInfoLog(program),"
        "ok=gl.getProgramParameter(program,gl.LINK_STATUS)===linked"
        "&&(pattern?pattern.test(log)&&warned.length===before+1"
        "&&warned[before].includes(log):log===''&&warned.length===before);"
        "if(!ok)failures.push(label+'='+JSON.stringify(log));"
        "gl.deleteProgram(program);};"
        "const colorVs='attribute vec2 aPosition;attribute vec4 aColor;"
        "varying vec4 vColor;void main(){vColor=aColor;"
        "gl_Position=vec4(aPosition,0.,1.);}';"
        /* Treadline's HUD before 7889b40a: the ring branch read a varying. */
        "expect('treadline-shadow-branch',`\n"
        "    attribute vec2 aPosition;\n    attribute vec4 aTint;\n"
        "    attribute vec4 aShadowRect;\n    varying lowp vec4 vTint;\n"
        "    varying lowp vec4 vShadowRect;\n    void main(void) {\n"
        "      gl_Position = vec4(aPosition, 0.0, 1.0);\n"
        "      vTint = aTint;\n      vShadowRect = aShadowRect;\n    }\n  `,`\n"
        "    varying lowp vec4 vTint;\n    varying lowp vec4 vShadowRect;\n"
        "    void main(void) {\n      if (vShadowRect.z >= 0.0\n"
        "          && (vShadowRect.x > vShadowRect.z\n"
        "            || vShadowRect.y > vShadowRect.w))\n"
        "        gl_FragColor = vec4(0.005, 0.012, 0.014, vTint.a * 0.78);\n"
        "      else\n        gl_FragColor = vTint;\n    }\n  `,false,"
        "/^ERROR: fragment shader line 5: 'if' depends on per-pixel data/);"
        "expect('ternary-on-fragcoord',colorVs,'varying vec4 vColor;void main(){'"
        "+'gl_FragColor=gl_FragCoord.x>2.?vColor:vec4(0.);}',false,"
        "/^ERROR: fragment shader line 1: '\\?:' depends on per-pixel data/);"
        "expect('branch-on-local-texture',"
        "'attribute vec2 aPosition;attribute vec2 aTexCoord;varying vec2 vTexCoord;'"
        "+'void main(){vTexCoord=aTexCoord;gl_Position=vec4(aPosition,0.,1.);}',"
        "'precision mediump float;uniform sampler2D uTexture;varying vec2 vTexCoord;\\n'"
        "+'void main(){\\nvec4 texel=texture2D(uTexture,vTexCoord);\\n'"
        "+'if(texel.a<.5)gl_FragColor=vec4(0.);else gl_FragColor=texel;}',false,"
        "/^ERROR: fragment shader line 4: 'if' depends on per-pixel/);"
        "expect('vertex-branch',"
        "'attribute vec2 aPosition;attribute vec4 aColor;varying vec4 vColor;'"
        "+'void main(){if(aColor.a>.5)vColor=aColor;else vColor=vec4(1.);'"
        "+'gl_Position=vec4(aPosition,0.,1.);}','varying vec4 vColor;'"
        "+'void main(){gl_FragColor=vColor;}',false,"
        "/^ERROR: vertex shader line 1: 'if' depends on per-vertex data/);"
        "expect('loop-line',colorVs,'varying vec4 vColor;\\nvoid main(){\\n'"
        "+'for(int i=0;i<2;i++){}\\ngl_FragColor=vColor;}',false,"
        "/^ERROR: fragment shader line 3: 'for' is not available/);"
        "expect('two-textures',"
        "'attribute vec2 aPosition;attribute vec2 aTexCoord;varying vec2 vTexCoord;'"
        "+'void main(){vTexCoord=aTexCoord;gl_Position=vec4(aPosition,0.,1.);}',"
        "'uniform sampler2D uA;uniform sampler2D uB;varying vec2 vTexCoord;'"
        "+'void main(){gl_FragColor=texture2D(uA,vTexCoord)*texture2D(uB,vTexCoord);}',"
        "false,/2 textures are sampled; MAX_TEXTURE_IMAGE_UNITS is 1/);"
        "expect('uniform-branch',colorVs,'uniform float uMode;varying vec4 vColor;'"
        "+'void main(){if(uMode>.5)gl_FragColor=vColor;else gl_FragColor=vColor*.25;}',"
        "true,/^WARNING: fragment shader line 1: 'if' on uniforms is not evaluated/);"
        "expect('dropped-factor',colorVs,'varying vec4 vColor;\\n'"
        "+'void main(){gl_FragColor=vColor*vColor.g;}',true,"
        "/^WARNING: fragment shader line 2: 'vColor.g' is not applied to gl_FragColor on the PSP$/);"
        "expect('computed-varying',"
        "'attribute vec3 aPosition;attribute vec3 aNormal;attribute vec4 aColor;'"
        "+'uniform mat4 uMatrix;varying vec4 vColor;void main(){'"
        "+'vColor=aColor*max(dot(aNormal,vec3(0.,0.,1.)),0.);'"
        "+'gl_Position=uMatrix*vec4(aPosition,1.);}',"
        "'varying vec4 vColor;void main(){gl_FragColor=vColor;}',true,"
        "/^WARNING: fragment shader: 'max\\(dot\\(aNormal, vec3\\(0, 0, 1\\)\\), 0\\)' is shaded per vertex on the PSP$/);"
        "expect('position-offset',"
        "'attribute vec2 aPosition;uniform vec2 uOffset;uniform vec4 uColor;'"
        "+'void main(){gl_Position=vec4(aPosition+uOffset,0.,1.);}',"
        "'uniform vec4 uColor;void main(){gl_FragColor=uColor;}',true,"
        "/^WARNING: vertex shader line 1: .* is not applied to gl_Position/);"
        /* Supported shapes, including Treadline's three current programs. */
        "expect('treadline-world',`\n"
        "    attribute vec3 aPosition;\n    attribute vec4 aColor;\n"
        "    uniform mat4 uViewProjection;\n    uniform vec4 uTint;\n"
        "    varying lowp vec4 vColor;\n    void main(void) {\n"
        "      gl_Position = uViewProjection * vec4(aPosition, 1.0);\n"
        "      vColor = aColor * uTint;\n    }\n  `,"
        "'varying lowp vec4 vColor;void main(void) { gl_FragColor = vColor; }',true);"
        "expect('treadline-boxes',`\n"
        "      attribute vec3 aPosition;\n      attribute vec4 aColor;\n"
        "      attribute mat4 aInstanceModel;\n      attribute vec4 aInstanceTint;\n"
        "      uniform mat4 uViewProjection;\n      varying lowp vec4 vColor;\n"
        "      void main(void) {\n        gl_Position = uViewProjection * aInstanceModel\n"
        "          * vec4(aPosition, 1.0);\n"
        "        vColor = aColor * aInstanceTint;\n      }\n    `,"
        "'varying lowp vec4 vColor;void main(void) { gl_FragColor = vColor; }',true);"
        "expect('treadline-hud',`\n"
        "    attribute vec2 aPosition;\n    attribute vec4 aTint;\n"
        "    varying lowp vec4 vTint;\n    void main(void) {\n"
        "      gl_Position = vec4(aPosition, 0.0, 1.0);\n      vTint = aTint;\n"
        "    }\n  `,`\n    varying lowp vec4 vTint;\n    void main(void) {\n"
        "      gl_FragColor = vTint;\n    }\n  `,true);"
        "expect('prism-instance-transform',"
        "'attribute vec3 aPosition;attribute vec4 aColor;'"
        "+'attribute vec4 aInstanceTransform;attribute vec4 aInstanceTint;'"
        "+'uniform mat4 uProjection;uniform mat4 uModel;uniform mat4 uView;'"
        "+'varying lowp vec4 vColor;void main(void){'"
        "+'gl_Position=uProjection*uModel*uView*vec4(aPosition*'"
        "+'aInstanceTransform.w+aInstanceTransform.xyz,1.0);'"
        "+'vColor=aColor*aInstanceTint;}',"
        "'varying lowp vec4 vColor;void main(void){gl_FragColor=vColor;}',true);"
        "expect('textured-tint',"
        "'#ifdef GL_ES\\nprecision mediump float;\\n#endif\\n'"
        "+'attribute vec2 aPosition;attribute vec2 aTexCoord;attribute vec4 aColor;'"
        "+'uniform mat4 uProjection;varying vec2 vTexCoord;varying vec4 vColor;'"
        "+'void main(){vTexCoord=aTexCoord;vColor=aColor;'"
        "+'gl_Position=(uProjection)*vec4(aPosition,0.,1.);}',"
        "'precision mediump float;/* modulate */uniform sampler2D uTexture;'"
        "+'uniform vec4 uTint;varying vec2 vTexCoord;varying vec4 vColor;'"
        "+'void main(){vec4 texel=texture2D(uTexture,vTexCoord);'"
        "+'gl_FragColor=texel*vColor*uTint;}',true);"
        "expect('uniform-color',"
        "'attribute vec4 aPosition;void main(){gl_Position=aPosition;}',"
        "'precision mediump float;uniform vec4 color;void main(){gl_FragColor=color;}',"
        "true);"
        /* A relink of a reported program does not repeat the console line. */
        "const relinked=build(colorVs,'varying vec4 vColor;'"
        "+'void main(){gl_FragColor=vColor*vColor.g;}');const once=warned.length;"
        "gl.linkProgram(relinked);if(warned.length!==once)failures.push('repeat');"
        "gl.deleteProgram(relinked);"
        /* A constant colour is applied exactly instead of drawing white. */
        "const constant=build('attribute vec2 aPosition;'"
        "+'void main(){gl_Position=vec4(aPosition,0.,1.);}',"
        "'void main(){gl_FragColor=vec4(1.,.0,0.,1.);}');"
        "gl.useProgram(constant);const buffer=gl.createBuffer();"
        "gl.bindBuffer(gl.ARRAY_BUFFER,buffer);gl.bufferData(gl.ARRAY_BUFFER,"
        "new Float32Array([-1,-1,3,-1,-1,3]),gl.STATIC_DRAW);"
        "const location=gl.getAttribLocation(constant,'aPosition');"
        "gl.vertexAttribPointer(location,2,gl.FLOAT,false,0,0);"
        "gl.enableVertexAttribArray(location);gl.clearColor(0,0,1,1);"
        "gl.clear(gl.COLOR_BUFFER_BIT);gl.drawArrays(gl.TRIANGLES,0,3);gl.finish();"
        "const pixel=new Uint8Array(4);"
        "gl.readPixels(1,1,1,1,gl.RGBA,gl.UNSIGNED_BYTE,pixel);"
        "if(gl.getProgramInfoLog(constant)!==''||pixel[0]<240||pixel[1]>8"
        "||pixel[2]>8)failures.push('constant='+Array.from(pixel));"
        /* A numeric scale and a uniform-only select are applied per draw:
           green vertex colour times 0.5, then times (uMode>.5?1.:.25). */
        "const colors=gl.createBuffer();gl.bindBuffer(gl.ARRAY_BUFFER,colors);"
        "gl.bufferData(gl.ARRAY_BUFFER,new Float32Array([0,1,0,1,0,1,0,1,0,1,0,1]),"
        "gl.STATIC_DRAW);"
        "const shade=(label,fs,mode,low,high)=>{const shaded=build(colorVs,fs);"
        "gl.useProgram(shaded);gl.bindBuffer(gl.ARRAY_BUFFER,buffer);"
        "const at=gl.getAttribLocation(shaded,'aPosition');"
        "gl.vertexAttribPointer(at,2,gl.FLOAT,false,0,0);gl.enableVertexAttribArray(at);"
        "gl.bindBuffer(gl.ARRAY_BUFFER,colors);"
        "const tint=gl.getAttribLocation(shaded,'aColor');"
        "gl.vertexAttribPointer(tint,4,gl.FLOAT,false,0,0);"
        "gl.enableVertexAttribArray(tint);"
        "if(mode!==undefined)gl.uniform1f(gl.getUniformLocation(shaded,'uMode'),mode);"
        "gl.clear(gl.COLOR_BUFFER_BIT);gl.drawArrays(gl.TRIANGLES,0,3);gl.finish();"
        "gl.readPixels(1,1,1,1,gl.RGBA,gl.UNSIGNED_BYTE,pixel);"
        "if(gl.getProgramInfoLog(shaded)!==''||pixel[0]>8||pixel[1]<low"
        "||pixel[1]>high||pixel[2]>8)failures.push(label+'='+Array.from(pixel)"
        "+JSON.stringify(gl.getProgramInfoLog(shaded)));"
        "gl.disableVertexAttribArray(tint);gl.deleteProgram(shaded);};"
        "shade('numeric-scale','varying vec4 vColor;void main(){gl_FragColor=vColor*0.5;}',"
        "undefined,120,136);"
        "const select='uniform float uMode;varying vec4 vColor;'"
        "+'void main(){gl_FragColor=vColor*(uMode>.5?1.:.25);}';"
        "shade('uniform-select-high',select,1,247,255);"
        "shade('uniform-select-low',select,0,56,72);"
        "if(stats.shaderWarnings!==6||stats.shaderRefusals!==6)"
        "failures.push('counters='+stats.shaderWarnings+'/'+stats.shaderRefusals);"
        "globalThis.pocSummary=failures.length?'SHADER-DIAGNOSTICS:'"
        "+failures.join(' | '):'SHADER-DIAGNOSTICS-OK';})()";
    bool evaluated = script_runtime_evaluate_diagnostic(
        runtime, probe, "<webgl-shader-diagnostics>", &result);
    if (!evaluated || strcmp(result.summary, "SHADER-DIAGNOSTICS-OK") != 0)
        fprintf(stderr, "shader diagnostics: %s (%s)\n", result.summary,
                result.error);
    CHECK(evaluated && strcmp(result.summary, "SHADER-DIAGNOSTICS-OK") == 0);

    script_runtime_set_images(runtime, NULL);
    script_runtime_destroy(runtime);
    images_destroy(&images);
    document_destroy(&document);
    CHECK(budget.current == 0
          && budget_active_allocations(&budget, NULL) == 0);
    return true;
}

static bool run_prism_break_game(void)
{
    static const char document_url[] =
        "https://games.test/examples/prism-break-3d/index.html";
    size_t html_length = 0, script_length = 0, css_length = 0;
    size_t manifest_length = 0;
    char *html = read_source(
        "examples/prism-break-3d/index.html", &html_length);
    char *script = read_source(
        "examples/prism-break-3d/game.js", &script_length);
    char *css = read_source(
        "examples/prism-break-3d/game.css", &css_length);
    char *manifest_json = read_source(
        "examples/prism-break-3d/manifest.webmanifest", &manifest_length);
    CHECK(html != NULL && script != NULL && css != NULL
          && manifest_json != NULL
          && html_length + script_length + css_length + manifest_length
             < MIB);
    /* This bundled PSP game must remain legible before optional glyph packs
       or page fonts are available. Its authored UI labels therefore use the
       embedded ASCII vocabulary rather than rendering replacement tiles. */
    for (size_t at = 0; at < script_length; at++)
        CHECK((unsigned char) script[at] < 0x80u);

    Budget budget;
    budget_init(&budget, 24u * MIB);
    budget_install_lexbor(&budget);
    PocDocument document;
    CHECK(document_parse(&document, &budget, html, html_length, 17));
    size_t href_length = 0;
    const char *href = document_web_app_manifest_href(
        &document, &href_length);
    CHECK(href != NULL && href_length == strlen("manifest.webmanifest")
          && memcmp(href, "manifest.webmanifest", href_length) == 0);
    TilefinchWebAppManifest manifest = {0};
    char manifest_error[160] = {0};
    CHECK(tilefinch_web_app_manifest_parse(
              manifest_json, manifest_length,
              "https://games.test/examples/prism-break-3d/manifest.webmanifest",
              document_url, &manifest, manifest_error,
              sizeof(manifest_error))
          && strcmp(manifest.name, "Prism Break 3D") == 0
          && strcmp(manifest.short_name, "Prism Break") == 0
          && strcmp(manifest.start_url, document_url) == 0
          && strcmp(manifest.scope,
                    "https://games.test/examples/prism-break-3d/") == 0
          && manifest.display_mode == TILEFINCH_WEB_APP_DISPLAY_FULLSCREEN
          && manifest.theme_color_valid
          && manifest.theme_color == UINT32_C(0x071229));

    ViewportContext viewport;
    CHECK(viewport_context_init(&viewport, 480, 272, 480, 272));
    ScriptExecutionPolicy policy;
    CHECK(script_execution_policy_for_profile(
        SCRIPT_EXECUTION_PROFILE_PSP_REALISTIC, &policy));
    policy.slow_compile_threshold_us = UINT64_MAX;
    policy.slow_callback_threshold_us = UINT64_MAX;
    ScriptRuntimeOptions options = {
        .viewport = viewport,
        .execution_policy = policy,
        .defer_document_scripts = true
    };
    ScriptResult result;
    ScriptRuntime *runtime = script_runtime_create_configured(
        &document, &budget, 16u * MIB, 8000, document_url,
        &options, &result);
    CHECK(runtime != NULL && result.success);
    ImageResources images = {.budget = &budget};
    script_runtime_set_images(runtime, &images);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime, script, "prism-break-3d/game.js", &result)
          && strcmp(result.summary, "PRISM-BREAK-READY") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime, WEBGL_SHADERS_EXACT_PROBE, "<prism-shaders>", &result)
          && strcmp(result.summary, "WEBGL-SHADERS-EXACT") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "const titleStart=__prismBreakDebug.snapshot();"
              "__prismBreakDebug.step(30);"
              "const titleMoved=__prismBreakDebug.snapshot();"
              "globalThis.pocSummary=titleStart.mode==='title'"
              "&&titleMoved.mode==='title'&&titleMoved.frames>titleStart.frames"
              "&&Math.abs(titleMoved.titleMotionX-titleStart.titleMotionX)>.01"
              "?'PRISM-TITLE-ANIMATED':'PRISM-TITLE-STATIC'",
              "<prism-title-animation>", &result)
          && strcmp(result.summary, "PRISM-TITLE-ANIMATED") == 0);
    const char *soak_frames = getenv("TILEFINCH_WEBGL_SOAK_FRAMES");
    if (soak_frames != NULL && strcmp(soak_frames, "600") == 0) {
        JS_RunGC(runtime->runtime);
        size_t heap_before = budget_quickjs_pool_js_malloc_current(
            runtime->quickjs_pool);
        size_t allocations_before = budget.allocation_count;
        CHECK(script_runtime_evaluate_diagnostic(
                  runtime,
                  "for(let frame=0;frame<600;frame++)"
                  "__prismBreakDebug.step(1);"
                  "globalThis.pocSummary='PRISM-SOAKED'",
                  "<prism-600-frame-soak>", &result)
              && strcmp(result.summary, "PRISM-SOAKED") == 0);
        JS_RunGC(runtime->runtime);
        size_t heap_after = budget_quickjs_pool_js_malloc_current(
            runtime->quickjs_pool);
        size_t heap_peak = budget_quickjs_pool_js_malloc_peak(
            runtime->quickjs_pool);
        size_t allocation_delta = budget.allocation_count - allocations_before;
        fprintf(stderr,
                "webgl-soak: frames=600 heap-before=%zu heap-after=%zu "
                "heap-peak=%zu budget-allocations=%zu\n",
                heap_before, heap_after, heap_peak, allocation_delta);
        CHECK(heap_after <= heap_before + 256u * 1024u);
    }
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "__prismBreakDebug.start();__prismBreakDebug.step(0);"
              "const startSnapshot=__prismBreakDebug.snapshot();"
              "globalThis.pocSummary=startSnapshot.mode==='playing'"
              "&&startSnapshot.bricks>=40"
              "&&startSnapshot.brickInstances===startSnapshot.bricks"
              "&&startSnapshot.staticVertices===0"
              "&&startSnapshot.staticIndices<=4608"
              "&&startSnapshot.vertices<=3072"
              "&&startSnapshot.indices<=4608&&startSnapshot.meshDrops===0"
              "?'PRISM-STARTED':'PRISM-START-FAIL'",
              "<prism-start>", &result)
          && strcmp(result.summary, "PRISM-STARTED") == 0);

    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "const collisionBefore=__prismBreakDebug.snapshot();"
              "__prismBreakDebug.strikeBrick(0);"
              "const collisionAfter=__prismBreakDebug.snapshot();"
              "globalThis.pocSummary="
              "collisionAfter.bricks===collisionBefore.bricks-1"
              "&&collisionAfter.brickInstances===collisionBefore.brickInstances"
              "&&collisionAfter.brickInstanceUploads"
              "===collisionBefore.brickInstanceUploads+1"
              "&&collisionAfter.brickInstanceFloatsUploaded"
              "===collisionBefore.brickInstanceFloatsUploaded+16"
              "&&collisionAfter.staticVertices===0"
              "?'PRISM-BRICK-PATCHED':'PRISM-BRICK-REBUILT:'"
              "+JSON.stringify({collisionBefore,collisionAfter})",
              "<prism-brick-collision>", &result)
          && strcmp(result.summary, "PRISM-BRICK-PATCHED") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "__prismBreakDebug.clearLevel();__prismBreakDebug.step(1);"
              "const damageBefore=__prismBreakDebug.snapshot();"
              "__prismBreakDebug.strikeBrick(1);"
              "const damageAfter=__prismBreakDebug.snapshot();"
              "globalThis.pocSummary="
              "damageAfter.bricks===damageBefore.bricks"
              "&&damageAfter.brickInstanceUploads"
              "===damageBefore.brickInstanceUploads+1"
              "&&damageAfter.brickInstanceFloatsUploaded"
              "===damageBefore.brickInstanceFloatsUploaded+4"
              "?'PRISM-BRICK-TINT-PATCHED':'PRISM-BRICK-TINT-REBUILT:'"
              "+JSON.stringify({damageBefore,damageAfter})",
              "<prism-brick-damage>", &result)
          && strcmp(result.summary, "PRISM-BRICK-TINT-PATCHED") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "__prismBreakDebug.start();__prismBreakDebug.step(0);"
              "globalThis.pocSummary='PRISM-RESTARTED'",
              "<prism-restart-after-collision>", &result)
          && strcmp(result.summary, "PRISM-RESTARTED") == 0);

    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "const keyboardStart=__prismBreakDebug.snapshot().paddleX;"
              "dispatchEvent(new KeyboardEvent('keydown',"
              "{key:'ArrowRight',code:'ArrowRight',cancelable:true}));"
              "__prismBreakDebug.step(20);"
              "dispatchEvent(new KeyboardEvent('keyup',"
              "{key:'ArrowRight',code:'ArrowRight',cancelable:true}));"
              "const keyboardEnd=__prismBreakDebug.snapshot();"
              "globalThis.pocSummary=keyboardEnd.paddleX>keyboardStart+.5"
              "&&keyboardEnd.inputSource==='keyboard'"
              "?'PRISM-KEYBOARD':'PRISM-KEYBOARD-FAIL'",
              "<prism-keyboard>", &result)
          && strcmp(result.summary, "PRISM-KEYBOARD") == 0);

    TilefinchGamepadState gamepad = {
        .axes = {INT16_MAX, 0, 0, 0},
        .timestamp_ms = 1,
        .connected = true
    };
    CHECK(script_runtime_set_gamepad_state(runtime, &gamepad));
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "__prismBreakDebug.step(30);"
              "globalThis.pocSummary=__prismBreakDebug.snapshot().paddleX>1"
              "?'PRISM-GAMEPAD':'PRISM-GAMEPAD-FAIL'",
              "<prism-gamepad>", &result)
          && strcmp(result.summary, "PRISM-GAMEPAD") == 0);
    gamepad.axes[0] = 0;
    gamepad.timestamp_ms = 2;
    CHECK(script_runtime_set_gamepad_state(runtime, &gamepad));
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "const idlePadStart=__prismBreakDebug.snapshot().paddleX;"
              "dispatchEvent(new KeyboardEvent('keydown',"
              "{key:'ArrowLeft',code:'ArrowLeft',cancelable:true}));"
              "__prismBreakDebug.step(20);"
              "dispatchEvent(new KeyboardEvent('keyup',"
              "{key:'ArrowLeft',code:'ArrowLeft',cancelable:true}));"
              "const idlePadEnd=__prismBreakDebug.snapshot();"
              "globalThis.pocSummary=idlePadEnd.paddleX<idlePadStart-.5"
              "&&idlePadEnd.inputSource==='keyboard'"
              "&&idlePadEnd.gamepadConnected"
              "?'PRISM-IDLE-PAD-KEYBOARD':'PRISM-IDLE-PAD-BLOCKED'",
              "<prism-idle-gamepad-keyboard>", &result)
          && strcmp(result.summary, "PRISM-IDLE-PAD-KEYBOARD") == 0);
    bool physics_evaluated = script_runtime_evaluate_diagnostic(
              runtime,
              "__prismBreakDebug.start();__prismBreakDebug.launch();"
              "__prismBreakDebug.step(120);"
              "const playSnapshot=__prismBreakDebug.snapshot();"
              "globalThis.pocSummary=playSnapshot.score>0"
              "&&playSnapshot.balls===1&&playSnapshot.lives>=2"
              "&&playSnapshot.meshDrops===0"
              "?'PRISM-PHYSICS':'PRISM-PHYSICS-FAIL:'"
              "+JSON.stringify(playSnapshot)",
              "<prism-physics>", &result);
    if (!physics_evaluated || strcmp(result.summary, "PRISM-PHYSICS") != 0)
        fprintf(stderr, "Prism physics result: %s (%s)\n",
                result.summary, result.error);
    CHECK(physics_evaluated && strcmp(result.summary, "PRISM-PHYSICS") == 0);
    bool effects_evaluated = script_runtime_evaluate_diagnostic(
              runtime,
              "__prismBreakDebug.injectPower('multi');"
              "__prismBreakDebug.injectPower('wide');"
              "__prismBreakDebug.injectPower('shield');"
              "__prismBreakDebug.injectPower('laser');"
              "__prismBreakDebug.burst();__prismBreakDebug.step(2);"
              "const effectSnapshot=__prismBreakDebug.snapshot();"
              "globalThis.pocSummary=effectSnapshot.balls===3"
              "&&effectSnapshot.paddleWidth>2&&effectSnapshot.shield===1"
              "&&effectSnapshot.laser===12&&effectSnapshot.particles>0"
              "&&effectSnapshot.particles<=48&&effectSnapshot.vertices<=3072"
              "&&effectSnapshot.indices<=4608&&effectSnapshot.meshDrops===0"
              "?'PRISM-EFFECTS':'PRISM-EFFECTS-FAIL:'"
              "+JSON.stringify(effectSnapshot)",
              "<prism-effects>", &result);
    if (!effects_evaluated || strcmp(result.summary, "PRISM-EFFECTS") != 0)
        fprintf(stderr, "Prism effects result: %s (%s)\n",
                result.summary, result.error);
    CHECK(effects_evaluated && strcmp(result.summary, "PRISM-EFFECTS") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "__prismBreakDebug.qualify('heavy');"
              "__prismBreakDebug.step(30);"
              "const heavySnapshot=__prismBreakDebug.snapshot();"
              "globalThis.pocSummary=heavySnapshot.mode==='playing'"
              "&&heavySnapshot.balls===3&&heavySnapshot.movingBalls===3"
              "&&heavySnapshot.particles>=32&&heavySnapshot.particles<=48"
              "&&heavySnapshot.vertices<=3072&&heavySnapshot.indices<=4608"
              "&&heavySnapshot.meshDrops===0"
              "&&__tilefinchWebGLDiagnostics.instancedDrawCalls>0"
              "&&__tilefinchWebGLDiagnostics.instances>0"
              "?'PRISM-HEAVY':'PRISM-HEAVY-FAIL:'"
              "+JSON.stringify(heavySnapshot)",
              "<prism-heavy-qualification>", &result)
          && strcmp(result.summary, "PRISM-HEAVY") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "for(let level=0;level<4;level++){"
              "__prismBreakDebug.clearLevel();__prismBreakDebug.step(1);}"
              "const levelSnapshot=__prismBreakDebug.snapshot();"
              "globalThis.pocSummary=levelSnapshot.mode==='victory'"
              "&&levelSnapshot.level===4"
              "?'PRISM-VICTORY':'PRISM-VICTORY-FAIL'",
              "<prism-levels>", &result)
          && strcmp(result.summary, "PRISM-VICTORY") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
        runtime, "__prismBreakDebug.stop();globalThis.pocSummary='STOPPED'",
        "<prism-stop>", &result));

    script_runtime_set_images(runtime, NULL);
    script_runtime_destroy(runtime);
    images_destroy(&images);
    document_destroy(&document);
    free(html);
    free(script);
    free(css);
    free(manifest_json);
    CHECK(budget.current == 0
          && budget_active_allocations(&budget, NULL) == 0);
    return true;
}

static unsigned treadline_league_matches;
static unsigned treadline_campaign_sweep_seeds;
static bool treadline_features_only;
static bool treadline_aim_guide_only;
static bool treadline_invariants;
static unsigned treadline_invariants_first, treadline_invariants_count = UINT32_MAX;
static const char *treadline_probe_script;
/* The Treadline runtime's watchdog budget for one evaluation. Its fixtures
   play whole seeded matches in one evaluation (the aim guide is about 16 s
   on an idle host), so the old 20 s wall-clock budget interrupted them
   ("InternalError: interrupted") whenever the machine was busy: a parallel
   ctest -j8, a PPSSPP run. This is the harness's own parameter, not the
   engine's: shipping and PSP watchdogs are unchanged, and each CTest
   TIMEOUT (90-120 s) still catches a hang first. */
#define TREADLINE_TEST_EVALUATION_MS 300000u
static bool treadline_host_profile;
static bool treadline_host_counters = true;
static const char *treadline_game_source = "examples/treadline-arena/game.js";

/* Host research instrumentation is not added to the staged/shipping game.
   Fail on source drift instead of silently profiling the wrong locations. */
static bool treadline_proxy_insert(char **source, const char *needle,
                                   const char *insertion)
{
    char *at = strstr(*source, needle);
    if (at == NULL || strstr(at + strlen(needle), needle) != NULL) return false;
    size_t length = strlen(*source), added = strlen(insertion);
    if (length > 512u * 1024u || added > 512u * 1024u - length) return false;
    char *next = malloc(length + added + 1u);
    if (next == NULL) return false;
    size_t prefix = (size_t)(at - *source) + strlen(needle);
    memcpy(next, *source, prefix);
    memcpy(next + prefix, insertion, added);
    memcpy(next + prefix + added, *source + prefix, length - prefix + 1u);
    free(*source); *source = next;
    return true;
}

/* An alternate game source may carry its own bots.js beside it (research
   candidates change the AI there); otherwise the authored one is used. */
static char *read_treadline_bots(size_t *length)
{
    char path[512];
    const char *slash = strrchr(treadline_game_source, '/');
    int written = slash == NULL ? -1 : snprintf(
        path, sizeof(path), "%.*sbots.js",
        (int) (slash - treadline_game_source + 1), treadline_game_source);
    char *source = written > 0 && (size_t) written < sizeof(path)
        ? read_source(path, length) : NULL;
    return source != NULL ? source
        : read_source("examples/treadline-arena/bots.js", length);
}

/* The work counters live in game.js; bots.js (created from game.js) shares
   the same array through a global. */
static bool treadline_prepare_host_proxy(char **source, char **bots)
{
    CHECK(treadline_proxy_insert(source, "let qualificationAIActive = false;",
                                "const hostProxyWork = globalThis.__treadlineHostProxyWork"
                                " = new Uint32Array(5);"));
    CHECK(treadline_proxy_insert(bots, "let qualificationAIActive = false;",
                                "const hostProxyWork = globalThis.__treadlineHostProxyWork;"));
    if (treadline_host_counters) {
        CHECK(treadline_proxy_insert(bots, "  function updateBotCommand(tank, dt) {",
                                    "hostProxyWork[3]++;"));
        /* Increment inside the refresh branch, not its route consumers. */
        CHECK(treadline_proxy_insert(bots,
            "if (qualificationAIActive) qualificationAITimes[18]++;",
            "hostProxyWork[0]++;hostProxyWork[4]|=1<<tank.id;"));
        CHECK(treadline_proxy_insert(bots, "tank.bankAim = planBankShot(tank, aimX, aimZ);",
                                    "hostProxyWork[1]++;"));
        CHECK(treadline_proxy_insert(source,
            "  function lineCrossesWalls(ax, az, bx, bz, overCover = false, padding = .08,\n"
            "                           blockerSlot = -1) {",
            "hostProxyWork[2]++;"));
    }
    size_t length = 0;
    char *probe = read_source("tests/fixtures/treadline-host-proxy.js", &length);
    CHECK(probe != NULL && length != 0);
    bool okay = treadline_proxy_insert(source,
        "  if (qualificationTooling) {", probe);
    free(probe);
    CHECK(okay);
    return true;
}

static bool run_treadline_host_proxy(ScriptRuntime *runtime, ScriptResult *result)
{
    JSContext *context = runtime->context;
    JSValue global = JS_GetGlobalObject(context);
    JSValue start = JS_GetPropertyStr(context, global, "__treadlineHostStart");
    JSValue frame = JS_GetPropertyStr(context, global, "__treadlineHostFrame");
    CHECK(JS_IsFunction(context, start) && JS_IsFunction(context, frame));
    for (unsigned arena = 0; arena < 3u; arena++) {
        for (unsigned seed = 0; seed < 2u; seed++) {
            JSValue args[2] = {JS_NewUint32(context, 12345u + seed * 7919u),
                               JS_NewUint32(context, arena)};
            JSValue value = JS_Call(context, start, global, 2, args);
            CHECK(!JS_IsException(value)); JS_FreeValue(context, value);
            for (unsigned tick = 0; tick < 1200u; tick++) {
                uint64_t before = tilefinch_platform_monotonic_time_ns();
                value = JS_Call(context, frame, global, 0, NULL);
                uint64_t elapsed = tilefinch_platform_monotonic_time_ns() - before;
                if (JS_IsException(value)) js_rt_record_exception(context, result);
                uint32_t work = 0;
                CHECK(!JS_IsException(value) && JS_ToUint32(context, &work, value) == 0);
                JS_FreeValue(context, value);
                CHECK((work & 7u) <= 6u && ((work >> 3) & 7u) <= 6u
                      && ((work >> 18) & 7u) <= 6u && ((work >> 6) & 4095u) < 4095u);
                printf("TREADLINE-HOST frame=%u arena=%u seed=%u ns=%llu strategy=%u bank=%u rays=%u bots=%u reset=%u owners=%u\n",
                    tick, arena, 12345u + seed * 7919u,
                    (unsigned long long)elapsed, work & 7u, (work >> 3) & 7u,
                    (work >> 6) & 4095u, (work >> 18) & 7u, work >> 30,
                    (work >> 21) & 63u);
            }
        }
    }
    if (treadline_host_counters) {
        CHECK(script_runtime_evaluate_diagnostic(runtime,
            "globalThis.pocSummary=__treadlineHostFairness()?'TREADLINE-FAIR':'TREADLINE-STARVED';",
            "<treadline-host-fairness>", result));
        CHECK(strcmp(result->summary, "TREADLINE-FAIR") == 0);
    }
    CHECK(script_runtime_heap_rejections(runtime) == 0);
    JS_FreeValue(context, frame); JS_FreeValue(context, start);
    JS_FreeValue(context, global);
    return true;
}

static bool run_treadline_replay_import(ScriptRuntime *runtime,
                                       ScriptResult *result)
{
    size_t length = 0;
    char *source = read_source("tests/fixtures/treadline-replay-import.js", &length);
    CHECK(source != NULL && length > 0);
    bool okay = script_runtime_evaluate_diagnostic(
        runtime, source, "<treadline-replay-import-setup>", result);
    free(source);
    if (!okay) fprintf(stderr, "treadline replay setup error=%s\n", result->error);
    CHECK(okay && strcmp(result->summary, "TREADLINE-REPLAY-IMPORT-READY") == 0);

    JSContext *context = runtime->context;
    JSValue global = JS_GetGlobalObject(context);
    JSValue import = JS_GetPropertyStr(context, global,
                                       "__treadlineReplayImportBounded");
    JSValue format = JS_GetPropertyStr(context, global,
                                       "__treadlineReplayImportFormat");
    CHECK(JS_IsFunction(context, import) && JS_IsFunction(context, format));
    CHECK(!runtime->boot_window_active && !runtime->heap_growth_enabled);
    const size_t original_limit = runtime->base_memory_limit;
    /* Collection, callback compilation and packet generation are outside the
       measured allocation allowance. No allocator-padding object is needed. */
    JS_RunGC(runtime->runtime);
    const size_t live = script_runtime_heap_used(runtime);
    const size_t headroom = 64u * 1024u;
    CHECK(live < original_limit && headroom <= original_limit - live);
    const size_t refusals = script_runtime_heap_rejections(runtime);
    js_rt_runtime_arm_watchdog(runtime);
    JS_SetMemoryLimit(runtime->runtime, live + headroom);
    JSValue value = JS_Call(context, import, global, 0, NULL);
    /* Restore even when the old parser throws, before diagnostics/cleanup. */
    JS_SetMemoryLimit(runtime->runtime, original_limit);
    okay = !JS_IsException(value) && JS_ToBool(context, value) == 1
        && script_runtime_heap_rejections(runtime) == refusals;
    if (JS_IsException(value)) js_rt_record_exception(context, result);
    if (!okay) fprintf(stderr,
        "treadline replay bounded import live=%zu headroom=%zu error=%s\n",
        live, headroom, result->error);
    JS_FreeValue(context, value);
    if (okay) {
        js_rt_runtime_arm_watchdog(runtime);
        value = JS_Call(context, format, global, 0, NULL);
        okay = !JS_IsException(value) && JS_ToBool(context, value) == 1;
        if (JS_IsException(value)) js_rt_record_exception(context, result);
        if (!okay) fprintf(stderr, "treadline replay format error=%s\n", result->error);
        JS_FreeValue(context, value);
    }
    JS_FreeValue(context, format);
    JS_FreeValue(context, import);
    JS_FreeValue(context, global);
    CHECK(okay);
    CHECK(script_runtime_evaluate_diagnostic(runtime,
        "delete globalThis.__treadlineReplayImportBounded;"
        "delete globalThis.__treadlineReplayImportFormat;",
        "<treadline-replay-import-cleanup>", result));
    return true;
}

static bool run_treadline_features(ScriptRuntime *runtime, ScriptResult *result)
{
    CHECK(run_treadline_replay_import(runtime, result));
    size_t length = 0;
    char *source = read_source("tests/fixtures/treadline-features.js", &length);
    CHECK(source != NULL && length > 0);
    bool okay = script_runtime_evaluate_diagnostic(runtime, source, "<treadline-features>", result);
    free(source);
    if (!okay || strcmp(result->summary, "TREADLINE-FEATURES-PASS") != 0)
        fprintf(stderr, "treadline features summary=%s error=%s\n", result->summary, result->error);
    CHECK(okay && strcmp(result->summary, "TREADLINE-FEATURES-PASS") == 0);
    source = read_source("tests/fixtures/treadline-nearest-goal.js", &length);
    CHECK(source != NULL && length > 0);
    okay = script_runtime_evaluate_diagnostic(runtime, source, "<treadline-nearest-goal>", result);
    free(source);
    if (!okay || strcmp(result->summary, "TREADLINE-NEAREST-GOAL") != 0)
        fprintf(stderr, "treadline nearest summary=%s error=%s\n", result->summary, result->error);
    CHECK(okay && strcmp(result->summary, "TREADLINE-NEAREST-GOAL") == 0);
    source = read_source("tests/fixtures/treadline-navigation-occupancy.js", &length);
    CHECK(source != NULL && length > 0);
    okay = script_runtime_evaluate_diagnostic(runtime, source, "<treadline-navigation-occupancy>", result);
    free(source);
    if (!okay || strcmp(result->summary, "TREADLINE-NAVIGATION-OCCUPANCY") != 0)
        fprintf(stderr, "treadline occupancy summary=%s error=%s\n", result->summary, result->error);
    CHECK(okay && strcmp(result->summary, "TREADLINE-NAVIGATION-OCCUPANCY") == 0);
    source = read_source("tests/fixtures/treadline-render-cache.js", &length);
    CHECK(source != NULL && length > 0);
    okay = script_runtime_evaluate_diagnostic(runtime, source, "<treadline-render-cache>", result);
    free(source);
    if (!okay || strcmp(result->summary, "TREADLINE-RENDER-CACHE") != 0)
        fprintf(stderr, "treadline render cache summary=%s error=%s\n", result->summary, result->error);
    CHECK(okay && strcmp(result->summary, "TREADLINE-RENDER-CACHE") == 0);
    source = read_source("tests/fixtures/treadline-campaign.js", &length);
    CHECK(source != NULL && length > 0);
    okay = script_runtime_evaluate_diagnostic(runtime, source, "<treadline-campaign>", result);
    free(source);
    if (!okay || strcmp(result->summary, "TREADLINE-CAMPAIGN-PASS") != 0)
        fprintf(stderr, "treadline campaign summary=%s error=%s\n", result->summary, result->error);
    CHECK(okay && strcmp(result->summary, "TREADLINE-CAMPAIGN-PASS") == 0);
    source = read_source("tests/fixtures/treadline-campaign-hud.js", &length);
    CHECK(source != NULL && length > 0);
    okay = script_runtime_evaluate_diagnostic(runtime, source, "<treadline-campaign-hud>", result);
    free(source);
    if (!okay || strcmp(result->summary, "TREADLINE-CAMPAIGN-HUD-PASS") != 0)
        fprintf(stderr, "treadline campaign hud summary=%s error=%s\n", result->summary, result->error);
    CHECK(okay && strcmp(result->summary, "TREADLINE-CAMPAIGN-HUD-PASS") == 0);
    source = read_source("tests/fixtures/treadline-controls.js", &length);
    CHECK(source != NULL && length > 0);
    okay = script_runtime_evaluate_diagnostic(runtime, source, "<treadline-controls>", result);
    free(source);
    if (!okay || strcmp(result->summary, "TREADLINE-CONTROLS-PASS") != 0)
        fprintf(stderr, "treadline controls summary=%s error=%s\n", result->summary, result->error);
    CHECK(okay && strcmp(result->summary, "TREADLINE-CONTROLS-PASS") == 0);
    source = read_source("tests/fixtures/treadline-practice.js", &length);
    CHECK(source != NULL && length > 0);
    okay = script_runtime_evaluate_diagnostic(runtime, source, "<treadline-practice>", result);
    free(source);
    if (!okay || strcmp(result->summary, "TREADLINE-PRACTICE-PASS") != 0)
        fprintf(stderr, "treadline practice summary=%s error=%s\n", result->summary, result->error);
    CHECK(okay && strcmp(result->summary, "TREADLINE-PRACTICE-PASS") == 0);
    source = read_source("tests/fixtures/treadline-placement.js", &length);
    CHECK(source != NULL && length > 0);
    okay = script_runtime_evaluate_diagnostic(runtime, source, "<treadline-placement>", result);
    free(source);
    if (!okay || strcmp(result->summary, "TREADLINE-PLACEMENT-PASS") != 0)
        fprintf(stderr, "treadline placement summary=%s error=%s\n", result->summary, result->error);
    CHECK(okay && strcmp(result->summary, "TREADLINE-PLACEMENT-PASS") == 0);
    source = read_source("tests/fixtures/treadline-planning.js", &length);
    CHECK(source != NULL && length > 0);
    okay = script_runtime_evaluate_diagnostic(runtime, source, "<treadline-planning>", result);
    free(source);
    if (!okay || strcmp(result->summary, "TREADLINE-PLANNING-PASS") != 0)
        fprintf(stderr, "treadline planning summary=%s error=%s\n", result->summary, result->error);
    CHECK(okay && strcmp(result->summary, "TREADLINE-PLANNING-PASS") == 0);
    source = read_source("tests/fixtures/treadline-breach.js", &length);
    CHECK(source != NULL && length > 0);
    okay = script_runtime_evaluate_diagnostic(runtime, source, "<treadline-breach>", result);
    free(source);
    if (!okay || strcmp(result->summary, "TREADLINE-BREACH-PASS") != 0)
        fprintf(stderr, "treadline breach summary=%s error=%s\n", result->summary, result->error);
    CHECK(okay && strcmp(result->summary, "TREADLINE-BREACH-PASS") == 0);
    source = read_source("tests/fixtures/treadline-camera.js", &length);
    CHECK(source != NULL && length > 0);
    okay = script_runtime_evaluate_diagnostic(runtime, source, "<treadline-camera>", result);
    free(source);
    if (!okay || strcmp(result->summary, "TREADLINE-CAMERA-PASS") != 0)
        fprintf(stderr, "treadline camera summary=%s error=%s\n", result->summary, result->error);
    CHECK(okay && strcmp(result->summary, "TREADLINE-CAMERA-PASS") == 0);
    source = read_source("tests/fixtures/treadline-look.js", &length);
    CHECK(source != NULL && length > 0);
    okay = script_runtime_evaluate_diagnostic(runtime, source, "<treadline-look>", result);
    free(source);
    if (!okay || strcmp(result->summary, "TREADLINE-LOOK-PASS") != 0)
        fprintf(stderr, "treadline look summary=%s error=%s\n", result->summary, result->error);
    CHECK(okay && strcmp(result->summary, "TREADLINE-LOOK-PASS") == 0);
    source = read_source("tests/fixtures/treadline-smoke.js", &length);
    CHECK(source != NULL && length > 0);
    okay = script_runtime_evaluate_diagnostic(runtime, source, "<treadline-smoke>", result);
    free(source);
    if (!okay || strcmp(result->summary, "TREADLINE-SMOKE-PASS") != 0)
        fprintf(stderr, "treadline smoke summary=%s error=%s\n", result->summary, result->error);
    CHECK(okay && strcmp(result->summary, "TREADLINE-SMOKE-PASS") == 0);
    /* Overlapping flat layers and bars keep two 16-bit depth steps apart
       at the real camera, and decals dropped for room stay dropped. */
    source = read_source("tests/fixtures/treadline-layers.js", &length);
    CHECK(source != NULL && length > 0);
    okay = script_runtime_evaluate_diagnostic(runtime, source, "<treadline-layers>", result);
    free(source);
    if (!okay || strcmp(result->summary, "TREADLINE-LAYERS-PASS") != 0)
        fprintf(stderr, "treadline layers summary=%s error=%s\n", result->summary, result->error);
    CHECK(okay && strcmp(result->summary, "TREADLINE-LAYERS-PASS") == 0);
    return true;
}

/* Aim guide: the exact cast against real shells in seeded arenas, cache
   invalidation, concealment, levels and persistence, instance admission,
   tracers and replay determinism (tests/fixtures/treadline-aim-guide.js). */
static bool run_treadline_aim_guide(ScriptRuntime *runtime, ScriptResult *result)
{
    size_t length = 0;
    char *source = read_source("tests/fixtures/treadline-aim-guide.js", &length);
    CHECK(source != NULL && length > 0);
    bool okay = script_runtime_evaluate_diagnostic(runtime, source, "<treadline-aim-guide>", result);
    free(source);
    if (!okay || strcmp(result->summary, "TREADLINE-AIM-GUIDE-PASS") != 0)
        fprintf(stderr, "treadline aim guide summary=%s error=%s\n", result->summary, result->error);
    CHECK(okay && strcmp(result->summary, "TREADLINE-AIM-GUIDE-PASS") == 0);
    CHECK(script_runtime_evaluate_diagnostic(runtime,
        "globalThis.pocSummary=JSON.stringify(globalThis.__aimGuideStats)",
        "<treadline-aim-guide-stats>", result));
    printf("TREADLINE-AIM-GUIDE %s\n", result->summary);
    return true;
}

/* Headless campaign difficulty sweep: every mission at each campaign
   difficulty against Cadet, Veteran and Ace bot-league proxies. */
static bool run_treadline_campaign_sweep(ScriptRuntime *runtime, ScriptResult *result)
{
    size_t length = 0;
    char *source = read_source("tests/fixtures/treadline-campaign-sweep.js", &length);
    CHECK(source != NULL && length > 0);
    bool okay = script_runtime_evaluate_diagnostic(runtime, source, "<campaign-sweep>", result);
    free(source);
    CHECK(okay && strcmp(result->summary, "TREADLINE-CAMPAIGN-SWEEP-READY") == 0);
    for (unsigned mission = 0; mission < 27u; mission++) {
        for (unsigned difficulty = 0; difficulty < 3u; difficulty++) {
            for (unsigned proxy = 0; proxy < 3u; proxy++) {
                for (unsigned seed = 0; seed < treadline_campaign_sweep_seeds; seed++) {
                    char command[256];
                    snprintf(command, sizeof(command),
                             "__campaignSweep.begin(%u,%u,%u,%u);",
                             mission, difficulty, proxy, seed + 1u);
                    CHECK(script_runtime_evaluate_diagnostic(
                        runtime, command, "<campaign-sweep-begin>", result));
                    for (unsigned slice = 0; slice < 200u; slice++) {
                        CHECK(script_runtime_evaluate_diagnostic(
                            runtime,
                            "globalThis.pocSummary=__campaignSweep.step(600)?'DONE':'RUNNING';",
                            "<campaign-sweep-step>", result));
                        if (strcmp(result->summary, "DONE") == 0) break;
                    }
                    CHECK(script_runtime_evaluate_diagnostic(
                        runtime,
                        "globalThis.pocSummary=JSON.stringify(__campaignSweep.result());"
                        "__campaignSweep.finish();",
                        "<campaign-sweep-result>", result));
                    printf("TREADLINE-CAMPAIGN-SWEEP %s\n", result->summary);
                    fflush(stdout);
                }
            }
        }
    }
    return true;
}

/* Headless invariant sweep: seeded matches in every mode, mission, fault
   sample and drill, checked after every step (see the fixture). Prints one
   JSON line per case; scripts/run-treadline-invariants.py summarises. */
static bool run_treadline_invariants(ScriptRuntime *runtime, ScriptResult *result)
{
    size_t length = 0;
    /* The camera motion detector the fixture feeds every step. */
    char *source = read_source("tests/fixtures/treadline-camera-motion.js", &length);
    CHECK(source != NULL && length > 0);
    bool okay = script_runtime_evaluate_diagnostic(runtime, source, "<treadline-camera-motion>", result);
    free(source);
    if (!okay) fprintf(stderr, "treadline camera motion setup error=%s\n", result->error);
    CHECK(okay);
    source = read_source("tests/fixtures/treadline-invariants.js", &length);
    CHECK(source != NULL && length > 0);
    okay = script_runtime_evaluate_diagnostic(runtime, source, "<treadline-invariants>", result);
    free(source);
    if (!okay) fprintf(stderr, "treadline invariants setup error=%s\n", result->error);
    CHECK(okay && strncmp(result->summary, "TREADLINE-INVARIANTS-READY:", 27) == 0);
    unsigned total = (unsigned) strtoul(result->summary + 27, NULL, 10);
    unsigned end = treadline_invariants_first >= total ? treadline_invariants_first
        : treadline_invariants_count > total - treadline_invariants_first
        ? total : treadline_invariants_first + treadline_invariants_count;
    for (unsigned index = treadline_invariants_first; index < end; index++) {
        char command[256];
        snprintf(command, sizeof(command),
                 "globalThis.pocSummary=__treadlineInvariants.begin(%u);", index);
        okay = script_runtime_evaluate_diagnostic(runtime, command, "<invariants-begin>", result);
        if (!okay) fprintf(stderr, "treadline invariants case %u begin error=%s\n", index, result->error);
        CHECK(okay);
        bool done = false;
        for (unsigned slice = 0; slice < 200u && !done; slice++) {
            okay = script_runtime_evaluate_diagnostic(
                runtime,
                "globalThis.pocSummary=__treadlineInvariants.step(300)?'DONE':'RUNNING';",
                "<invariants-step>", result);
            if (!okay) fprintf(stderr, "treadline invariants case %u step error=%s\n", index, result->error);
            CHECK(okay);
            done = strcmp(result->summary, "DONE") == 0;
        }
        CHECK(done);
        okay = script_runtime_evaluate_diagnostic(
            runtime,
            "globalThis.__treadlineInvariantsText=JSON.stringify(__treadlineInvariants.result("
            "__treadlineInvariants.replay()));__treadlineInvariants.finish();"
            "globalThis.pocSummary=String(__treadlineInvariantsText.length);",
            "<invariants-result>", result);
        if (!okay) fprintf(stderr, "treadline invariants case %u result error=%s\n", index, result->error);
        CHECK(okay);
        /* The summary buffer is bounded; stream the line in slices. */
        unsigned long text_length = strtoul(result->summary, NULL, 10);
        CHECK(text_length < 4u * 1024u * 1024u);
        fputs("TREADLINE-INVARIANTS ", stdout);
        for (unsigned long at = 0; at < text_length; at += 1000u) {
            snprintf(command, sizeof(command),
                     "globalThis.pocSummary=__treadlineInvariantsText.slice(%lu,%lu);",
                     at, at + 1000u);
            CHECK(script_runtime_evaluate_diagnostic(runtime, command, "<invariants-text>", result));
            fputs(result->summary, stdout);
        }
        fputc('\n', stdout);
        fflush(stdout);
    }
    return true;
}

/* Developer repro hook: after the invariant fixture loads, evaluate a
   script (path relative to the source tree) and print the string it leaves
   in globalThis.__probeOut. */
static bool run_treadline_probe(ScriptRuntime *runtime, ScriptResult *result)
{
    size_t length = 0;
    char *source = read_source(treadline_probe_script, &length);
    CHECK(source != NULL && length > 0);
    bool okay = script_runtime_evaluate_diagnostic(runtime, source, "<treadline-probe>", result);
    free(source);
    if (!okay) fprintf(stderr, "treadline probe error=%s\n", result->error);
    CHECK(okay);
    CHECK(script_runtime_evaluate_diagnostic(
        runtime, "globalThis.pocSummary=String(String(globalThis.__probeOut).length);",
        "<probe-length>", result));
    unsigned long text_length = strtoul(result->summary, NULL, 10);
    for (unsigned long at = 0; at < text_length; at += 1000u) {
        char command[160];
        snprintf(command, sizeof(command),
                 "globalThis.pocSummary=String(globalThis.__probeOut).slice(%lu,%lu);",
                 at, at + 1000u);
        CHECK(script_runtime_evaluate_diagnostic(runtime, command, "<probe-text>", result));
        fputs(result->summary, stdout);
    }
    fputc('\n', stdout);
    return true;
}

static bool run_treadline_arena_game(void)
{
    static const char document_url[] =
        "https://games.test/examples/treadline-arena/index.html";
    /* Daily Arena falls back to today's UTC date, so every realm here pins
       the day with ?daily= (the day the lab and reference scenes use):
       seeded sweeps and fixtures must not change at UTC midnight. */
    static const char game_url[] =
        "https://games.test/examples/treadline-arena/index.html?daily=20261001";
    size_t html_length = 0, script_length = 0, css_length = 0;
    size_t manifest_length = 0, icon_length = 0, web_multiplayer_length = 0;
    size_t arena_generator_length = 0, campaign_length = 0;
    size_t controls_length = 0, practice_length = 0, music_length = 0;
    size_t bots_length = 0;
    char *html = read_source(
        "examples/treadline-arena/index.html", &html_length);
    char *script = read_source(
        treadline_game_source, &script_length);
    char *css = read_source(
        "examples/treadline-arena/game.css", &css_length);
    char *manifest_json = read_source(
        "examples/treadline-arena/manifest.webmanifest", &manifest_length);
    char *icon = read_source(
        "examples/treadline-arena/icon.svg", &icon_length);
    char *web_multiplayer = read_source(
        "examples/treadline-arena/multiplayer-web.js",
        &web_multiplayer_length);
    char *arena_generator = read_source(
        "examples/treadline-arena/arena-generator.js",
        &arena_generator_length);
    char *campaign = read_source(
        "examples/treadline-arena/campaign.js", &campaign_length);
    char *controls = read_source(
        "examples/treadline-arena/controls.js", &controls_length);
    char *practice = read_source(
        "examples/treadline-arena/practice.js", &practice_length);
    char *music = read_source(
        "examples/treadline-arena/music.js", &music_length);
    char *bots = read_treadline_bots(&bots_length);
    size_t qualification_length = 0;
    char *qualification = read_source(
        "examples/treadline-arena/qualification.js", &qualification_length);
    CHECK(html != NULL && script != NULL && css != NULL
          && manifest_json != NULL && icon != NULL && web_multiplayer != NULL
          && arena_generator != NULL && campaign != NULL && controls != NULL
          && practice != NULL && music != NULL && bots != NULL
          && qualification != NULL
          && icon_length > 64u && strstr(icon, "<svg") != NULL
          && web_multiplayer_length > 4096u
          && web_multiplayer_length < 24u * 1024u
          && strstr(html, "multiplayer-web.js") != NULL
          && strstr(html, "arena-generator.js") != NULL
          /* The first authored menu must already have the initialized PSP
             copy and stable line boxes. A 700-weight face would be loaded by
             idle work and move the centered panel after its first paint. */
          && strstr(html, "Clear three arenas before your last redeploy.")
             != NULL
          && strstr(html, "Arcade: nub moves | face buttons aim") != NULL
          && strstr(html, "play.textContent = \"Starting...\"") != NULL
          && strstr(html,
                    "<script defer src=\"arena-generator.js\"></script>")
             != NULL
          && strstr(html, "<script defer src=\"game.js\"></script>")
             != NULL
          /* The campaign registers its hooks before game.js attaches. */
          && strstr(html, "<script defer src=\"campaign.js\"></script>")
             < strstr(html, "<script defer src=\"game.js\"></script>")
          && strstr(html, "<script defer src=\"campaign.js\"></script>")
             != NULL
          && strstr(html, "<script defer src=\"controls.js\"></script>")
             < strstr(html, "<script defer src=\"game.js\"></script>")
          && strstr(html, "<script defer src=\"controls.js\"></script>")
             != NULL
          /* Adaptive music registers before game.js creates its conductor. */
          && strstr(html, "<script defer src=\"music.js\"></script>")
             != NULL
          && strstr(html, "<script defer src=\"music.js\"></script>")
             < strstr(html, "<script defer src=\"game.js\"></script>")
          /* The bot AI's factory exists before game.js creates it. */
          && strstr(html, "<script defer src=\"bots.js\"></script>")
             != NULL
          && strstr(html, "<script defer src=\"bots.js\"></script>")
             < strstr(html, "<script defer src=\"game.js\"></script>")
          /* The practice range registers before the campaign reads its
             save section and lends it screens. */
          && strstr(html, "<script defer src=\"practice.js\"></script>")
             != NULL
          && strstr(html, "<script defer src=\"practice.js\"></script>")
             < strstr(html, "<script defer src=\"campaign.js\"></script>")
          && strstr(html, "setTimeout(function ()") == NULL
          && strstr(html, "createElement(\"script\")") == NULL
          && strstr(html, "addEventListener(\"load\"") == NULL
          && strstr(css, "font-weight: bold") == NULL
          && strstr(css, "font: bold") == NULL
          && strstr(css, "font-weight: 600") != NULL
          && strstr(css, ".controls") != NULL
          && strstr(css, "min-height: 20px") != NULL
          && strstr(web_multiplayer, "manual-offer-answer") != NULL
          && strstr(web_multiplayer, "maxRetransmits: 0") != NULL
          && strstr(web_multiplayer, "TFW1J.") != NULL
          && strstr(web_multiplayer, "TFW1Z.") != NULL
          && strstr(script, "options.iceServers = []") != NULL
          && strstr(script, "buildArena(queuedDeploy)") != NULL
          /* Authored and alternate research sources share the Game Profile
             per-script ceiling and the unchanged aggregate capture limit. */
          && script_length <= 512u * 1024u
          && arena_generator_length < 64u * 1024u
          && campaign_length < 128u * 1024u
          && controls_length < 32u * 1024u
          && practice_length < 28u * 1024u
          && music_length < 40u * 1024u
          && bots_length < 96u * 1024u
          && qualification_length < 96u * 1024u
          && html_length + script_length + css_length + manifest_length
             + icon_length + web_multiplayer_length + arena_generator_length
             + campaign_length + controls_length + practice_length
             + music_length + bots_length < MIB);

    Budget budget;
    budget_init(&budget, 24u * MIB);
    budget_install_lexbor(&budget);
    PocDocument document;
    CHECK(document_parse(&document, &budget, html, html_length, 17));
    size_t href_length = 0;
    const char *href = document_web_app_manifest_href(
        &document, &href_length);
    CHECK(href != NULL && href_length == strlen("manifest.webmanifest")
          && memcmp(href, "manifest.webmanifest", href_length) == 0);
    TilefinchWebAppManifest manifest = {0};
    char manifest_error[160] = {0};
    CHECK(tilefinch_web_app_manifest_parse(
              manifest_json, manifest_length,
              "https://games.test/examples/treadline-arena/manifest.webmanifest",
              document_url, &manifest, manifest_error,
              sizeof(manifest_error))
          && strcmp(manifest.name, "Treadline Arena") == 0
          && strcmp(manifest.short_name, "Treadline") == 0
          && strcmp(manifest.start_url, document_url) == 0
          && strcmp(manifest.scope,
                    "https://games.test/examples/treadline-arena/") == 0
          && strcmp(manifest.icon_url,
                    "https://games.test/examples/treadline-arena/icon.svg") == 0
          && manifest.icon_type[0] == '\0'
          && manifest.icon_size == 96u
          && manifest.display_mode == TILEFINCH_WEB_APP_DISPLAY_FULLSCREEN
          && manifest.theme_color_valid
          && manifest.theme_color == UINT32_C(0x102b38));

    ViewportContext viewport;
    CHECK(viewport_context_init(&viewport, 480, 272, 480, 272));
    ScriptExecutionPolicy policy;
    CHECK(script_execution_policy_for_profile(
        SCRIPT_EXECUTION_PROFILE_PSP_REALISTIC, &policy));
    /* Exercise the shipping policy without an isolated-runtime override. */
    CHECK(policy.maximum_host_compile_source_bytes == 4u * 1024u * 1024u);
    policy.slow_compile_threshold_us = UINT64_MAX;
    policy.slow_callback_threshold_us = UINT64_MAX;
    ScriptRuntimeOptions options = {
        .viewport = viewport,
        .execution_policy = policy,
        .defer_document_scripts = true,
        .allow_test_network_primitive_overrides = true
    };
    ScriptResult result;
    char generated_online_fixture[2048] = {0};
    /* Exercise explicit killcam opt-in under the same qualification URL
       used by the physical-device manual-input scenario. */
    /* The feature fixture runs 512 budgeted-HUD frames in one diagnostic
       evaluation. Allow that bounded batch to finish under parallel CTest;
       the per-frame device budget is measured by the input-script lane.
       The fixtures run only in the --treadline-features lane (a fresh 7.5 MiB
       realm); the default lane keeps the same per-evaluation allowance for
       its own long Treadline batches (online soak, visual budget). */
    ScriptRuntime *runtime = script_runtime_create_configured(
        &document, &budget, treadline_features_only ? TREADLINE_FEATURE_REALM_BYTES : 16u * MIB,
        TREADLINE_TEST_EVALUATION_MS,
        treadline_features_only
            ? "https://games.test/examples/treadline-arena/index.html?qualification=input&daily=20261001"
            : game_url,
        &options, &result);
    CHECK(runtime != NULL && result.success);
    ImageResources images = {.budget = &budget};
    script_runtime_set_images(runtime, &images);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "globalThis.__treadlineOnlineTest={sentCount:0,sentFirst:null,"
              "sentLast:null,accepted:false};"
              "globalThis.__treadlineEnableDebug=true;"
              "__tilefinchMultiplayerStart=(mode,game,name,code)=>"
              "(__treadlineOnlineTest.open=[mode,game,name,code],71);"
              "__tilefinchMultiplayerSend=(id,data,binary)=>{"
              "const copy=data.slice(0);"
              "if(!__treadlineOnlineTest.sentFirst)"
              "__treadlineOnlineTest.sentFirst=copy;"
              "__treadlineOnlineTest.sentLast=copy;"
              "__treadlineOnlineTest.sentCount++;"
              "return id===71&&binary;};"
              "__tilefinchMultiplayerAccept=(id,peer,accepted)=>"
              "(__treadlineOnlineTest.accepted=id===71&&peer===99&&accepted,true);"
              "__tilefinchMultiplayerAddRemoteCode=()=>true;"
              "__tilefinchMultiplayerClose=()=>true;"
              "globalThis.pocSummary='TREADLINE-ONLINE-SEAM';",
              "<treadline-online-seam>", &result)
          && strcmp(result.summary, "TREADLINE-ONLINE-SEAM") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime, arena_generator, "treadline-arena/arena-generator.js",
              &result));
    CHECK(script_runtime_evaluate_diagnostic(
              runtime, practice, "treadline-arena/practice.js", &result));
    CHECK(script_runtime_evaluate_diagnostic(
              runtime, campaign, "treadline-arena/campaign.js", &result));
    CHECK(script_runtime_evaluate_diagnostic(
              runtime, controls, "treadline-arena/controls.js", &result));
    CHECK(script_runtime_evaluate_diagnostic(
              runtime, music, "treadline-arena/music.js", &result));
    if (treadline_host_profile) CHECK(treadline_prepare_host_proxy(&script, &bots));
    CHECK(script_runtime_evaluate_diagnostic(
              runtime, bots, "treadline-arena/bots.js", &result));
    bool treadline_loaded = script_runtime_evaluate_diagnostic(
        runtime, script, "treadline-arena/game.js", &result);
    /* The harness API (__treadlineDebug) is qualification.js: loaded
       explicitly after game.js, as __treadlineEnableDebug asked. */
    if (treadline_loaded && strcmp(result.summary, "TREADLINE-READY") == 0)
        treadline_loaded = script_runtime_evaluate_diagnostic(
            runtime, qualification, "treadline-arena/qualification.js",
            &result) && (result.summary[0] == '\0'
                || strcmp(result.summary, "TREADLINE-READY") == 0);
    if (!treadline_loaded || strcmp(result.summary, "TREADLINE-READY") != 0)
        fprintf(stderr, "treadline load summary=%s error=%s\n",
                result.summary, result.error);
    CHECK(treadline_loaded && strcmp(result.summary, "TREADLINE-READY") == 0);
    bool shaders_exact = script_runtime_evaluate_diagnostic(
        runtime, WEBGL_SHADERS_EXACT_PROBE, "<treadline-shaders>", &result);
    if (!shaders_exact || strcmp(result.summary, "WEBGL-SHADERS-EXACT") != 0)
        fprintf(stderr, "treadline shaders: %s\n", result.summary);
    CHECK(shaders_exact && strcmp(result.summary, "WEBGL-SHADERS-EXACT") == 0);
    if (treadline_league_matches != 0 || treadline_features_only || treadline_host_profile
        || treadline_campaign_sweep_seeds != 0 || treadline_invariants
        || treadline_aim_guide_only) {
        if (treadline_aim_guide_only) CHECK(run_treadline_aim_guide(runtime, &result));
        if (treadline_campaign_sweep_seeds != 0)
            CHECK(run_treadline_campaign_sweep(runtime, &result));
        if (treadline_invariants) CHECK(run_treadline_invariants(runtime, &result));
        if (treadline_probe_script) CHECK(run_treadline_probe(runtime, &result));
        if (treadline_host_profile) CHECK(run_treadline_host_proxy(runtime, &result));
        if (treadline_features_only) {
            CHECK(run_treadline_features(runtime, &result));
            CHECK(script_runtime_evaluate_diagnostic(runtime,
                "__treadlineDebug.selectMode(0);__treadlineDebug.start();"
                "__treadlineDebug.step(24);__tilefinchStartInputProfile();",
                "<treadline-profile-start>", &result));
            for (unsigned tick = 0; tick < 24u; tick++)
                CHECK(script_runtime_advance(runtime, 16, 64, &result));
            CHECK(script_runtime_evaluate_diagnostic(runtime,
                "const slow=__treadlineDebug.slowProfile();"
                "let aligned=slow.aiRowWords===31&&slow.aiRows.length===93;"
                /* A fast host phase can round to zero. Assert the schema and
                   parent/child bounds, not wall-clock observability. */
                "for(let row=0;row<3;row++){let phases=0;"
                "for(let part=11;part<15;part++){const value=slow.aiRows[row*31+part];"
                "aligned=aligned&&Number.isFinite(value)&&value>=0;phases+=value;}"
                "aligned=aligned&&phases<=slow.rows[row*10+3]+.01;"
                "let route=0;for(let part=15;part<18;part++){const value=slow.aiRows[row*31+part];"
                "aligned=aligned&&Number.isFinite(value)&&value>=0;route+=value;}"
                "aligned=aligned&&route<=slow.aiRows[row*31+2]+.01;"
                "const b=row*31,refresh=slow.aiRows[b+18],aim=slow.aiRows[b+19];"
                "aligned=aligned&&Number.isInteger(refresh)&&refresh>=0&&refresh<=6"
                "&&Number.isInteger(slow.aiRows[b+20])&&slow.aiRows[b+20]>=0"
                "&&slow.aiRows[b+20]<=1&&Number.isFinite(aim)&&aim>=0"
                "&&aim<=slow.rows[row*10+6]+.01;let actions=0;"
                "for(let part=21;part<25;part++){const value=slow.aiRows[b+part];"
                "const count=slow.aiRows[b+part+5];actions+=value;"
                "aligned=aligned&&Number.isFinite(value)&&value>=0"
                "&&Number.isInteger(count)&&count>=0&&count<=6;}"
                "const audio=slow.aiRows[b+25],envelopes=slow.aiRows[b+30];"
                "aligned=aligned&&actions<=slow.aiRows[b+14]+.01"
                "&&Number.isFinite(audio)&&audio>=0&&audio<=slow.rows[row*10+9]+.01"
                "&&Number.isInteger(envelopes)&&envelopes>=0&&envelopes<=64;}"
                "globalThis.pocSummary=aligned&&slow.aimParts.length===4"
                "?'TREADLINE-MOVEMENT-ROWS':'TREADLINE-MOVEMENT-ROWS-FAIL:'"
                "+JSON.stringify(slow);__treadlineDebug.stopInputProfile();",
                "<treadline-profile-rows>", &result));
            if (strcmp(result.summary, "TREADLINE-MOVEMENT-ROWS") != 0)
                fprintf(stderr, "treadline profile summary=%s error=%s\n",
                        result.summary, result.error);
            CHECK(strcmp(result.summary, "TREADLINE-MOVEMENT-ROWS") == 0);
            printf("TREADLINE-FEATURES heap=%zu limit=%u rejections=%zu\n",
                   script_runtime_heap_used(runtime), TREADLINE_FEATURE_REALM_BYTES,
                   script_runtime_heap_rejections(runtime));
            CHECK(script_runtime_heap_rejections(runtime) == 0);
            /* Live bytes after a full collection: the GC-timing-independent
               figure for comparing script footprint between branches. */
            (void) script_runtime_collect_and_trim(runtime);
            printf("TREADLINE-FEATURES live=%zu\n",
                   script_runtime_heap_used(runtime));
        }
        for (unsigned match = 0; match < treadline_league_matches; match++) {
            char command[512];
            uint32_t seed = UINT32_C(0x9e3779b9) * (match + 1u);
            unsigned a = match % 3u, b = (match / 3u) % 3u;
            unsigned script_kind = (match / 9u) % 4u;
            unsigned arena = (match / 36u) % 3u;
            snprintf(command, sizeof(command),
                     "__treadlineDebug.beginLeague(%u,%u,%u,%u,%u);",
                     seed, a, b, script_kind, arena);
            CHECK(script_runtime_evaluate_diagnostic(
                runtime, command, "<league-start>", &result));
            for (unsigned slice = 0; slice < 15u; slice++) {
                CHECK(script_runtime_evaluate_diagnostic(
                    runtime,
                    "globalThis.pocSummary=__treadlineDebug.stepLeague(120)?'DONE':'RUNNING';",
                    "<league-step>", &result));
                if (strcmp(result.summary, "DONE") == 0) break;
            }
            CHECK(script_runtime_evaluate_diagnostic(
                runtime,
                "globalThis.pocSummary=JSON.stringify(__treadlineDebug.leagueResult());"
                "__treadlineDebug.finishLeague();",
                "<league-result>", &result));
            printf("TREADLINE-LEAGUE {\"seed\":%u,\"difficultyA\":%u,"
                   "\"difficultyB\":%u,\"script\":%u,\"arena\":%u,\"result\":%s}\n",
                   seed, a, b, script_kind, arena, result.summary);
        }
        script_runtime_set_images(runtime, NULL);
        script_runtime_destroy(runtime);
        images_destroy(&images);
        document_destroy(&document);
        free(html); free(script); free(css); free(manifest_json);
        free(icon); free(web_multiplayer); free(arena_generator); free(campaign);
        free(controls); free(practice); free(music); free(bots);
        free(qualification);
        CHECK(budget.current == 0 && budget_active_allocations(&budget, NULL) == 0);
        return true;
    }
    bool treadline_arena_generation_ok = script_runtime_evaluate_diagnostic(
              runtime,
              "const authoredMasks=["
              "__treadlineDebug.arenaValidationMask(0,0),"
              "__treadlineDebug.arenaValidationMask(1,1),"
              "__treadlineDebug.arenaValidationMask(2,2)];"
              "const arenaBytes=arena=>{const out=new Float32Array(104);let n=0;"
              "for(const list of [arena.obstacles,arena.barriers,arena.ramps,"
              "arena.gates])for(const item of list)"
              "for(let field=0;field<item.length;field++)out[n++]=item[field];"
              "return new Uint8Array(out.buffer)};"
              "const firstSeed=__treadlineDebug.generateArenaSeed(0x12345678);"
              "const firstWinner=__treadlineDebug.snapshot().arenaSeed;"
              "const firstBytes=arenaBytes(__treadlineArenaData.generatedArena);"
              "__treadlineDebug.beginArenaGeneration(0x12345678);"
              "let steppedResult=null;for(let slice=0;slice<140;slice++){"
              "steppedResult=__treadlineDebug.stepArenaGeneration(2);"
              "if(steppedResult.done)break;}steppedResult={...steppedResult};"
              "const steppedBytes=arenaBytes(__treadlineArenaData.generatedArena);"
              "const secondSeed=__treadlineDebug.generateArenaSeed(0x12345678);"
              "const secondWinner=__treadlineDebug.snapshot().arenaSeed;"
              "const secondBytes=arenaBytes(__treadlineArenaData.generatedArena);"
              "const clientArena={generated:true,"
              "obstacles:Array.from({length:16},()=>new Float32Array(4)),"
              "barriers:Array.from({length:6},()=>new Float32Array(4)),"
              "ramps:Array.from({length:2},()=>new Float32Array(6)),"
              "gates:[new Float32Array(4)],obstacleCount:0,barrierCount:0,"
              "rampCount:0,gateCount:1,enemies:5};"
              "const clientArenas=__treadlineArenaData.arenas.slice(0,3);"
              "clientArenas.push(clientArena);"
              "const clientGenerator=__treadlineCreateArenaGenerator("
              "clientArenas,clientArena);"
              "const clientChecksum=clientGenerator.materialize(firstWinner);"
              "const clientBytes=arenaBytes(clientArena);"
              "const shared=__treadlineDebug.generateArenaSeed(firstWinner);"
              "const sharedWinner=__treadlineDebug.snapshot().arenaSeed;"
              "const sharedBytes=arenaBytes(__treadlineArenaData.generatedArena);"
              "let byteEqual=true;"
              "for(let at=0;at<firstBytes.length;at++)"
              "if(firstBytes[at]!==secondBytes[at]"
              "||firstBytes[at]!==clientBytes[at]"
              "||firstBytes[at]!==steppedBytes[at]"
              "||firstBytes[at]!==sharedBytes[at]){byteEqual=false;break;}"
              "const fallbackGenerator=__treadlineCreateArenaGenerator("
              "__treadlineArenaData.arenas,__treadlineArenaData.generatedArena);"
              "const forcedFallback={...fallbackGenerator.generate(9,0)};"
              "fallbackGenerator.beginGeneration(9,0);"
              "const steppedFallback={...fallbackGenerator.stepGeneration(2)};"
              "const fallbackValid=fallbackGenerator.validate(3,3).accepted;"
              "const batch=__treadlineDebug.generatedArenaProbe(100);"
              "const variety=new Set();let rawAccepted=0;"
              "for(let seed=1;seed<=64;seed++){const generated="
              "fallbackGenerator.generate(Math.imul(seed,0x45d9f3b)>>>0);"
              "variety.add(generated.checksum);}"
              "for(let seed=1;seed<=192;seed++)"
              "if(fallbackGenerator.generate("
              "Math.imul(seed,0x27d4eb2d)>>>0,1).accepted)rawAccepted++;"
              "const good=authoredMasks.every(mask=>mask===63)"
              "&&firstWinner===secondWinner&&firstWinner!==0"
              "&&steppedResult.done&&steppedResult.accepted===firstSeed.accepted"
              "&&steppedResult.attempts===firstSeed.attempts"
              "&&steppedResult.winningSeed===firstWinner"
              "&&steppedResult.checksum===firstSeed.checksum"
              "&&shared.accepted&&sharedWinner===firstWinner"
              "&&firstSeed.checksum===secondSeed.checksum"
              "&&clientChecksum===firstSeed.checksum&&byteEqual"
              "&&firstSeed.gameplayUnchanged&&secondSeed.gameplayUnchanged"
              "&&firstSeed.storageStable&&secondSeed.storageStable"
              "&&batch.accepted+batch.fallbacks===100"
              "&&batch.maximumAttempts<=20&&batch.obstacleCount<=16"
              "&&batch.barrierCount<=6&&batch.rampCount<=2"
              "&&variety.size>=32&&rawAccepted>=64"
              "&&batch.gameplayUnchanged&&batch.storageStable"
              "&&forcedFallback.fallback&&forcedFallback.attempts===0"
              "&&steppedFallback.done&&steppedFallback.fallback"
              "&&steppedFallback.attempts===0"
              "&&steppedFallback.checksum===forcedFallback.checksum"
              "&&fallbackValid;"
              "globalThis.pocSummary=good?'TREADLINE-ARENAS'"
              ":'TREADLINE-ARENAS-FAIL:'+JSON.stringify({authoredMasks,"
              "firstSeed,secondSeed,steppedResult,byteEqual,forcedFallback,"
              "steppedFallback,fallbackValid,"
              "batch,variety:variety.size,rawAccepted,metrics:["
              "{...__treadlineDebug.arenaValidationMetrics(0,0)},"
              "{...__treadlineDebug.arenaValidationMetrics(1,1)},"
              "{...__treadlineDebug.arenaValidationMetrics(2,2)}]})",
              "<treadline-arena-generation>", &result);
    if (!treadline_arena_generation_ok
        || strcmp(result.summary, "TREADLINE-ARENAS") != 0)
        fprintf(stderr, "treadline arenas summary=%s error=%s\n",
                result.summary, result.error);
    CHECK(treadline_arena_generation_ok
          && strcmp(result.summary, "TREADLINE-ARENAS") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.setMusicEnabled(true);"
              "const titleAudio=__treadlineDebug.snapshot();"
              "__treadlineDebug.start();__treadlineDebug.stepSimulation(2);"
              "const playingAudio=__treadlineDebug.snapshot();"
              "__treadlineDebug.setPaused(true);"
              "__treadlineDebug.stepSimulation(2);"
              "const pausedAudio=__treadlineDebug.snapshot();"
              "__treadlineDebug.setMusicEnabled(false);"
              "const mutedAudio=__treadlineDebug.snapshot();"
              /* music.js owns the engine oscillator in menus and outside
                 active play (where the hum is silent anyway); in quiet play
                 (no foe close) the hum keeps it; Off leaves the hum alone. */
              "globalThis.pocSummary=titleAudio.audioRole==='music'"
              "&&titleAudio.audioCurves===26"
              "&&playingAudio.audioRole==='hum'"
              "&&pausedAudio.mode==='paused'"
              "&&pausedAudio.audioRole==='music'"
              "&&mutedAudio.audioRole==='off'"
              "?'TREADLINE-AUDIO-ROLE':'TREADLINE-AUDIO-ROLE-FAIL:'"
              "+JSON.stringify([titleAudio,playingAudio,pausedAudio,mutedAudio]"
              ".map(s=>[s.mode,s.audioRole,s.audioCurves]))",
              "<treadline-audio-role>", &result)
          && strcmp(result.summary, "TREADLINE-AUDIO-ROLE") == 0
          || (fprintf(stderr, "treadline audio role summary=%s error=%s\n",
                      result.summary, result.error), false));
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "const forward=__treadlineDebug.longSoakCommand(20);"
              "const rightArc=__treadlineDebug.longSoakCommand(110);"
              "const leftArc=__treadlineDebug.longSoakCommand(260);"
              "const reverse=__treadlineDebug.longSoakCommand(330);"
              "globalThis.pocSummary=forward.left===1&&forward.right===1"
              "&&!forward.reverse&&rightArc.left<rightArc.right"
              "&&!rightArc.reverse&&leftArc.left>leftArc.right"
              "&&!leftArc.reverse&&reverse.left===1&&reverse.right===1"
              "&&reverse.reverse?'TREADLINE-SOAK-MOVEMENT'"
              ":'TREADLINE-SOAK-MOVEMENT-FAIL'",
              "<treadline-soak-movement>", &result)
          && strcmp(result.summary, "TREADLINE-SOAK-MOVEMENT") == 0);
    lxb_dom_node_t *deploy = find_element_id(
        lxb_dom_interface_node(document.html), "play");
    CHECK(deploy != NULL
          && script_runtime_dispatch_activation_node(runtime, deploy, &result)
          && script_runtime_page_fullscreen_active(runtime));
    bool treadline_started_ok = script_runtime_evaluate_diagnostic(
              runtime,
        "__treadlineDebug.step(8);"
              "const started=__treadlineDebug.snapshot();"
              "globalThis.pocSummary=started.mode==='playing'"
              "&&started.arena===0&&started.enemies===3"
              /* Keep the retained arena below the PSP translated-geometry
                 cache ceiling. Crossing it forces a second native flush and
                 defeats the steady-state cache on every game frame. */
              "&&started.staticIndices>0&&started.staticIndices<=2730"
              /* Large arena planes cross the PSP GE near plane as one unit
                 and can lose half their pixels. Pin the segmented geometry
                 rather than relying on a host rasterizer that clips it. */
              "&&started.arenaPlaneMaxSpan>0"
              "&&started.arenaPlaneMaxSpan<=4.5"
              "&&started.vertices<=4096&&started.indices<=6144"
              "&&started.boxInstances>0"
              "&&started.boxInstances<=started.instanceLimit"
              "&&started.staticIndices+started.boxInstances*36"
              "+started.hudPrimitives*6<=4096"
              "&&__tilefinchWebGLDiagnostics.instancedDrawCalls>0"
              "&&__tilefinchWebGLDiagnostics.drawPlanHits>0"
              "&&__tilefinchWebGLDiagnostics.commandTemplateHits>0"
              "&&__tilefinchWebGLDiagnostics.commandSlotTemplateHits>0"
              "&&__tilefinchWebGLDiagnostics.repeatedCommandListExecutions>0"
              /* Startup may capture once before the first retained HUD
                 publication and once afterward. Counts below that fixed
                 capacity must not create further lists. */
              "&&started.repeatedFrameCaptures<=2"
              "&&started.tankBarrels===started.blueTanks+started.redTanks"
              "&&document.getElementById('hud').hidden"
              "&&started.meshDrops===0"
              "&&!started.commandEnabled"
              "?'TREADLINE-STARTED':'TREADLINE-START-FAIL:'"
              "+JSON.stringify({captures:started.repeatedFrameCaptures,"
              "plan:__tilefinchWebGLDiagnostics.drawPlanHits,"
              "template:__tilefinchWebGLDiagnostics.commandTemplateHits,"
              "slot:__tilefinchWebGLDiagnostics.commandSlotTemplateHits,"
              "execute:__tilefinchWebGLDiagnostics.repeatedCommandListExecutions,"
              "started})",
              "<treadline-start>", &result);
    if (!treadline_started_ok
        || strcmp(result.summary, "TREADLINE-STARTED") != 0)
      fprintf(stderr, "treadline start summary=%s error=%s\n",
              result.summary, result.error);
    CHECK(treadline_started_ok
          && strcmp(result.summary, "TREADLINE-STARTED") == 0);

    puts("test: Treadline Arcade and Classic controls translate into one packet shape");
    bool treadline_collision_ok = script_runtime_evaluate_diagnostic(
              runtime,
              "const segment=__treadlineDebug.segmentCostProbe(128);"
              "let collisionChecks=0,collisionMismatch=0,collisionPruned=true,"
              "collisionFaces=true;"
              "for(let arena=0;arena<3;arena++){"
              "__treadlineDebug.beginLeague(12345,1,2,0,arena);"
              "const probe=__treadlineDebug.collisionGridProbe();"
              "collisionChecks+=probe.checks;collisionMismatch+=probe.mismatches;"
              "collisionFaces=collisionFaces&&probe.faceChecks>0;"
              "collisionPruned=collisionPruned&&probe.bytes===2048"
              "&&probe.candidates<probe.fullCandidates/3;"
              "for(const c of __treadlineDebug.crateState())if(c.active)"
              "for(const radius of [.44,.754,.8,.800001,.95])"
              "for(const offset of [-.000001,0,.000001])"
              "for(let edge=0;edge<4;edge++){"
              "const delta=.22+radius+offset,"
              "x=c.x+(edge<2?(edge?delta:-delta):0),"
              "z=c.z+(edge>=2?(edge===3?delta:-delta):0);"
              "if(__treadlineDebug.circleBlocked(x,z,radius)"
              "!==__treadlineDebug.circleBlocked(x,z,radius,true))collisionMismatch++}"
              "for(let at=0;at<6;at++)__treadlineDebug.setBarrierActive(at,false);"
              "__treadlineDebug.clearCrates();"
              "collisionMismatch+=__treadlineDebug.collisionGridProbe().mismatches;"
              "}__treadlineDebug.finishLeague();"
              "__treadlineDebug.selectMode(0);__treadlineDebug.start();"
              "globalThis.pocSummary=collisionChecks===18432"
              "&&collisionMismatch===0&&collisionPruned&&collisionFaces"
              "&&segment.mismatches===0&&segment.referenceHits===segment.fastHits"
              "?'TREADLINE-COLLISION-GRID':'TREADLINE-COLLISION-GRID-FAIL:'"
              "+JSON.stringify({collisionChecks,collisionMismatch,collisionPruned,"
              "collisionFaces,segment})",
              "<treadline-collision-grid>", &result)
          && strcmp(result.summary, "TREADLINE-COLLISION-GRID") == 0;
    if (!treadline_collision_ok)
        fprintf(stderr, "treadline collision summary=%s error=%s\n",
                result.summary, result.error);
    CHECK(treadline_collision_ok);
    /* Shells fired from a ramp fly over barriers; ground shells stop on
       them, through the ray index (ready once a match runs) and the
       record walk alike. */
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "globalThis.pocSummary=__treadlineDebug.elevationBarrierProbe()"
              "?'TREADLINE-SHELL-ELEVATION':'TREADLINE-SHELL-ELEVATION-FAIL'",
              "<treadline-shell-elevation>", &result)
          && strcmp(result.summary, "TREADLINE-SHELL-ELEVATION") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "(()=>{const d=__treadlineDebug,floor=Math.floor;let calls=0,okay=true;"
              "Math.floor=function(v){calls++;return floor(v)};"
              "try{for(let cell=0;cell<=32;cell++)"
              "for(const epsilon of [-.000001,0,.000001]){"
              "const x=cell*.5-8+epsilon;"
              "for(const radius of [.44,.754,.95])"
              "if(d.circleBlocked(x,x,radius)!==d.circleBlocked(x,x,radius,true))okay=false}"
              "for(const x of [-9,9,Infinity,-Infinity,NaN])"
              "if(d.circleBlocked(x,0,.44))okay=false}"
              "finally{Math.floor=floor}"
              "globalThis.pocSummary=okay&&calls===0"
              "?'TREADLINE-COLLISION-INTEGER':'TREADLINE-COLLISION-INTEGER-FAIL:'+calls})()",
              "<treadline-collision-integer>", &result)
          && strcmp(result.summary, "TREADLINE-COLLISION-INTEGER") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "(()=>{const d=__treadlineDebug;let okay=true,calls=0;"
              "const values=[-Infinity,-1e100,-8.000001,-8,-7.999999,-7.5,"
              "-.000001,0,.000001,7.999999,8,8.000001,1e100,Infinity,NaN];"
              "for(const x of values)for(const z of values){"
              "const expected=(Math.max(0,Math.min(15,Math.floor(z+8)))<<4)"
              "+Math.max(0,Math.min(15,Math.floor(x+8))),actual=d.navigationCell(x,z);"
              "if(!Object.is(expected,actual))okay=false}"
              "const floor=Math.floor,min=Math.min,max=Math.max;"
              "Math.floor=function(v){calls++;return floor(v)};"
              "Math.min=function(a,b){calls++;return min(a,b)};"
              "Math.max=function(a,b){calls++;return max(a,b)};"
              "try{for(let n=0;n<256;n++)d.navigationCell((n&31)-15.5,(n>>4)-8)}"
              "finally{Math.floor=floor;Math.min=min;Math.max=max}"
              "globalThis.pocSummary=okay&&calls===0?'TREADLINE-NAV-CELL'"
              ":'TREADLINE-NAV-CELL-FAIL:'+calls})()",
              "<treadline-nav-cell>", &result)
          && strcmp(result.summary, "TREADLINE-NAV-CELL") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "localStorage.removeItem('treadline-settings-v1');"
              "__treadlineDebug.selectControls(1);"
              "__treadlineDebug.selectAimAssist(2);"
              "__treadlineDebug.savePreferences();"
              "const savedControls=JSON.parse(localStorage.getItem("
              "'treadline-settings-v1'));"
              "localStorage.setItem('treadline-settings-v1',"
              "JSON.stringify({controls:77,assist:-4}));"
              "__treadlineDebug.reloadPreferences();"
              "const clampedControls=__treadlineDebug.snapshot();"
              "globalThis.pocSummary=savedControls.controls===1"
              "&&savedControls.assist===2&&clampedControls.controls===0"
              "&&clampedControls.assist===1"
              "&&document.getElementById('controls-value').textContent"
              "==='ARCADE'&&document.getElementById('assist-value').textContent"
              "==='SNAP'?'TREADLINE-CONTROL-PREFERENCES'"
              ":'TREADLINE-CONTROL-PREFERENCES-FAIL:'"
              "+JSON.stringify({savedControls,clampedControls})",
              "<treadline-control-preferences>", &result)
          && strcmp(result.summary, "TREADLINE-CONTROL-PREFERENCES") == 0);

    TilefinchGamepadState treadline_gamepad = {
        .axes = {0, -INT16_MAX, 0, 0},
        .timestamp_ms = 101,
        .connected = true
    };
    CHECK(script_runtime_set_gamepad_state(runtime, &treadline_gamepad));
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.selectControls(0);"
              "__treadlineDebug.selectAimAssist(0);"
              "__treadlineDebug.selectCamera(0);"
              "__treadlineDebug.setTankHeading(0,0);"
              "__treadlineDebug.resetInputProbe();"
              "globalThis.__arcadeForward=__treadlineDebug.pollInput();"
              "globalThis.pocSummary='TREADLINE-ARCADE-FORWARD'",
              "<treadline-arcade-forward>", &result)
          && strcmp(result.summary, "TREADLINE-ARCADE-FORWARD") == 0);
    treadline_gamepad.axes[0] = INT16_MAX;
    treadline_gamepad.axes[1] = 0;
    treadline_gamepad.timestamp_ms++;
    CHECK(script_runtime_set_gamepad_state(runtime, &treadline_gamepad)
          && script_runtime_evaluate_diagnostic(
              runtime,
              "globalThis.__arcadeRight=__treadlineDebug.pollInput();"
              "globalThis.pocSummary='TREADLINE-ARCADE-RIGHT'",
              "<treadline-arcade-right>", &result));
    treadline_gamepad.axes[0] = 0;
    treadline_gamepad.axes[1] = INT16_MAX;
    treadline_gamepad.timestamp_ms++;
    CHECK(script_runtime_set_gamepad_state(runtime, &treadline_gamepad)
          && script_runtime_evaluate_diagnostic(
              runtime,
              "globalThis.__arcadeReverse=__treadlineDebug.pollInput();"
              "globalThis.pocSummary='TREADLINE-ARCADE-REVERSE'",
              "<treadline-arcade-reverse>", &result));
    treadline_gamepad.axes[0] = 4096;
    treadline_gamepad.axes[1] = 0;
    treadline_gamepad.timestamp_ms++;
    CHECK(script_runtime_set_gamepad_state(runtime, &treadline_gamepad));
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "const arcadeDead=__treadlineDebug.pollInput();"
              "const arcadeForwardCheck=globalThis.__arcadeForward;"
              "const arcadeRightCheck=globalThis.__arcadeRight;"
              "const arcadeReverseCheck=globalThis.__arcadeReverse;"
              "globalThis.pocSummary=arcadeForwardCheck.left===1"
              "&&arcadeForwardCheck.right===1&&!arcadeForwardCheck.reverse"
              "&&arcadeRightCheck.left<arcadeRightCheck.right"
              "&&!arcadeRightCheck.reverse&&arcadeReverseCheck.left===1"
              "&&arcadeReverseCheck.right===1&&arcadeReverseCheck.reverse"
              "&&arcadeDead.left===0&&arcadeDead.right===0"
              "&&!arcadeDead.reverse"
              "?'TREADLINE-ARCADE-MOVE':'TREADLINE-ARCADE-MOVE-FAIL:'"
              "+JSON.stringify({arcadeForwardCheck,arcadeRightCheck,"
              "arcadeReverseCheck,arcadeDead})",
              "<treadline-arcade-move-check>", &result));
    if (strcmp(result.summary, "TREADLINE-ARCADE-MOVE") != 0)
        fprintf(stderr, "treadline arcade move summary=%s error=%s\n",
                result.summary, result.error);
    CHECK(strcmp(result.summary, "TREADLINE-ARCADE-MOVE") == 0);

    treadline_gamepad.axes[0] = treadline_gamepad.axes[1] = 0;
    treadline_gamepad.buttons = UINT32_C(1) << 3u;
    treadline_gamepad.timestamp_ms++;
    CHECK(script_runtime_set_gamepad_state(runtime, &treadline_gamepad)
          && script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.resetInputProbe();"
              "globalThis.__aimAway=__treadlineDebug.pollInput();"
              "globalThis.pocSummary='TREADLINE-AIM-AWAY'",
              "<treadline-aim-away>", &result));
    treadline_gamepad.buttons = UINT32_C(1) << 1u;
    treadline_gamepad.timestamp_ms++;
    CHECK(script_runtime_set_gamepad_state(runtime, &treadline_gamepad)
          && script_runtime_evaluate_diagnostic(
              runtime,
              "globalThis.__aimRoll=__treadlineDebug.pollInput();"
              "globalThis.pocSummary='TREADLINE-AIM-ROLL'",
              "<treadline-aim-roll>", &result));
    treadline_gamepad.buttons = UINT32_C(1) << 0u;
    treadline_gamepad.timestamp_ms++;
    CHECK(script_runtime_set_gamepad_state(runtime, &treadline_gamepad)
          && script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.resetInputProbe();"
              "globalThis.__aimToward=__treadlineDebug.pollInput();"
              "globalThis.pocSummary='TREADLINE-AIM-TOWARD'",
              "<treadline-aim-toward>", &result));
    treadline_gamepad.buttons = UINT32_C(1) << 2u;
    treadline_gamepad.timestamp_ms++;
    CHECK(script_runtime_set_gamepad_state(runtime, &treadline_gamepad)
          && script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.resetInputProbe();"
              "globalThis.__aimLeft=__treadlineDebug.pollInput();"
              "globalThis.pocSummary='TREADLINE-AIM-LEFT'",
              "<treadline-aim-left>", &result));
    treadline_gamepad.buttons = (UINT32_C(1) << 4u)
        | (UINT32_C(1) << 5u) | (UINT32_C(1) << 12u)
        | (UINT32_C(1) << 13u);
    treadline_gamepad.timestamp_ms++;
    CHECK(script_runtime_set_gamepad_state(runtime, &treadline_gamepad)
          && script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.resetInputProbe();"
              "const arcadeActionsCheck=__treadlineDebug.pollInput();"
              "const arcadeAwayCheck=globalThis.__aimAway;"
              "const arcadeRollCheck=globalThis.__aimRoll;"
              "const arcadeTowardCheck=globalThis.__aimToward;"
              "const arcadeAimLeftCheck=globalThis.__aimLeft;"
              "globalThis.pocSummary=arcadeAwayCheck.aimZ>.99"
              "&&Math.abs(arcadeAwayCheck.aimX)<.01"
              "&&arcadeRollCheck.aimX>.69&&arcadeRollCheck.aimZ>.69"
              "&&arcadeTowardCheck.aimZ<-.99"
              "&&arcadeAimLeftCheck.aimX<-.99&&arcadeActionsCheck.fire"
              "&&arcadeActionsCheck.secondary&&arcadeActionsCheck.gadget"
              "&&arcadeActionsCheck.ultimate"
              "?'TREADLINE-ARCADE-AIM':'TREADLINE-ARCADE-AIM-FAIL:'"
              "+JSON.stringify({arcadeAwayCheck,arcadeRollCheck,"
              "arcadeTowardCheck,arcadeAimLeftCheck,arcadeActionsCheck})",
              "<treadline-arcade-aim-check>", &result)
          && strcmp(result.summary, "TREADLINE-ARCADE-AIM") == 0);

    treadline_gamepad.buttons = (UINT32_C(1) << 0u)
        | (UINT32_C(1) << 1u) | (UINT32_C(1) << 2u)
        | (UINT32_C(1) << 4u)
        | (UINT32_C(1) << 5u);
    treadline_gamepad.axes[0] = INT16_MAX;
    treadline_gamepad.timestamp_ms++;
    CHECK(script_runtime_set_gamepad_state(runtime, &treadline_gamepad)
          && script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.selectControls(1);"
              "__treadlineDebug.selectAimAssist(0);"
              "__treadlineDebug.resetInputProbe();"
              "const classicControlsCheck=__treadlineDebug.pollInput();"
              "globalThis.pocSummary=classicControlsCheck.left===1"
              "&&classicControlsCheck.right===1&&classicControlsCheck.reverse"
              "&&classicControlsCheck.fire&&classicControlsCheck.secondary"
              "&&classicControlsCheck.aimX>.99?'TREADLINE-CLASSIC-CONTROLS'"
              ":'TREADLINE-CLASSIC-CONTROLS-FAIL:'"
              "+JSON.stringify(classicControlsCheck)",
              "<treadline-classic-controls>", &result)
          && strcmp(result.summary, "TREADLINE-CLASSIC-CONTROLS") == 0);

    treadline_gamepad.buttons = UINT32_C(1) << 3u;
    treadline_gamepad.axes[0] = treadline_gamepad.axes[1] = 0;
    treadline_gamepad.timestamp_ms++;
    CHECK(script_runtime_set_gamepad_state(runtime, &treadline_gamepad)
          && script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.start();__treadlineDebug.freezeBots(true);"
              "for(let id=2;id<6;id++)__treadlineDebug.setTankActive(id,false);"
              "__treadlineDebug.setTankPosition(0,0,0);"
              "__treadlineDebug.setTankHeading(0,0);"
              "__treadlineDebug.setTankPosition(1,Math.sin(Math.PI/9)*4,"
              "Math.cos(Math.PI/9)*4);"
              "__treadlineDebug.selectControls(0);"
              "__treadlineDebug.selectAimAssist(1);"
              "__treadlineDebug.resetInputProbe();"
              "globalThis.__snapInside=__treadlineDebug.pollInput();"
              "globalThis.pocSummary='TREADLINE-SNAP-INSIDE'",
              "<treadline-snap-inside>", &result));
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.setTankPosition(1,Math.sin(Math.PI/4)*4,"
              "Math.cos(Math.PI/4)*4);"
              "__treadlineDebug.selectAimAssist(1);"
              "__treadlineDebug.resetInputProbe();"
              "const snapOutsideCheck=__treadlineDebug.pollInput();"
              "const snapInsideCheck=globalThis.__snapInside;"
              "globalThis.pocSummary=snapInsideCheck.aimX>.15"
              "&&snapInsideCheck.aimZ>.9"
              "&&Math.abs(snapOutsideCheck.aimX)<.01"
              "&&snapOutsideCheck.aimZ>.99"
              "?'TREADLINE-SNAP-ASSIST':'TREADLINE-SNAP-ASSIST-FAIL:'"
              "+JSON.stringify({snapInsideCheck,snapOutsideCheck})",
              "<treadline-snap-assist>", &result)
          && strcmp(result.summary, "TREADLINE-SNAP-ASSIST") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.setTankPosition(1,Math.sin(Math.PI/9)*4,"
              "Math.cos(Math.PI/9)*4);"
              "__treadlineDebug.selectAimAssist(2);"
              "__treadlineDebug.resetInputProbe();"
              "const lockAcquireCheck=__treadlineDebug.pollInput();"
              "__treadlineDebug.setTankPosition(1,Math.sin(Math.PI/3)*4,"
              "Math.cos(Math.PI/3)*4);"
              "const lockTrackCheck=__treadlineDebug.pollInput();"
              "globalThis.pocSummary=lockAcquireCheck.lockTarget===1"
              "&&lockTrackCheck.lockTarget===1&&lockAcquireCheck.aimX>.3"
              "&&lockAcquireCheck.aimX<.4&&lockTrackCheck.aimX>.8"
              "?'TREADLINE-LOCK-ASSIST':'TREADLINE-LOCK-ASSIST-FAIL:'"
              "+JSON.stringify({lockAcquireCheck,lockTrackCheck})",
              "<treadline-lock-assist>", &result)
          && strcmp(result.summary, "TREADLINE-LOCK-ASSIST") == 0);
    treadline_gamepad.connected = false;
    treadline_gamepad.buttons = 0;
    treadline_gamepad.timestamp_ms++;
    CHECK(script_runtime_set_gamepad_state(runtime, &treadline_gamepad));
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.selectControls(0);"
              "__treadlineDebug.selectAimAssist(0);"
              "__treadlineDebug.resetInputProbe();"
              "for(const init of [{key:'ArrowUp',code:'ArrowUp'},"
              "{key:'l',code:'KeyL'},{key:' ',code:'Space'},"
              "{key:'Shift',code:'ShiftLeft'}])dispatchEvent("
              "new KeyboardEvent('keydown',{...init,cancelable:true}));"
              "const arcadeKeyboardCheck=__treadlineDebug.pollInput();"
              "for(const init of [{key:'ArrowUp',code:'ArrowUp'},"
              "{key:'l',code:'KeyL'},{key:' ',code:'Space'},"
              "{key:'Shift',code:'ShiftLeft'}])dispatchEvent("
              "new KeyboardEvent('keyup',{...init,cancelable:true}));"
              "__treadlineDebug.selectControls(1);"
              "__treadlineDebug.resetInputProbe();"
              "for(const init of [{key:'w',code:'KeyW'},"
              "{key:'ArrowRight',code:'ArrowRight'},"
              "{key:' ',code:'Space'},{key:'e',code:'KeyE'}])"
              "dispatchEvent(new KeyboardEvent('keydown',"
              "{...init,cancelable:true}));"
              "const classicKeyboardCheck=__treadlineDebug.pollInput();"
              "for(const init of [{key:'w',code:'KeyW'},"
              "{key:'ArrowRight',code:'ArrowRight'},"
              "{key:' ',code:'Space'},{key:'e',code:'KeyE'}])"
              "dispatchEvent(new KeyboardEvent('keyup',"
              "{...init,cancelable:true}));"
              "globalThis.pocSummary=arcadeKeyboardCheck.left===1"
              "&&arcadeKeyboardCheck.right===1"
              "&&!arcadeKeyboardCheck.reverse&&arcadeKeyboardCheck.aimX>.99"
              "&&arcadeKeyboardCheck.fire&&arcadeKeyboardCheck.secondary"
              "&&classicKeyboardCheck.left===1"
              "&&classicKeyboardCheck.right===1"
              "&&!classicKeyboardCheck.reverse&&classicKeyboardCheck.aimX>.99"
              "&&classicKeyboardCheck.fire&&classicKeyboardCheck.secondary"
              "?'TREADLINE-KEYBOARD-SCHEMES'"
              ":'TREADLINE-KEYBOARD-SCHEMES-FAIL:'"
              "+JSON.stringify({arcadeKeyboardCheck,classicKeyboardCheck})",
              "<treadline-keyboard-schemes>", &result)
          && strcmp(result.summary, "TREADLINE-KEYBOARD-SCHEMES") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.selectControls(0);"
              "__treadlineDebug.selectAimAssist(1);"
              "__treadlineDebug.savePreferences();"
              "__treadlineDebug.start();"
              "globalThis.pocSummary='TREADLINE-CONTROLS-RESET'",
              "<treadline-controls-reset>", &result));
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "const drawBefore=__tilefinchWebGLDiagnostics.drawCalls;"
              "__treadlineDebug.step(1);"
              "const drawAfter=__tilefinchWebGLDiagnostics.drawCalls;"
              "const indicator=__treadlineDebug.snapshot();"
              "const ix=indicator.objectiveIndicatorX-160;"
              "const iy=indicator.objectiveIndicatorY-90;"
              "globalThis.pocSummary=drawAfter-drawBefore===3"
              "&&ix*ix+iy*iy>=57*57"
              "?'TREADLINE-RETAINED-HUD-DRAW'"
              ":'TREADLINE-HUD-DRAW-FAIL:'"
              "+JSON.stringify([drawAfter-drawBefore,ix,iy])",
              "<treadline-retained-hud-draw>", &result)
          && strcmp(result.summary, "TREADLINE-RETAINED-HUD-DRAW") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "const delayed=__treadlineDebug.delayedFrame(.25);"
              "globalThis.pocSummary=Math.abs(delayed-1/30)<.0001"
              "?'TREADLINE-DELAY-BOUNDED':'TREADLINE-DELAY-REPLAYED:'+delayed",
              "<treadline-delayed-frame>", &result)
          && strcmp(result.summary, "TREADLINE-DELAY-BOUNDED") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "const authored=['score','arena','armor','gadget'].map(id=>"
              "document.getElementById(id).textContent).join('|');"
              "const transition=__treadlineDebug.completeArenaTransition();"
              "const after=['score','arena','armor','gadget'].map(id=>"
              "document.getElementById(id).textContent).join('|');"
              "globalThis.pocSummary=transition.transitioned"
              "&&transition.authoredWrites===0&&authored===after"
              "?'TREADLINE-ARENA-TRANSITION-DOM-FREE'"
              ":'TREADLINE-ARENA-TRANSITION-DOM-MUTATED:'"
              "+JSON.stringify([transition,authored,after])",
              "<treadline-arena-transition>", &result)
          && strcmp(result.summary,
                    "TREADLINE-ARENA-TRANSITION-DOM-FREE") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.start();"
              "globalThis.pocSummary='TREADLINE-POST-TRANSITION-RESET'",
              "<treadline-post-transition-reset>", &result)
          && strcmp(result.summary,
                    "TREADLINE-POST-TRANSITION-RESET") == 0);
    bool repeated_instance_ok = script_runtime_evaluate_diagnostic(
              runtime,
              "const replayGl=document.querySelector('canvas').getContext('webgl');"
              "const replayA=new Uint8Array(320*180*4),"
              "replayB=new Uint8Array(320*180*4);"
              "__treadlineDebug.freezeBots(true);"
              "for(let id=2;id<6;id++)__treadlineDebug.setTankActive(id,false);"
              "__treadlineDebug.setTankPosition(0,0,-5.8);"
              "__treadlineDebug.setTankPosition(1,-1.5,-3.5);"
              "__treadlineDebug.step(1);"
              "const replayStateA=__treadlineDebug.snapshot();"
              "replayGl.readPixels(0,0,320,180,replayGl.RGBA,"
              "replayGl.UNSIGNED_BYTE,replayA);"
              "__treadlineDebug.setTankPosition(1,1.5,-3.5);"
              "__treadlineDebug.step(1);"
              "const replayStateB=__treadlineDebug.snapshot();"
              "replayGl.readPixels(0,0,320,180,replayGl.RGBA,"
              "replayGl.UNSIGNED_BYTE,replayB);"
              "let replayChanged=0;"
              "for(let at=0;at<replayA.length;at++)"
              "if(replayA[at]!==replayB[at])replayChanged++;"
              "globalThis.pocSummary=replayChanged>64"
              "?'TREADLINE-REPEATED-INSTANCE-LIVE'"
              ":'TREADLINE-REPEATED-INSTANCE-STALE:'"
              "+JSON.stringify([replayChanged,replayStateA,replayStateB])",
              "<treadline-repeated-instance>", &result);
    if (!repeated_instance_ok
        || strcmp(result.summary,
                  "TREADLINE-REPEATED-INSTANCE-LIVE") != 0)
        fprintf(stderr, "treadline repeated instance summary=%s error=%s\n",
                result.summary, result.error);
    CHECK(repeated_instance_ok
          && strcmp(result.summary,
                    "TREADLINE-REPEATED-INSTANCE-LIVE") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.freezeBots(false);__treadlineDebug.start();"
              "__treadlineDebug.step(2);"
              "globalThis.pocSummary='TREADLINE-INSTANCE-RESET'",
              "<treadline-instance-reset>", &result)
          && strcmp(result.summary, "TREADLINE-INSTANCE-RESET") == 0);
    bool treadline_hud_alpha_ok = script_runtime_evaluate_diagnostic(
              runtime,
              "const hudGl=document.querySelector('canvas').getContext('webgl');"
              "__treadlineDebug.step(10);const hud=__treadlineDebug.snapshot();"
              "const hudPixels=new Uint8Array(100*20*4);"
              "hudGl.readPixels(0,160,100,20,hudGl.RGBA,hudGl.UNSIGNED_BYTE,hudPixels);"
              "let hudInk=0;for(let at=0;at<hudPixels.length;at+=4)"
              "if(hudPixels[at]>220&&hudPixels[at+1]>230&&hudPixels[at+2]>230)hudInk++;"
              "globalThis.pocSummary=hudGl.isEnabled(hudGl.BLEND)"
              "&&hud.hudCharacters>0&&hud.hudPrimitives>hud.hudCharacters"
              "&&hudInk>10"
              "&&hudGl._textureCount===0"
              "?'TREADLINE-HUD-INK':'TREADLINE-HUD-BLOCKS:'"
              "+JSON.stringify(hud)+'|'+hudGl._textureCount+'|ink='+hudInk",
              "<treadline-hud-ink>", &result);
    if (!treadline_hud_alpha_ok
        || strcmp(result.summary, "TREADLINE-HUD-INK") != 0)
        fprintf(stderr, "treadline HUD summary=%s error=%s\n",
                result.summary, result.error);
    CHECK(treadline_hud_alpha_ok
          && strcmp(result.summary, "TREADLINE-HUD-INK") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "const hudUploadsBefore=__treadlineDebug.snapshot();"
              "__treadlineDebug.setCommandMeter(50);"
              "__treadlineDebug.step(1);"
              "const hudUploadsAfter=__treadlineDebug.snapshot();"
              "globalThis.pocSummary="
              "hudUploadsAfter.hudIndicatorUploads"
              ">hudUploadsBefore.hudIndicatorUploads"
              "&&hudUploadsAfter.hudTextUploads===hudUploadsBefore.hudTextUploads"
              "?'TREADLINE-HUD-SPLIT':'TREADLINE-HUD-SPLIT-FAIL:'"
              "+JSON.stringify([hudUploadsBefore,hudUploadsAfter])",
              "<treadline-hud-split>", &result)
          && strcmp(result.summary, "TREADLINE-HUD-SPLIT") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "const movementStart=__treadlineDebug.snapshot();"
              "__treadlineDebug.setKeyboard('w',true);"
              "__treadlineDebug.step(24);"
              "__treadlineDebug.setKeyboard('w',false);"
              "const movementEnd=__treadlineDebug.snapshot();"
              "globalThis.pocSummary=movementEnd.playerZ>movementStart.playerZ+.5"
              "&&movementEnd.inputSource==='keyboard'"
              "?'TREADLINE-KEYBOARD':'TREADLINE-KEYBOARD-FAIL:'"
              "+JSON.stringify(movementStart)+'|'+JSON.stringify(movementEnd)",
              "<treadline-keyboard>", &result)
          && strcmp(result.summary, "TREADLINE-KEYBOARD") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.setKeyboard('fire',true);"
              "__treadlineDebug.step(1);"
              "__treadlineDebug.setKeyboard('fire',false);"
              "__treadlineDebug.step(1);"
              "const fired=__treadlineDebug.snapshot();"
              "globalThis.pocSummary=fired.bullets>0"
              "&&fired.shots>0"
              "&&fired.bullets<=32&&fired.particles<=48"
              "&&fired.vertices<=4096&&fired.indices<=6144"
              "?'TREADLINE-FIRED':'TREADLINE-FIRE-FAIL:'"
              "+JSON.stringify(fired)",
              "<treadline-fire>", &result)
          && strcmp(result.summary, "TREADLINE-FIRED") == 0);
    CHECK(script_runtime_evaluate_diagnostic(runtime,
              "(()=>{const d=__treadlineDebug;"
              "d.selectMode(3);let exact=true,warmFloors=0;"
              "for(const wave of [1,2,5,999,5]){d.setWave(wave);"
              "for(let difficulty=0;difficulty<3;difficulty++)"
              "for(const values of d.botDifficultyTables){"
              "const tank={difficulty},level=Math.min(2,difficulty+Math.max(0,wave-1)*.16),"
              "lower=Math.floor(level),upper=Math.min(2,lower+1),"
              "expected=values[lower]+(values[upper]-values[lower])*(level-lower);"
              "if(d.botDifficultyValue(values,tank)!==expected)exact=false;"
              "const floor=Math.floor;Math.floor=function(v){warmFloors++;return floor(v)};"
              "try{for(let n=0;n<16;n++)"
              "if(d.botDifficultyValue(values,tank)!==expected)exact=false}"
              "finally{Math.floor=floor}}}"
              "d.selectMode(1);for(const values of d.botDifficultyTables)"
              "for(let difficulty=0;difficulty<3;difficulty++)"
              "if(d.botDifficultyValue(values,{difficulty})!==values[difficulty])exact=false;"
              "d.selectMode(0);d.start();globalThis.pocSummary=exact&&warmFloors===0"
              "?'TREADLINE-DIFFICULTY-CACHE':'TREADLINE-DIFFICULTY-CACHE-FAIL:'+warmFloors})()",
              "<treadline-difficulty-cache>", &result)
          && strcmp(result.summary, "TREADLINE-DIFFICULTY-CACHE") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.selectClass(0);__treadlineDebug.start();"
              "const classScout=__treadlineDebug.snapshot();"
              "__treadlineDebug.selectClass(1);__treadlineDebug.start();"
              "const classStriker=__treadlineDebug.snapshot();"
              "__treadlineDebug.selectClass(2);__treadlineDebug.start();"
              "const classBulwark=__treadlineDebug.snapshot();"
              "globalThis.pocSummary=classScout.className==='SCOUT'&&classScout.maxArmor===70"
              "&&classStriker.className==='STRIKER'&&classStriker.maxArmor===100"
              "&&classBulwark.className==='BULWARK'&&classBulwark.maxArmor===150"
              "&&document.getElementById('class-choice').textContent"
              ".includes('BULWARK')"
              "?'TREADLINE-CLASSES':'TREADLINE-CLASS-FAIL:'"
              "+[classScout,classStriker,classBulwark].map(JSON.stringify).join('|')",
              "<treadline-classes>", &result)
          && strcmp(result.summary, "TREADLINE-CLASSES") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.selectClass(0);__treadlineDebug.start();"
              "__treadlineDebug.freezeBots(true);"
              "const scoutStart=__treadlineDebug.snapshot();"
              "__treadlineDebug.setKeyboard('w',true);"
              "__treadlineDebug.stepSimulation(30);"
              "__treadlineDebug.setKeyboard('w',false);"
              "const scoutEnd=__treadlineDebug.snapshot();"
              "__treadlineDebug.selectClass(2);__treadlineDebug.start();"
              "__treadlineDebug.freezeBots(true);"
              "const bulwarkStart=__treadlineDebug.snapshot();"
              "__treadlineDebug.setKeyboard('w',true);"
              "__treadlineDebug.stepSimulation(30);"
              "__treadlineDebug.setKeyboard('w',false);"
              "const bulwarkEnd=__treadlineDebug.snapshot();"
              "const scoutTravel=scoutEnd.playerZ-scoutStart.playerZ;"
              "const bulwarkTravel=bulwarkEnd.playerZ-bulwarkStart.playerZ;"
              "globalThis.pocSummary=scoutTravel>bulwarkTravel+.45"
              "&&bulwarkTravel>.7"
              "?'TREADLINE-CLASS-MOVEMENT':'TREADLINE-CLASS-MOVEMENT-FAIL:'"
              "+scoutTravel+'|'+bulwarkTravel",
              "<treadline-class-movement>", &result)
          && strcmp(result.summary, "TREADLINE-CLASS-MOVEMENT") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.selectClass(0);__treadlineDebug.start();"
              "__treadlineDebug.freezeBots(true);__treadlineDebug.fireSecondary();"
              "const secondaryScout=__treadlineDebug.snapshot();"
              "__treadlineDebug.selectClass(1);__treadlineDebug.start();"
              "__treadlineDebug.freezeBots(true);__treadlineDebug.fireSecondary();"
              "const secondaryStriker=__treadlineDebug.snapshot();"
              "__treadlineDebug.selectClass(2);__treadlineDebug.start();"
              "__treadlineDebug.freezeBots(true);__treadlineDebug.fireSecondary();"
              "const secondaryBulwark=__treadlineDebug.snapshot();"
              "globalThis.pocSummary=secondaryScout.bullets===3"
              "&&secondaryScout.maxBulletDamage===11"
              "&&secondaryStriker.bullets===1&&secondaryStriker.piercingBullets===1"
              "&&secondaryStriker.bypassBullets===1&&secondaryStriker.maxBulletDamage===46"
              "&&secondaryBulwark.bullets===5&&secondaryBulwark.maxBulletDamage===10"
              "&&secondaryScout.bullets<=32&&secondaryBulwark.bullets<=32"
              "?'TREADLINE-SECONDARIES':'TREADLINE-SECONDARY-FAIL:'"
              "+[secondaryScout,secondaryStriker,secondaryBulwark]"
              ".map(JSON.stringify).join('|')",
              "<treadline-secondaries>", &result)
          && strcmp(result.summary, "TREADLINE-SECONDARIES") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.selectClass(1);__treadlineDebug.start();"
              "__treadlineDebug.freezeBots(true);"
              "__treadlineDebug.damagePlayerFrom('FRONT',40);"
              "const front=__treadlineDebug.snapshot();"
              "__treadlineDebug.start();__treadlineDebug.freezeBots(true);"
              "__treadlineDebug.damagePlayerFrom('SIDE',40);"
              "const side=__treadlineDebug.snapshot();"
              "__treadlineDebug.start();__treadlineDebug.freezeBots(true);"
              "__treadlineDebug.damagePlayerFrom('REAR',40);"
              "const rear=__treadlineDebug.snapshot();"
              "globalThis.pocSummary=front.armor===74&&front.armorZone==='FRONT'"
              "&&side.armor===60&&side.armorZone==='SIDE'"
              "&&rear.armor===46&&rear.armorZone==='REAR'"
              "?'TREADLINE-ARMOR-ZONES':'TREADLINE-ARMOR-FAIL:'"
              "+[front,side,rear].map(JSON.stringify).join('|')",
              "<treadline-armor-zones>", &result)
          && strcmp(result.summary, "TREADLINE-ARMOR-ZONES") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.selectClass(0);__treadlineDebug.start();"
              "__treadlineDebug.freezeBots(true);"
              "__treadlineDebug.setCommandEnabled(false);"
              "__treadlineDebug.setCommandMeter(100);"
              "__treadlineDebug.activateCommand();"
              "const disabled=__treadlineDebug.snapshot();"
              "__treadlineDebug.setCommandEnabled(true);"
              "__treadlineDebug.setCommandMeter(100);"
              "__treadlineDebug.activateCommand();"
              "const enabled=__treadlineDebug.snapshot();"
              "globalThis.pocSummary=!disabled.commandEnabled"
              "&&disabled.commandMeter===100&&disabled.commandBuff===0"
              "&&enabled.commandEnabled&&enabled.commandMeter===0"
              "&&enabled.commandBuff>0"
              "&&document.getElementById('command-choice').textContent"
              ".includes('On')"
              "?'TREADLINE-COMMAND':'TREADLINE-COMMAND-FAIL:'"
              "+JSON.stringify(disabled)+'|'+JSON.stringify(enabled)",
              "<treadline-command>", &result)
          && strcmp(result.summary, "TREADLINE-COMMAND") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.selectClass(0);__treadlineDebug.start();"
              "__treadlineDebug.freezeBots(true);"
              "dispatchEvent(new KeyboardEvent('keydown',"
              "{key:'e',code:'KeyE',cancelable:true}));"
              "dispatchEvent(new KeyboardEvent('keyup',"
              "{key:'e',code:'KeyE',cancelable:true}));"
              "__treadlineDebug.step(1);"
              "const keyboardSecondary=__treadlineDebug.snapshot();"
              "__treadlineDebug.setCommandEnabled(true);"
              "__treadlineDebug.setCommandMeter(100);"
              "dispatchEvent(new KeyboardEvent('keydown',"
              "{key:'q',code:'KeyQ',cancelable:true}));"
              "dispatchEvent(new KeyboardEvent('keyup',"
              "{key:'q',code:'KeyQ',cancelable:true}));"
              "__treadlineDebug.step(1);"
              "const keyboardCommand=__treadlineDebug.snapshot();"
              "globalThis.pocSummary=keyboardSecondary.bullets===3"
              "&&keyboardSecondary.inputSource==='keyboard'"
              "&&keyboardCommand.commandBuff>0&&keyboardCommand.commandMeter===0"
              "?'TREADLINE-COMBAT-KEYS':'TREADLINE-COMBAT-KEYS-FAIL:'"
              "+JSON.stringify(keyboardSecondary)+'|'"
              "+JSON.stringify(keyboardCommand)",
              "<treadline-combat-keys>", &result)
          && strcmp(result.summary, "TREADLINE-COMBAT-KEYS") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.probeRicochet();"
              "const firstImpact=__treadlineDebug.snapshot();"
              "__treadlineDebug.probeSecondImpact();"
              "const secondImpact=__treadlineDebug.snapshot();"
              "globalThis.pocSummary=firstImpact.ricochets===1"
              "&&firstImpact.bullets===1&&secondImpact.ricochets===1"
              "&&secondImpact.bullets===0"
              "?'TREADLINE-RICOCHET':'TREADLINE-RICOCHET-FAIL:'"
              "+JSON.stringify(firstImpact)+'|'+JSON.stringify(secondImpact)",
              "<treadline-ricochet>", &result)
          && strcmp(result.summary, "TREADLINE-RICOCHET") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "const barriersBefore=__treadlineDebug.snapshot().barriers;"
              "__treadlineDebug.probeBarrier();"
              "const barrierAfter=__treadlineDebug.snapshot();"
              "globalThis.pocSummary=barrierAfter.barriers===barriersBefore-1"
              "&&barrierAfter.barriersBroken===1"
              "&&barrierAfter.staticIndices>0"
              "?'TREADLINE-BARRIER':'TREADLINE-BARRIER-FAIL:'"
              "+JSON.stringify(barrierAfter)",
              "<treadline-barrier>", &result)
          && strcmp(result.summary, "TREADLINE-BARRIER") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.clearGadgetEffects();"
              "__treadlineDebug.activateGadget('MINES');"
              "const mine=__treadlineDebug.snapshot();"
              "__treadlineDebug.clearGadgetEffects();"
              "__treadlineDebug.activateGadget('SMOKE');"
              "const smoke=__treadlineDebug.snapshot();"
              "__treadlineDebug.clearGadgetEffects();"
              "__treadlineDebug.activateGadget('SHIELD');"
              "const shield=__treadlineDebug.snapshot();"
              "__treadlineDebug.clearGadgetEffects();"
              "__treadlineDebug.activateGadget('REPAIR DRONE');"
              "const repair=__treadlineDebug.snapshot();"
              "__treadlineDebug.clearGadgetEffects();"
              "__treadlineDebug.activateGadget('BOOST TREADS');"
              "const boost=__treadlineDebug.snapshot();"
              "globalThis.pocSummary=mine.mines===1&&mine.mines<=12"
              "&&smoke.smoke===1&&smoke.smoke<=6&&shield.shield>0"
              "&&repair.repair>0&&boost.boost>0&&boost.gadgetCooldown>0"
              "&&boost.vertices<=4096&&boost.indices<=6144"
              "?'TREADLINE-GADGETS':'TREADLINE-GADGETS-FAIL:'"
              "+[mine,smoke,shield,repair,boost].map(JSON.stringify).join('|')",
              "<treadline-gadgets>", &result)
          && strcmp(result.summary, "TREADLINE-GADGETS") == 0);
    bool treadline_bot_roles_ok = script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.selectMode(1);"
              "__treadlineDebug.selectDifficulty(2);"
              "__treadlineDebug.start();__treadlineDebug.freezeBots(false);"
              "for(let id=2;id<5;id++)__treadlineDebug.setTankPosition(id,7,7-id);"
              "const allyBefore=__treadlineDebug.tankState(1);"
              "__treadlineDebug.stepSimulation(90);"
              "const allyAfter=__treadlineDebug.tankState(1);"
              "__treadlineDebug.selectMode(2);__treadlineDebug.start();"
              "const ambusher=__treadlineDebug.tankState(1);"
              "globalThis.pocSummary=allyBefore.role==='CAPTURE'"
              "&&allyAfter.x*allyAfter.x+allyAfter.z*allyAfter.z"
              "<allyBefore.x*allyBefore.x+allyBefore.z*allyBefore.z"
              "&&ambusher.role==='AMBUSH'"
              "&&document.getElementById('difficulty-choice').textContent"
              ".includes('ACE')"
              "?'TREADLINE-BOT-ROLES':'TREADLINE-BOT-ROLES-FAIL:'"
              "+JSON.stringify(allyBefore)+'|'+JSON.stringify(allyAfter)"
              "+'|'+JSON.stringify(ambusher)",
              "<treadline-bot-roles>", &result);
    if (!treadline_bot_roles_ok
        || strcmp(result.summary, "TREADLINE-BOT-ROLES") != 0)
        fprintf(stderr, "treadline roles summary=%s error=%s\n",
                result.summary, result.error);
    CHECK(treadline_bot_roles_ok
          && strcmp(result.summary, "TREADLINE-BOT-ROLES") == 0);
    bool treadline_bot_separation_ok = script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.selectMode(0);"
              "__treadlineDebug.selectDifficulty(0);"
              "__treadlineDebug.start();__treadlineDebug.freezeBots(false);"
              "for(let id=2;id<6;id++)__treadlineDebug.setTankActive(id,false);"
              "__treadlineDebug.setTankPosition(0,0,-5.8);"
              "__treadlineDebug.setTankPosition(1,.3,-5.8);"
              "let priorBot=__treadlineDebug.tankState(1),movingFrames=0;"
              "for(let frame=0;frame<90;frame++){"
              "__treadlineDebug.stepSimulation(1);"
              "const bot=__treadlineDebug.tankState(1);"
              "const dx=bot.x-priorBot.x,dz=bot.z-priorBot.z;"
              "if(dx*dx+dz*dz>.000001)movingFrames++;priorBot=bot;}"
              "const separatedBot=__treadlineDebug.tankState(1);"
              "const separatedPlayer=__treadlineDebug.tankState(0);"
              "const sx=separatedBot.x-separatedPlayer.x;"
              "const sz=separatedBot.z-separatedPlayer.z;"
              "const separation=Math.sqrt(sx*sx+sz*sz);"
              "globalThis.pocSummary=separatedBot.active&&separation>=2.05"
              "&&movingFrames>=55"
              "?'TREADLINE-BOT-SEPARATION':'TREADLINE-BOT-STUCK:'"
              "+JSON.stringify(separatedBot)+'|'+separation+'|'+movingFrames",
              "<treadline-bot-separation>", &result);
    if (!treadline_bot_separation_ok
        || strcmp(result.summary, "TREADLINE-BOT-SEPARATION") != 0)
        fprintf(stderr, "treadline separation summary=%s error=%s\n",
                result.summary, result.error);
    CHECK(treadline_bot_separation_ok
          && strcmp(result.summary, "TREADLINE-BOT-SEPARATION") == 0);
    bool treadline_tank_contact_ok = script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.start();__treadlineDebug.freezeBots(false);"
              "for(let id=2;id<6;id++)__treadlineDebug.setTankActive(id,false);"
              "__treadlineDebug.setTankPosition(0,0,-5.8);"
              "__treadlineDebug.setTankPosition(1,.3,-5.8);"
              "for(let frame=0;frame<24;frame++)"
              "__treadlineDebug.stepSimulation(1);"
              "const clearance=__treadlineDebug.tankPairClearance();"
              "globalThis.pocSummary=clearance>=-.001"
              "?'TREADLINE-TANK-CONTACT':'TREADLINE-TANK-OVERLAP:'"
              "+clearance",
              "<treadline-tank-contact>", &result);
    if (!treadline_tank_contact_ok
        || strcmp(result.summary, "TREADLINE-TANK-CONTACT") != 0)
        fprintf(stderr, "treadline contact summary=%s error=%s\n",
                result.summary, result.error);
    CHECK(treadline_tank_contact_ok
          && strcmp(result.summary, "TREADLINE-TANK-CONTACT") == 0);
    bool treadline_bot_standoff_ok = script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.selectMode(0);"
              "__treadlineDebug.selectDifficulty(0);"
              "__treadlineDebug.start();__treadlineDebug.freezeBots(false);"
              "for(let id=2;id<6;id++)__treadlineDebug.setTankActive(id,false);"
              "__treadlineDebug.setTankPosition(0,0,-5.8);"
              "__treadlineDebug.setTankPosition(1,.35,-5.8);"
              "let reached=false,backoffAfterClear=0,orbitFrames=0;"
              "let minimumDistance=99,maximumDistance=0;"
              "let firstAngle=0,lastAngle=0;"
              "for(let frame=0;frame<180;frame++){"
              "__treadlineDebug.stepSimulation(1);"
              "const player=__treadlineDebug.tankState(0);"
              "const bot=__treadlineDebug.tankState(1);"
              "const dx=bot.x-player.x,dz=bot.z-player.z;"
              "const distance=Math.sqrt(dx*dx+dz*dz);"
              "if(!reached&&bot.standoff&&!bot.backingOff&&distance>=2.55){"
              "reached=true;firstAngle=Math.atan2(dx,dz);}"
              "if(reached){if(bot.backingOff)backoffAfterClear++;"
              "minimumDistance=Math.min(minimumDistance,distance);"
              "maximumDistance=Math.max(maximumDistance,distance);"
              "if(bot.standoff){orbitFrames++;lastAngle=Math.atan2(dx,dz);}}}"
              "const finalPlayer=__treadlineDebug.tankState(0);"
              "const finalBot=__treadlineDebug.tankState(1);"
              "const finalDx=finalBot.x-finalPlayer.x;"
              "const finalDz=finalBot.z-finalPlayer.z;"
              "const finalDistance=Math.sqrt(finalDx*finalDx+finalDz*finalDz);"
              "let swept=Math.abs(lastAngle-firstAngle);"
              "if(swept>Math.PI)swept=Math.PI*2-swept;"
              "globalThis.pocSummary=reached&&backoffAfterClear<=2"
              "&&orbitFrames>=45&&swept>.18&&minimumDistance>=2.05"
              "&&maximumDistance<=3.75&&finalDistance>=2.25"
              "?'TREADLINE-BOT-STANDOFF':'TREADLINE-BOT-STANDOFF-FAIL:'"
              "+[reached,backoffAfterClear,orbitFrames,swept,minimumDistance,"
              "maximumDistance,finalDistance,"
              "JSON.stringify(finalBot)].join('|')",
              "<treadline-bot-standoff>", &result);
    if (!treadline_bot_standoff_ok
        || strcmp(result.summary, "TREADLINE-BOT-STANDOFF") != 0)
        fprintf(stderr, "treadline standoff summary=%s error=%s\n",
                result.summary, result.error);
    CHECK(treadline_bot_standoff_ok
          && strcmp(result.summary, "TREADLINE-BOT-STANDOFF") == 0);
    bool treadline_bot_obstacle_ok = script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.start();__treadlineDebug.freezeBots(false);"
              "for(let id=2;id<6;id++)__treadlineDebug.setTankActive(id,false);"
              "__treadlineDebug.setTankPosition(0,-3.65,-5.8);"
              "__treadlineDebug.setTankPosition(1,-3.65,-.6);"
              "__treadlineDebug.setTankHeading(1,Math.PI);"
              "let priorObstacleBot=__treadlineDebug.tankState(1),"
              "obstacleMovingFrames=0;"
              "for(let frame=0;frame<180;frame++){"
              "__treadlineDebug.stepSimulation(1);"
              "const bot=__treadlineDebug.tankState(1);"
              "const dx=bot.x-priorObstacleBot.x,dz=bot.z-priorObstacleBot.z;"
              "if(dx*dx+dz*dz>.000001)obstacleMovingFrames++;"
              "priorObstacleBot=bot;}"
              "const escapedBot=__treadlineDebug.tankState(1);"
              "globalThis.pocSummary=escapedBot.active&&escapedBot.z<-2.15"
              "&&escapedBot.blockedTime<.4&&obstacleMovingFrames>=105"
              "?'TREADLINE-BOT-OBSTACLE':'TREADLINE-BOT-OBSTACLE-STUCK:'"
              "+JSON.stringify(escapedBot)+'|'+obstacleMovingFrames",
              "<treadline-bot-obstacle>", &result);
    if (!treadline_bot_obstacle_ok
        || strcmp(result.summary, "TREADLINE-BOT-OBSTACLE") != 0)
        fprintf(stderr, "treadline obstacle summary=%s error=%s\n",
                result.summary, result.error);
    CHECK(treadline_bot_obstacle_ok
          && strcmp(result.summary, "TREADLINE-BOT-OBSTACLE") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.selectMode(1);__treadlineDebug.start();"
              "__treadlineDebug.freezeBots(true);"
              "__treadlineDebug.setTankPosition(0,0,0);"
              "__treadlineDebug.setTankPosition(1,.5,0);"
              "for(let id=2;id<5;id++)__treadlineDebug.setTankPosition(id,7,7-id);"
              "__treadlineDebug.stepSimulation(60);"
              "const control=__treadlineDebug.snapshot();"
              "__treadlineDebug.selectMode(2);__treadlineDebug.start();"
              "__treadlineDebug.freezeBots(true);"
              "__treadlineDebug.setTankPosition(0,0,-6);"
              "for(let id=1;id<5;id++)__treadlineDebug.setTankPosition(id,7,7-id);"
              "__treadlineDebug.stepSimulation(60);"
              "const convoy=__treadlineDebug.snapshot();"
              "globalThis.pocSummary=control.gameMode===1"
              "&&control.blueTanks===2&&control.redTanks===3"
              "&&control.blueControl>5&&convoy.gameMode===2"
              "&&convoy.convoyActive&&convoy.convoyProgress>0"
              "&&convoy.blueTanks===1&&convoy.redTanks===4"
              "?'TREADLINE-MODES':'TREADLINE-MODES-FAIL:'"
              "+JSON.stringify(control)+'|'+JSON.stringify(convoy)",
              "<treadline-modes>", &result)
          && strcmp(result.summary, "TREADLINE-MODES") == 0);
    bool treadline_onslaught_ok = script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.selectMode(3);__treadlineDebug.start();"
              "const forgeStart=__treadlineDebug.snapshot();"
              "__treadlineDebug.step(29);"
              "const forgeHeld=__treadlineDebug.snapshot();"
              "__treadlineDebug.step(320);"
              "const forgeDone=__treadlineDebug.snapshot();"
              "__treadlineDebug.freezeBots(true);"
              "__treadlineDebug.step(8);"
              "const waveOne=__treadlineDebug.snapshot();"
              "const repeatBefore="
              "__tilefinchWebGLDiagnostics.repeatedCommandListExecutions;"
              "__treadlineDebug.destroyTank(1);"
              "const chained=__treadlineDebug.snapshot();"
              "__treadlineDebug.damagePlayerFrom('FRONT',8);"
              "const reset=__treadlineDebug.snapshot();"
              "let finalEnemy=0;for(let id=2;id<6;id++){"
              "if(__treadlineDebug.tankState(id)?.active)finalEnemy=id;}"
              "for(let id=2;id<6;id++){"
              "if(id!==finalEnemy&&__treadlineDebug.tankState(id)?.active)"
              "__treadlineDebug.destroyTank(id);}"
              "const beforeFinal=__treadlineDebug.snapshot();"
              "__treadlineDebug.destroyTank(finalEnemy);"
              "const beatStart=__treadlineDebug.snapshot();"
              "__treadlineDebug.stepSimulation(10);"
              "const beatMiddle=__treadlineDebug.snapshot();"
              "__treadlineDebug.stepSimulation(18);"
              "const beatEnd=__treadlineDebug.snapshot();"
              "__treadlineDebug.stepSimulation(90);"
              "__treadlineDebug.step(8);"
              "const waveTwo=__treadlineDebug.snapshot();"
              "const saved=JSON.parse(localStorage.getItem('treadline-settings-v1'));"
              "const slowedSim=beatMiddle.simTime-beatStart.simTime;"
              "const elapsedWall=beatMiddle.wallTime-beatStart.wallTime;"
              "globalThis.pocSummary=forgeStart.mode==='generating'"
              "&&forgeStart.arenaGenerationPhase===1"
              "&&forgeHeld.mode==='generating'&&forgeHeld.arenaGenerationAge<.5"
              "&&forgeDone.mode==='playing'&&forgeDone.arenaGenerationAge>=.5"
              "&&forgeDone.arenaGenerationPhase===0"
              "&&waveOne.gameMode===3&&waveOne.wave===1"
              "&&waveOne.multiplier===1&&waveOne.enemies>=3"
              "&&chained.multiplier===2&&chained.score>0"
              "&&reset.multiplier===1&&reset.damageTaken>0"
              "&&beforeFinal.enemies===1&&beatStart.mode==='playing'"
              "&&beatStart.pendingClear&&beatStart.killBeat>.3"
              "&&beatMiddle.mode==='playing'&&beatMiddle.pendingClear"
              "&&elapsedWall>.16&&slowedSim<elapsedWall*.35"
              "&&beatEnd.mode==='arena-clear'&&!beatEnd.pendingClear"
              "&&waveTwo.mode==='playing'&&waveTwo.wave===2"
              "&&waveTwo.multiplier>=1&&waveTwo.multiplier<=5"
              "&&waveTwo.enemies>=3&&waveTwo.hudIndicatorPrimitives<=12"
              "&&waveTwo.repeatedFrameCaptures<=waveOne.repeatedFrameCaptures+1"
              "&&__tilefinchWebGLDiagnostics.repeatedCommandListExecutions"
              ">repeatBefore"
              "&&saved.bestWave>=1&&saved.bestScore>=chained.score"
              "?'TREADLINE-ONSLAUGHT':'TREADLINE-ONSLAUGHT-FAIL:'"
              "+[JSON.stringify(forgeStart),JSON.stringify(forgeHeld),"
              "JSON.stringify(forgeDone),JSON.stringify(waveOne),JSON.stringify(chained),"
              "JSON.stringify(reset),JSON.stringify(beatStart),"
              "JSON.stringify(beatMiddle),JSON.stringify(beatEnd),"
              "JSON.stringify(waveTwo),JSON.stringify(saved)].join('|')",
              "<treadline-onslaught>", &result);
    if (!treadline_onslaught_ok
        || strcmp(result.summary, "TREADLINE-ONSLAUGHT") != 0)
        fprintf(stderr, "treadline onslaught summary=%s error=%s\n",
                result.summary, result.error);
    CHECK(treadline_onslaught_ok
          && strcmp(result.summary, "TREADLINE-ONSLAUGHT") == 0);
    bool treadline_telegraph_ok = script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.selectMode(0);"
              "__treadlineDebug.selectDifficulty(0);"
              "__treadlineDebug.start();__treadlineDebug.freezeBots(false);"
              "for(let id=3;id<6;id++)__treadlineDebug.setTankActive(id,false);"
              "__treadlineDebug.setTankPosition(0,0,-5.8);"
              "__treadlineDebug.setTankPosition(1,-1.4,-1);"
              "__treadlineDebug.setTankPosition(2,1.4,-1);"
              "const armedA=__treadlineDebug.armBotShot(1,false);"
              "const armedB=__treadlineDebug.armBotShot(2,false);"
              "__treadlineDebug.stepSimulation(12);"
              "const warning=__treadlineDebug.snapshot();"
              "const warningA=__treadlineDebug.tankState(1);"
              "const warningB=__treadlineDebug.tankState(2);"
              "__treadlineDebug.stepSimulation(72);"
              "const volley=__treadlineDebug.snapshot();"
              "globalThis.pocSummary=armedA&&armedB"
              "&&warning.botTelegraphs===2&&warning.botPlayerShots===0"
              "&&warningA.fireWindup>0&&warningB.fireWindup>0"
              "&&volley.botPlayerShots>=2"
              "&&volley.botTelegraphViolations===0"
              "&&volley.botVolleyMinimum>=.249"
              "?'TREADLINE-TELEGRAPH':'TREADLINE-TELEGRAPH-FAIL:'"
              "+JSON.stringify(warning)+'|'+JSON.stringify(warningA)"
              "+'|'+JSON.stringify(warningB)+'|'+JSON.stringify(volley)",
              "<treadline-telegraph>", &result);
    if (!treadline_telegraph_ok
        || strcmp(result.summary, "TREADLINE-TELEGRAPH") != 0)
        fprintf(stderr, "treadline telegraph summary=%s error=%s\n",
                result.summary, result.error);
    CHECK(treadline_telegraph_ok
          && strcmp(result.summary, "TREADLINE-TELEGRAPH") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.start();__treadlineDebug.freezeBots(true);"
              "__treadlineDebug.step(1);"
              "const baseTint=__treadlineDebug.tankInstanceTint(0);"
              "__treadlineDebug.damagePlayerFrom('SIDE',8);"
              "__treadlineDebug.step(1);"
              "const flashed=__treadlineDebug.tankState(0);"
              "const hitTint=__treadlineDebug.tankInstanceTint(0);"
              "const paintBases=[[.1,.92,.67],[1,.47,.16],[.22,.82,1],"
              "[.72,.4,1],[1,.84,.16],[.92,.92,1]];"
              "const paintBase=paintBases[__treadlineDebug.snapshot().paint];"
              "const flashRatio=Math.min(1,flashed.hitFlash/.12);"
              "const tintReference=new Float32Array(3);"
              "for(let at=0;at<3;at++)"
              "tintReference[at]=paintBase[at]+(1-paintBase[at])*flashRatio;"
              "const baseReference=new Float32Array(paintBase);"
              "globalThis.pocSummary=flashed.hitFlash>0&&baseTint&&hitTint"
              "&&baseTint.slice(0,3).every((v,i)=>v===baseReference[i])"
              "&&hitTint.slice(0,3).every((v,i)=>v===tintReference[i])"
              "?'TREADLINE-HIT-FLASH':'TREADLINE-HIT-FLASH-FAIL:'"
              "+JSON.stringify({flashed,baseTint,hitTint})",
              "<treadline-hit-flash>", &result)
          && strcmp(result.summary, "TREADLINE-HIT-FLASH") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.freezeBots(false);"
              "__treadlineDebug.selectMode(0);__treadlineDebug.start();"
              "__treadlineDebug.selectGadget(4);"
              "__treadlineDebug.selectDifficulty(2);"
              "globalThis.pocSummary="
              "document.getElementById('mode-choice').textContent"
              ".includes('SURVIVAL')"
              "&&document.getElementById('gadget-choice').textContent"
              ".includes('BOOST TREADS')"
              "&&document.getElementById('difficulty-choice').textContent"
              ".includes('ACE')"
              "?'TREADLINE-LOADOUT':'TREADLINE-LOADOUT-FAIL'",
              "<treadline-loadout>", &result)
          && strcmp(result.summary, "TREADLINE-LOADOUT") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.freezeBots(true);"
              "__treadlineDebug.selectCamera(0);"
              "const safetyBefore=__treadlineDebug.snapshot().cameraSafetyUpdates;"
              "__treadlineDebug.setTankHeading(0,Math.PI/2);"
              "__treadlineDebug.stepCamera(30);"
              "const stable=__treadlineDebug.snapshot();"
              "const right=__treadlineDebug.mapScreenAim(1,0);"
              "const left=__treadlineDebug.mapScreenAim(-1,0);"
              "__treadlineDebug.selectCamera(1);"
              "__treadlineDebug.stepCamera(60);"
              "const follow=__treadlineDebug.snapshot();"
              "globalThis.pocSummary=Math.abs(stable.cameraYaw)<.001"
              "&&stable.cameraSafetyUpdates-safetyBefore===30"
              "&&right.x>.99&&left.x<-.99&&Math.abs(right.z)<.001"
              "&&follow.cameraYaw>.5&&follow.cameraYaw<.9"
              "&&__treadlineDebug.cameraProgramsAligned()"
              "&&document.getElementById('camera-choice').textContent"
              ".includes('FOLLOW')"
              "?'TREADLINE-CAMERA':'TREADLINE-CAMERA-FAIL:'"
              "+JSON.stringify(stable)+'|'+JSON.stringify(right)"
              "+'|'+JSON.stringify(follow)",
              "<treadline-camera>", &result)
          && strcmp(result.summary, "TREADLINE-CAMERA") == 0);
    bool treadline_camera_pixels_ok = script_runtime_evaluate_diagnostic(
              runtime,
              "const cameraGl=document.querySelector('canvas').getContext('webgl');"
              "const cameraA=new Uint8Array(320*180*4),"
              "cameraB=new Uint8Array(320*180*4);"
              "__treadlineDebug.start();__treadlineDebug.freezeBots(true);"
              "for(let id=2;id<6;id++)__treadlineDebug.setTankActive(id,false);"
              "__treadlineDebug.setTankPosition(0,0,-5.8);"
              "__treadlineDebug.setTankPosition(1,1.5,-3.2);"
              "__treadlineDebug.selectCamera(0);__treadlineDebug.step(1);"
              "cameraGl.readPixels(0,0,320,180,cameraGl.RGBA,"
              "cameraGl.UNSIGNED_BYTE,cameraA);"
              "__treadlineDebug.setTankHeading(0,Math.PI/2);"
              "__treadlineDebug.selectCamera(1);"
              "__treadlineDebug.stepCamera(60);__treadlineDebug.step(1);"
              "cameraGl.readPixels(0,0,320,180,cameraGl.RGBA,"
              "cameraGl.UNSIGNED_BYTE,cameraB);"
              "let changed=0,redAX=0,redAN=0,redBX=0,redBN=0;"
              "for(let pixel=0;pixel<320*180;pixel++){const at=pixel*4;"
              "if(cameraA[at]!==cameraB[at]||cameraA[at+1]!==cameraB[at+1]"
              "||cameraA[at+2]!==cameraB[at+2])changed++;"
              "const x=pixel%320,y=(pixel/320)|0;"
              "if(y>24&&y<156&&cameraA[at]>170&&cameraA[at+1]>40"
              "&&cameraA[at+1]<150&&cameraA[at+2]<100){redAX+=x;redAN++;}"
              "if(y>24&&y<156&&cameraB[at]>170&&cameraB[at+1]>40"
              "&&cameraB[at+1]<150&&cameraB[at+2]<100){redBX+=x;redBN++;}}"
              "const redShift=redAN&&redBN?Math.abs(redAX/redAN-redBX/redBN):0;"
              "globalThis.pocSummary=changed>2000&&redAN>12&&redBN>12"
              "&&redShift>2&&__treadlineDebug.cameraProgramsAligned()"
              "?'TREADLINE-CAMERA-PIXELS':'TREADLINE-CAMERA-PIXELS-FAIL:'"
              "+[changed,redAN,redBN,redShift].join('|')",
              "<treadline-camera-pixels>", &result);
    if (!treadline_camera_pixels_ok
        || strcmp(result.summary, "TREADLINE-CAMERA-PIXELS") != 0)
        fprintf(stderr, "treadline camera pixels summary=%s error=%s\n",
                result.summary, result.error);
    CHECK(treadline_camera_pixels_ok
          && strcmp(result.summary, "TREADLINE-CAMERA-PIXELS") == 0);
    bool treadline_collision_invariant_ok =
        script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.selectMode(0);"
              "__treadlineDebug.selectDifficulty(2);"
              "__treadlineDebug.start();__treadlineDebug.freezeBots(false);"
              "let invalidPlacement=-1,invalidTank=-1;"
              "for(let frame=0;frame<720&&invalidPlacement<0;frame++){"
              "__treadlineDebug.stepSimulation(1);"
              "for(let id=0;id<6;id++){const tank=__treadlineDebug.tankState(id);"
              "if(tank&&tank.active&&!tank.placementValid){"
              "invalidPlacement=frame;invalidTank=id;break;}}}"
              "globalThis.pocSummary=invalidPlacement<0"
              "?'TREADLINE-COLLISION-INVARIANT'"
              ":'TREADLINE-COLLISION-ESCAPE:'+invalidPlacement+'|'+invalidTank",
              "<treadline-collision-invariant>", &result);
    if (!treadline_collision_invariant_ok
        || strcmp(result.summary, "TREADLINE-COLLISION-INVARIANT") != 0)
        fprintf(stderr, "treadline collision invariant summary=%s error=%s\n",
                result.summary, result.error);
    CHECK(treadline_collision_invariant_ok
          && strcmp(result.summary,
                    "TREADLINE-COLLISION-INVARIANT") == 0);
    bool treadline_camera_edge_ok = script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.start();__treadlineDebug.freezeBots(true);"
              "__treadlineDebug.selectCamera(0);"
              "__treadlineDebug.setTankPosition(0,0,-7.6);"
              "__treadlineDebug.stepCamera(8);"
              "const edge=__treadlineDebug.snapshot();"
              "globalThis.pocSummary=edge.cameraSafeDistance>=1.19"
              "&&edge.cameraSafeDistance<=1.21"
              "&&edge.cameraDistance<=edge.cameraSafeDistance+.001"
              "?'TREADLINE-CAMERA-EDGE':'TREADLINE-CAMERA-EDGE-FAIL:'"
              "+JSON.stringify(edge)",
              "<treadline-camera-edge>", &result);
    if (!treadline_camera_edge_ok
        || strcmp(result.summary, "TREADLINE-CAMERA-EDGE") != 0)
        fprintf(stderr, "treadline camera edge summary=%s error=%s\n",
                result.summary, result.error);
    CHECK(treadline_camera_edge_ok
          && strcmp(result.summary, "TREADLINE-CAMERA-EDGE") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "dispatchEvent(new KeyboardEvent('keydown',"
              "{key:'p',code:'KeyP',cancelable:true}));"
              "dispatchEvent(new KeyboardEvent('keyup',"
              "{key:'p',code:'KeyP',cancelable:true}));"
              "__treadlineDebug.step(1);"
              "globalThis.pocSummary=__treadlineDebug.snapshot().mode==='paused'"
              "&&!document.getElementById('hud').hidden"
              "?'TREADLINE-PAUSED':'TREADLINE-PAUSE-FAIL'",
              "<treadline-pause>", &result)
          && strcmp(result.summary, "TREADLINE-PAUSED") == 0);
    bool treadline_online_ok = script_runtime_evaluate_diagnostic(
              runtime,
              "document.getElementById('online-host').click();"
              "__tilefinchDeliverMultiplayer(71,'invitecode',undefined,'internet',"
              "0,false,0,'123456789012','');"
              "__tilefinchDeliverMultiplayer(71,'peerrequest',undefined,'incoming',"
              "0,false,99,'','Guest');"
              "document.getElementById('online-accept').click();"
              "__tilefinchDeliverMultiplayer(71,'open',undefined,'',0,false,99,'','Guest');"
              "const beforeOnline=__treadlineDebug.snapshot();"
              "const inputPacket=new ArrayBuffer(12),inputView=new DataView(inputPacket);"
              "inputView.setUint8(0,1);inputView.setUint8(1,5);"
              "inputView.setUint16(2,1,true);inputView.setUint8(4,3);"
              "inputView.setInt16(8,32767,true);"
              "__tilefinchDeliverMultiplayer(71,'binary',inputPacket,'',0,false,99,'','');"
              "__treadlineDebug.stepSimulation(8);"
              "const afterOnline=__treadlineDebug.snapshot();"
              "const sent=__treadlineOnlineTest.sentFirst;"
              "globalThis.pocSummary=__treadlineOnlineTest.accepted"
              "&&__treadlineOnlineTest.open[0]==='host'"
              "&&__treadlineOnlineTest.open[1]==='treadline-arena-v2'"
              "&&afterOnline.onlineActive&&afterOnline.onlineRole==='host'"
              "&&afterOnline.onlineInputSequence===1"
              "&&afterOnline.remotePlayerZ>beforeOnline.remotePlayerZ"
              "&&sent instanceof ArrayBuffer&&sent.byteLength<=512"
              "&&new Uint8Array(sent)[0]===2"
              "?'TREADLINE-ONLINE':'TREADLINE-ONLINE-FAIL:'"
              "+JSON.stringify(afterOnline)+'|'+(sent&&sent.byteLength);",
              "<treadline-online>", &result);
    if (!treadline_online_ok
        || strcmp(result.summary, "TREADLINE-ONLINE") != 0)
        fprintf(stderr, "treadline online summary=%s error=%s\n",
                result.summary, result.error);
    CHECK(treadline_online_ok
          && strcmp(result.summary, "TREADLINE-ONLINE") == 0);
    bool treadline_generated_online_ok = script_runtime_evaluate_diagnostic(
              runtime,
              "for(let drain=0;drain<16;drain++)"
              "__tilefinchDeliverMultiplayer(71,'drain',undefined,'',"
              "0,false,99,'','');"
              "const generated=__treadlineDebug.onlineGeneratedSnapshot("
              "0x2468ace0);__treadlineDebug.setBarrierActive(0,false);"
              "const generatedCollision=__treadlineDebug.collisionGridProbe();"
              "__tilefinchDeliverMultiplayer(71,'drain',undefined,'',"
              "0,false,99,'','');"
              "__treadlineDebug.emitOnlineSnapshot();"
              "const packet=__treadlineOnlineTest.sentLast;"
              "const packetView=new DataView(packet);"
              "const wireOk=generated.accepted&&generated.seed!==0"
              "&&packetView.getUint8(1)===5&&packetView.getUint8(4)===255"
              "&&packetView.getUint32(24,true)===generated.seed"
              "&&packetView.getUint16(28,true)===generated.checksum"
              "&&packetView.getUint16(30,true)===14;"
              "const applied=__treadlineDebug.applyOnlinePacket(packet.slice(0));"
              "const pendingGeometry=__treadlineDebug.snapshot();"
              "__treadlineDebug.stepSimulation(1);"
              "const rebuilt=__treadlineDebug.snapshot();"
              "const bad=packet.slice(0),badView=new DataView(bad);"
              "badView.setUint16(2,(badView.getUint16(2,true)+1)&65535,true);"
              "badView.setUint16(28,badView.getUint16(28,true)^1,true);"
              "const mismatch=__treadlineDebug.applyOnlinePacket(bad);"
              "const fallback=__treadlineDebug.snapshot();"
              "const old=packet.slice(0),oldView=new DataView(old);"
              "oldView.setUint8(1,2);"
              "oldView.setUint16(2,(badView.getUint16(2,true)+1)&65535,true);"
              "const oldAccepted=__treadlineDebug.applyOnlinePacket(old);"
              "const afterOld=__treadlineDebug.snapshot();"
              "globalThis.pocSummary=wireOk&&applied&&rebuilt.arena===3"
              "&&generatedCollision.mismatches===0"
              "&&pendingGeometry.onlineArenaGeometryPending"
              "&&!rebuilt.onlineArenaGeometryPending"
              "&&rebuilt.arenaSeed===generated.seed&&rebuilt.barriers===3"
              "&&mismatch&&fallback.arena===0&&fallback.barriers===3&&!oldAccepted"
              "&&afterOld.onlineSnapshotSequence===fallback.onlineSnapshotSequence"
              "?'TREADLINE-ONLINE-ARENA':'TREADLINE-ONLINE-ARENA-FAIL:'"
              "+JSON.stringify({generated,wireOk,applied,pendingGeometry,rebuilt,mismatch,"
              "fallback,oldAccepted,afterOld});",
              "<treadline-online-generated-arena>", &result);
    if (!treadline_generated_online_ok
        || strcmp(result.summary, "TREADLINE-ONLINE-ARENA") != 0)
        fprintf(stderr, "treadline generated online summary=%s error=%s\n",
                result.summary, result.error);
    CHECK(treadline_generated_online_ok
          && strcmp(result.summary, "TREADLINE-ONLINE-ARENA") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              runtime,
              "const hex=bytes=>{let out='';for(const byte of bytes)"
              "out+=byte.toString(16).padStart(2,'0');return out};"
              "const arenaOut=new Float32Array(104);let arenaAt=0;"
              "for(const list of [__treadlineArenaData.generatedArena.obstacles,"
              "__treadlineArenaData.generatedArena.barriers,"
              "__treadlineArenaData.generatedArena.ramps,"
              "__treadlineArenaData.generatedArena.gates])"
              "for(const item of list)for(let field=0;field<item.length;field++)"
              "arenaOut[arenaAt++]=item[field];"
              "globalThis.pocSummary=hex(new Uint8Array("
              "__treadlineOnlineTest.sentLast))+'|'"
              "+hex(new Uint8Array(arenaOut.buffer));",
              "<treadline-online-fixture>", &result));
    CHECK(strlen(result.summary) < sizeof(generated_online_fixture));
    snprintf(generated_online_fixture, sizeof(generated_online_fixture),
             "%s", result.summary);
    bool treadline_online_soak_ok = script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.freezeBots(true);"
              "for(let id=2;id<5;id++)__treadlineDebug.setTankPosition(id,7,7-id);"
              "globalThis.__treadlineSoakSequence=2;"
              "globalThis.__treadlineSoakFrame=0;"
              "globalThis.pocSummary='TREADLINE-ONLINE-SOAK-READY';",
              "<treadline-online-soak-setup>", &result)
          && strcmp(result.summary, "TREADLINE-ONLINE-SOAK-READY") == 0;
    for (size_t chunk = 0; chunk < 5u && treadline_online_soak_ok; chunk++) {
        treadline_online_soak_ok = script_runtime_evaluate_diagnostic(
              runtime,
              "for(let count=0;count<60;count++){"
              "const frame=globalThis.__treadlineSoakFrame++;"
              "if(frame%3===0){"
              "const packet=new ArrayBuffer(12),view=new DataView(packet);"
              "view.setUint8(0,1);view.setUint8(1,5);"
              "view.setUint16(2,globalThis.__treadlineSoakSequence++,true);"
              "view.setUint8(4,(frame%120)<60?1:2);"
              "view.setInt16(8,32767,true);"
              "if(frame%33!==0)__tilefinchDeliverMultiplayer(71,'binary',packet,"
              "'',0,false,99,'','');"
              "if(frame%111===0)__tilefinchDeliverMultiplayer(71,'binary',packet,"
              "'',0,false,99,'','');"
              "}__treadlineDebug.stepSimulation(1);"
              "__tilefinchDeliverMultiplayer(71,'drain',undefined,'',"
              "0,false,99,'','');"
              "}"
              "globalThis.pocSummary='TREADLINE-ONLINE-SOAK-CHUNK';",
              "<treadline-online-soak-chunk>", &result)
          && strcmp(result.summary, "TREADLINE-ONLINE-SOAK-CHUNK") == 0;
    }
    if (treadline_online_soak_ok)
        treadline_online_soak_ok = script_runtime_evaluate_diagnostic(
              runtime,
              "const soaked=__treadlineDebug.snapshot();"
              "const last=__treadlineOnlineTest.sentLast;"
              "globalThis.pocSummary=soaked.onlineActive"
              "&&soaked.onlineRole==='host'&&soaked.onlineInputValid"
              "&&soaked.onlineInputSequence>90"
              "&&__treadlineOnlineTest.sentCount>=70"
              "&&__treadlineOnlineTest.sentCount<=85"
              "&&last instanceof ArrayBuffer&&last.byteLength<=320"
              "&&new Uint8Array(last)[0]===2"
              "&&soaked.vertices<=4096&&soaked.indices<=6144"
              "&&soaked.meshDrops===0"
              "?'TREADLINE-ONLINE-SOAK':'TREADLINE-ONLINE-SOAK-FAIL:'"
              "+JSON.stringify(soaked)+'|'"
              "+__treadlineOnlineTest.sentCount+'|'"
              "+(last&&last.byteLength);",
              "<treadline-online-soak-check>", &result)
          && strcmp(result.summary, "TREADLINE-ONLINE-SOAK") == 0;
    if (!treadline_online_soak_ok
        || strcmp(result.summary, "TREADLINE-ONLINE-SOAK") != 0)
        fprintf(stderr, "treadline online soak summary=%s error=%s\n",
                result.summary, result.error);
    CHECK(treadline_online_soak_ok
          && strcmp(result.summary, "TREADLINE-ONLINE-SOAK") == 0);
    bool treadline_visual_budget_ok = script_runtime_evaluate_diagnostic(
              runtime,
              "__treadlineDebug.selectMode(2);__treadlineDebug.start();"
              "__treadlineDebug.freezeBots(true);"
              "__treadlineDebug.saturateVisualLoad();"
              "const loaded=__treadlineDebug.snapshot();"
              "const staticCounts=__treadlineDebug.arenaStaticIndexCounts();"
              "const staticBounded=staticCounts.length===4"
              "&&staticCounts.every(value=>value>0"
              "&&value<=loaded.arenaMaximumStaticIndexCount"
              "&&value<=4096);"
              "const common=staticCounts[0]-(6*36+2*18);"
              "const wedgeBounded=staticCounts[3]-common"
              "===loaded.generatedStaticTailIndexLimit"
              "&&loaded.generatedStaticTailIndexLimit===8*36+2*18;"
              "const aggregate=loaded.staticIndices"
              "+loaded.boxInstances*36+loaded.hudPrimitives*6;"
              "globalThis.pocSummary=loaded.boxInstances<=64"
              "&&loaded.instanceLimit===64&&loaded.tankBarrels===6"
              "&&loaded.bullets===18&&loaded.renderedBulletInstances===18"
              /* No room is left for decals: each one is retired rather
                 than skipped (a skipped one blinked back next frame). */
              "&&loaded.decals===0&&loaded.droppedDecalInstances===12"
              "&&loaded.decalRecycles>=5&&loaded.instanceCapHitFrames>0"
              "&&staticBounded&&wedgeBounded&&aggregate<=4096"
              "?'TREADLINE-VISUAL-BUDGET':'TREADLINE-VISUAL-BUDGET-FAIL:'"
              "+JSON.stringify([loaded,staticCounts])",
              "<treadline-visual-budget>", &result);
    if (!treadline_visual_budget_ok
        || strcmp(result.summary, "TREADLINE-VISUAL-BUDGET") != 0)
        fprintf(stderr, "treadline visual budget summary=%s error=%s\n",
                result.summary, result.error);
    CHECK(treadline_visual_budget_ok
          && strcmp(result.summary, "TREADLINE-VISUAL-BUDGET") == 0);
    /* The feature fixtures (run_treadline_features) are not repeated here:
       tilefinch-treadline-feature-budget-tests runs every one of them in a
       fresh, tighter 7.5 MiB realm with zero refusals and zero owned bytes
       after teardown, which is the stricter of the two configurations. */
    CHECK(script_runtime_evaluate_diagnostic(
        runtime, "__treadlineDebug.stop();globalThis.pocSummary='STOPPED'",
        "<treadline-stop>", &result));

    script_runtime_set_images(runtime, NULL);
    script_runtime_destroy(runtime);
    images_destroy(&images);
    document_destroy(&document);
    PocDocument client_document;
    CHECK(document_parse(&client_document, &budget, html, html_length, 17));
    ScriptResult client_result;
    ScriptRuntime *client_runtime = script_runtime_create_configured(
        &client_document, &budget, 16u * MIB, 8000, game_url,
        &options, &client_result);
    CHECK(client_runtime != NULL && client_result.success);
    ImageResources client_images = {.budget = &budget};
    script_runtime_set_images(client_runtime, &client_images);
    CHECK(script_runtime_evaluate_diagnostic(
              client_runtime,
              "globalThis.__treadlineEnableDebug=true;",
              "<treadline-client-debug>", &client_result));
    CHECK(script_runtime_evaluate_diagnostic(
              client_runtime, arena_generator,
              "treadline-arena/arena-generator.js", &client_result));
    CHECK(script_runtime_evaluate_diagnostic(
              client_runtime, practice, "treadline-arena/practice.js",
              &client_result));
    CHECK(script_runtime_evaluate_diagnostic(
              client_runtime, campaign, "treadline-arena/campaign.js",
              &client_result));
    CHECK(script_runtime_evaluate_diagnostic(
              client_runtime, controls, "treadline-arena/controls.js",
              &client_result));
    CHECK(script_runtime_evaluate_diagnostic(
              client_runtime, music, "treadline-arena/music.js",
              &client_result));
    CHECK(script_runtime_evaluate_diagnostic(
              client_runtime, bots, "treadline-arena/bots.js",
              &client_result));
    CHECK(script_runtime_evaluate_diagnostic(
              client_runtime, script, "treadline-arena/game.js",
              &client_result));
    CHECK(script_runtime_evaluate_diagnostic(
              client_runtime, qualification,
              "treadline-arena/qualification.js", &client_result));
    char client_probe[4096];
    int client_probe_length = snprintf(
        client_probe, sizeof(client_probe),
        "const parts='%s'.split('|');"
        "const decode=hex=>{const out=new Uint8Array(hex.length/2);"
        "for(let at=0;at<out.length;at++)out[at]=parseInt("
        "hex.slice(at*2,at*2+2),16);return out};"
        "const packet=decode(parts[0]),expected=decode(parts[1]);"
        "const applied=__treadlineDebug.applyOnlinePacket(packet.buffer);"
        "const actual=new Float32Array(104);let n=0;"
        "for(const list of [__treadlineArenaData.generatedArena.obstacles,"
        "__treadlineArenaData.generatedArena.barriers,"
        "__treadlineArenaData.generatedArena.ramps,"
        "__treadlineArenaData.generatedArena.gates])"
        "for(const item of list)for(let f=0;f<item.length;f++)actual[n++]=item[f];"
        "const bytes=new Uint8Array(actual.buffer);let same=bytes.length===expected.length;"
        "for(let at=0;at<bytes.length&&same;at++)same=bytes[at]===expected[at];"
        "const state=__treadlineDebug.snapshot(),view=new DataView(packet.buffer);"
        "globalThis.pocSummary=applied&&same&&state.arena===3"
        "&&state.arenaSeed===view.getUint32(24,true)"
        "&&state.arenaGenerationChecksum===view.getUint16(28,true)"
        "&&state.barriers===3?'TREADLINE-FRESH-ONLINE-ARENA'"
        ":'TREADLINE-FRESH-ONLINE-ARENA-FAIL:'+JSON.stringify({applied,same,state});",
        generated_online_fixture);
    CHECK(client_probe_length > 0
          && (size_t)client_probe_length < sizeof(client_probe));
    CHECK(script_runtime_evaluate_diagnostic(
              client_runtime, client_probe,
              "<treadline-fresh-online-arena>", &client_result)
          && strcmp(client_result.summary,
                    "TREADLINE-FRESH-ONLINE-ARENA") == 0);
    CHECK(script_runtime_evaluate_diagnostic(
              client_runtime,
              "__treadlineDebug.stop();globalThis.pocSummary='STOPPED'",
              "<treadline-client-stop>", &client_result));
    script_runtime_set_images(client_runtime, NULL);
    script_runtime_destroy(client_runtime);
    images_destroy(&client_images);
    document_destroy(&client_document);
    free(html);
    free(script);
    free(css);
    free(manifest_json);
    free(icon);
    free(web_multiplayer);
    free(arena_generator);
    free(campaign);
    free(controls); free(practice); free(music); free(bots);
    free(qualification);
    CHECK(budget.current == 0
          && budget_active_allocations(&budget, NULL) == 0);
    return true;
}

static bool cache_offline_resource(
    BrowserEngine *engine, const char *document_url, const char *url,
    const char *content_type, TilefinchRequestDestination destination,
    TilefinchCredentialsMode credentials,
    const unsigned char *data, size_t length)
{
    Budget *budget = browser_engine_budget(engine);
    BrowserSession *session = browser_engine_session(engine);
    unsigned char *copy = budget_malloc_category(
        budget, BUDGET_CATEGORY_RESOURCE, length + 1u);
    if (copy == NULL) return false;
    memcpy(copy, data, length);
    copy[length] = 0;
    BrowserSharedBody *body = browser_shared_body_take(
        budget, copy, length);
    if (body == NULL) {
        budget_free(budget, copy);
        return false;
    }
    TilefinchRequestContext context = {
        .target_url = url,
        .initiator_url = document_url,
        .top_level_url = document_url,
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = credentials,
        .destination = destination
    };
    TilefinchResourceGrant grant = {
        .destination = destination,
        .mode = context.mode,
        .credentials = credentials,
        .final_same_origin = true,
        .final_same_site = true,
        .mime_validated = true
    };
    bool stored = browser_session_cache_put_http_shared_resource(
        session, url, body, "", "", content_type,
        "public,max-age=3600", "", UINT64_C(1), &context, &grant);
    browser_shared_body_release(body);
    return stored;
}

static bool run_prism_break_offline_reopen(void)
{
    static const char document_url[] =
        "https://games.test/examples/prism-break-3d/index.html";
    static const char css_url[] =
        "https://games.test/examples/prism-break-3d/game.css";
    static const char script_url[] =
        "https://games.test/examples/prism-break-3d/game.js";
    size_t html_length = 0, script_length = 0, css_length = 0;
    size_t manifest_length = 0;
    char *html = read_source(
        "examples/prism-break-3d/index.html", &html_length);
    char *script = read_source(
        "examples/prism-break-3d/game.js", &script_length);
    char *css = read_source(
        "examples/prism-break-3d/game.css", &css_length);
    char *manifest_json = read_source(
        "examples/prism-break-3d/manifest.webmanifest", &manifest_length);
    CHECK(html != NULL && script != NULL && css != NULL
          && manifest_json != NULL);
    CHECK(strstr(css, "#hud") != NULL
          && strstr(css, "#power") != NULL
          && strstr(css, "text-shadow") == NULL);

    /* Model installation while the running game has hidden its panel. The
       installed app must reconstruct a usable entry state when its script
       starts again. */
    static const char panel[] = "<section id=\"panel\">";
    char *panel_at = strstr(html, panel);
    CHECK(panel_at != NULL);
    size_t prefix = (size_t) (panel_at - html);
    static const char hidden_panel[] = "<section id=\"panel\" hidden>";
    size_t grown_length = html_length
        + sizeof(hidden_panel) - sizeof(panel);
    char *snapshot_html = malloc(grown_length + 1u);
    CHECK(snapshot_html != NULL);
    memcpy(snapshot_html, html, prefix);
    memcpy(snapshot_html + prefix, hidden_panel, sizeof(hidden_panel) - 1u);
    size_t suffix_start = prefix + sizeof(panel) - 1u;
    memcpy(snapshot_html + prefix + sizeof(hidden_panel) - 1u,
           html + suffix_start, html_length - suffix_start + 1u);

    BrowserConfig config;
    browser_config_init(&config, NULL);
    config.memory_limit = 32u * MIB;
    config.javascript.enabled = true;
    config.javascript.document_scripts_enabled = true;
    config.resources.enabled = true;
    char sans[512], serif[512], italic[512], bold[512];
    char serif_bold[512], metric[512], metric_bold[512];
    snprintf(sans, sizeof(sans), "%s/fonts/DejaVuSans-Latin.ttf",
             TILEFINCH_TEST_SOURCE_DIR);
    snprintf(serif, sizeof(serif), "%s/fonts/DejaVuSerif-Latin.ttf",
             TILEFINCH_TEST_SOURCE_DIR);
    snprintf(italic, sizeof(italic),
             "%s/fonts/DejaVuSans-Oblique-Latin.ttf",
             TILEFINCH_TEST_SOURCE_DIR);
    snprintf(bold, sizeof(bold), "%s/fonts/DejaVuSans-Bold-Latin.ttf",
             TILEFINCH_TEST_SOURCE_DIR);
    snprintf(serif_bold, sizeof(serif_bold),
             "%s/fonts/DejaVuSerif-Bold-Latin.ttf",
             TILEFINCH_TEST_SOURCE_DIR);
    snprintf(metric, sizeof(metric),
             "%s/fonts/TilefinchSans-Regular.ttf",
             TILEFINCH_TEST_SOURCE_DIR);
    snprintf(metric_bold, sizeof(metric_bold),
             "%s/fonts/TilefinchSans-Bold.ttf",
             TILEFINCH_TEST_SOURCE_DIR);
    CHECK(browser_config_set_font_paths(
              &config, sans, serif, italic, bold, serif_bold,
              metric, metric_bold, 1536u * 1024u));
    browser_config_set_staged_font_loading(&config, true);
    char engine_error[256] = {0};
    BrowserEngine *engine = browser_engine_create(
        &config, engine_error, sizeof(engine_error));
    CHECK(engine != NULL
          && browser_engine_prepare_native_home_font(engine)
          && !browser_engine_baseline_fonts_ready(engine));
    CHECK(cache_offline_resource(
              engine, document_url, css_url, "text/css",
              TILEFINCH_DESTINATION_STYLE, TILEFINCH_CREDENTIALS_INCLUDE,
              (const unsigned char *) css, css_length)
          && cache_offline_resource(
              engine, document_url, script_url, "text/javascript",
              TILEFINCH_DESTINATION_SCRIPT,
              TILEFINCH_CREDENTIALS_INCLUDE,
              (const unsigned char *) script, script_length));

    PocDocument snapshot;
    CHECK(document_parse(
        &snapshot, browser_engine_budget(engine), snapshot_html,
        grown_length, 512));
    TilefinchWebAppManifest manifest = {0};
    char error[256] = {0};
    CHECK(tilefinch_web_app_manifest_parse(
        manifest_json, manifest_length,
        "https://games.test/examples/prism-break-3d/manifest.webmanifest",
        document_url, &manifest, error, sizeof(error)));
    const char *stage_directory = getenv("TILEFINCH_PRISM_STAGE_DIR");
    bool keep_staged_app = stage_directory != NULL
        && stage_directory[0] != '\0';
    char directory[OFFLINE_LIBRARY_DIRECTORY_LIMIT];
    if (keep_staged_app) {
        int directory_length = snprintf(
            directory, sizeof(directory), "%s", stage_directory);
        CHECK(directory_length > 0
              && (size_t) directory_length < sizeof(directory));
    } else {
        int directory_length = snprintf(
            directory, sizeof(directory),
            "/tmp/tilefinch-prism-offline-XXXXXX");
        CHECK(directory_length > 0
              && (size_t) directory_length < sizeof(directory));
        CHECK(mkdtemp(directory) != NULL);
    }
    OfflineLibrary library;
    offline_library_init(
        &library, browser_engine_budget(engine), directory);
    uint32_t id = 0;
    CHECK(offline_library_save_web_app(
        &library, &snapshot, browser_engine_session(engine), document_url,
        &manifest, NULL, 0, &id, error, sizeof(error)));
    document_destroy(&snapshot);

    browser_session_cache_clear(browser_engine_session(engine));
    char *restored_html = NULL;
    size_t restored_length = 0;
    CHECK(offline_library_read_web_app(
        &library, browser_engine_budget(engine), browser_engine_session(engine),
        id, &restored_html, &restored_length, error, sizeof(error)));
    TilefinchRequestContext restored_script_context = {
        .target_url = script_url,
        .initiator_url = document_url,
        .top_level_url = document_url,
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_SCRIPT
    };
    const BrowserCacheEntry *restored_script = NULL;
    BrowserCacheStatus restored_script_status =
        browser_session_cache_match_classic_script(
            browser_engine_session(engine), script_url,
            &restored_script_context, UINT64_C(2), &restored_script);
    if (restored_script_status != BROWSER_CACHE_FRESH) {
        fprintf(stderr, "offline Prism: restored script cache status=%d\n",
                (int) restored_script_status);
    }
    budget_free(browser_engine_budget(engine), restored_html);
    PspOfflineStore route_store;
    psp_offline_store_init(
        &route_store, engine, browser_engine_budget(engine),
        browser_engine_session(engine), directory);
    char route_url[128];
    snprintf(route_url, sizeof(route_url),
             "https://tilefinch.local/offline/app?id=%u", (unsigned) id);
    TilefinchSettings *profile = browser_profile_create(
        browser_engine_budget(engine));
    CHECK(profile != NULL
          && browser_engine_set_javascript_enabled(engine, false)
          && psp_offline_store_handle_url(
              &route_store, profile, route_url, NULL, true)
              == PSP_OFFLINE_ROUTE_PAGE
          && browser_engine_baseline_fonts_ready(engine)
          && browser_engine_font_face(engine, FONT_SANS) != NULL
          && browser_engine_font_face(engine, FONT_METRIC_SANS) != NULL);
    BrowserViewSnapshot offline_view = {0};
    CHECK(browser_engine_view_snapshot(engine, &offline_view)
          && offline_view.has_focus
          && offline_view.focus_has_authored_outline);
    NavigationSession *navigation = browser_engine_navigation(engine);
    lxb_dom_node_t *restored_panel = find_element_id(
        lxb_dom_interface_node(navigation->page.document.html), "panel");
    size_t hidden_length = 0;
    bool panel_visible = restored_panel != NULL
        && document_attribute(restored_panel, "hidden", &hidden_length) == NULL;
    bool gamepad_available = browser_engine_page_gamepad_available(engine);
    if (!panel_visible || navigation->script_loaded != 1u
        || navigation->page.runtime == NULL || !gamepad_available) {
        fprintf(stderr,
                "offline Prism: panel=%d scripts=%zu/%zu attempted=%zu "
                "failed=%zu cache-hits=%zu bytes=%zu runtime=%d gamepad=%d "
                "script-success=%d script-error=%s navigation-error=%s\n",
                panel_visible, navigation->script_loaded,
                navigation->script_discovered, navigation->script_attempted,
                navigation->script_failed, navigation->script_cache_hits,
                navigation->script_bytes,
                navigation->page.runtime != NULL, gamepad_available,
                navigation->page.script_result.success,
                navigation->page.script_result.error,
                navigation->last_error);
    }
    CHECK(panel_visible && navigation->script_loaded == 1u
          && navigation->page.runtime != NULL && gamepad_available
          && navigation->page.script_result
                 .external_script_bytecode_cache_hits == 1u
          && navigation->page.script_result
                 .external_script_bytecode_cache_misses == 0u);

    ScriptResult game_result;
    bool visible_layout_changed = false;
    /* The title canvas may already compose its menu overlay; count the
       builds of the started game's overlay only. */
    const TileCache *title_render = browser_engine_render_metrics_view(engine);
    size_t title_builds = title_render == NULL
        ? 0u : title_render->canvas_overlay_builds;
    CHECK(script_runtime_evaluate_diagnostic(
              navigation->page.runtime,
              "__prismBreakDebug.start();__prismBreakDebug.step(1);"
              "globalThis.pocSummary='PRISM-OVERLAY-STARTED'",
              "<prism-overlay-start>", &game_result)
          && strcmp(game_result.summary, "PRISM-OVERLAY-STARTED") == 0
          && browser_engine_advance_runtime(
              engine, 16, 8, &visible_layout_changed)
          && browser_engine_render_frame(engine, NULL));
    for (unsigned frame = 0; frame < 3; frame++) {
        CHECK(browser_engine_advance_runtime(
                  engine, 16, 8, &visible_layout_changed)
              && browser_engine_render_frame(engine, NULL));
    }
    const TileCache *render = browser_engine_render_metrics_view(engine);
    if (render == NULL || !render->canvas_overlay_ready) {
        fprintf(stderr,
                "offline Prism overlay: ready=%d builds=%zu "
                "fast=%zu regions=%zu pixels=%zu\n",
                render != NULL && render->canvas_overlay_ready,
                render == NULL ? 0u : render->canvas_overlay_builds,
                render == NULL ? 0u : render->canvas_fast_frames,
                render == NULL ? 0u : render->canvas_overlay_region_count,
                render == NULL ? 0u : render->canvas_overlay_pixel_count);
        if (render != NULL && render->layout != NULL) {
            fprintf(stderr, "offline Prism layout: commands=%zu sticky=%zu "
                    "fixed=%zu late=%zu overflow=%zu\n",
                    render->layout->count, render->layout->sticky_count,
                    render->layout->fixed_count,
                    render->layout->late_positioned_order_count,
                    render->layout->overflow_order_count);
            for (size_t order = 0; order < render->layout->count; order++) {
                size_t index = render->layout->paint_order[order];
                const DrawCommand *command = &render->layout->commands[index];
                uint8_t flags = render->layout->command_flags == NULL
                    ? 0 : render->layout->command_flags[index];
                fprintf(stderr,
                        "offline Prism command: order=%zu index=%zu type=%u "
                        "flags=%02x rect=%d,%d,%d,%d blend=%u canvas=%d\n",
                        order, index, command->type, flags, command->x,
                        command->y, command->width, command->height,
                        draw_command_blend_code(command),
                        command->type == DRAW_IMAGE && command->image != NULL
                            && command->image->is_canvas);
            }
        }
    }
    CHECK(render != NULL && render->canvas_overlay_ready
          && render->canvas_overlay_builds == title_builds + 1u
          && render->canvas_overlay_region_count
                 <= TILEFINCH_CANVAS_OVERLAY_REGION_LIMIT
          && render->canvas_overlay_pixel_count <= 32768u);
    uint64_t steady_started = tilefinch_platform_monotonic_time_us();
    for (unsigned frame = 0; frame < 8; frame++) {
        CHECK(browser_engine_advance_runtime(
                  engine, 16, 8, &visible_layout_changed)
              && browser_engine_render_frame(engine, NULL));
    }
    uint64_t steady_elapsed =
        tilefinch_platform_monotonic_time_us() - steady_started;
    size_t patches_before = render->canvas_overlay_patches;
    size_t patch_regions_before = render->canvas_overlay_patch_regions;
    uint64_t score_started = tilefinch_platform_monotonic_time_us();
    CHECK(script_runtime_evaluate_diagnostic(
              navigation->page.runtime,
              "__prismBreakDebug.setScore(100);"
              "globalThis.pocSummary=__prismBreakDebug.snapshot()"
              ".hudGlyphs>=6?'PRISM-SCORE-CHANGED':'PRISM-SCORE-EMPTY'",
              "<prism-score-change>", &game_result)
          && strcmp(game_result.summary, "PRISM-SCORE-CHANGED") == 0
          && browser_engine_advance_runtime(
              engine, 16, 8, &visible_layout_changed)
          && browser_engine_render_frame(engine, NULL));
    uint64_t score_elapsed =
        tilefinch_platform_monotonic_time_us() - score_started;
    uint64_t power_started = tilefinch_platform_monotonic_time_us();
    CHECK(script_runtime_evaluate_diagnostic(
              navigation->page.runtime,
              "__prismBreakDebug.start();__prismBreakDebug.launch();"
              "__prismBreakDebug.injectPower('multi');"
              "__prismBreakDebug.step(1);"
              "globalThis.pocSummary=__prismBreakDebug.snapshot().balls===3"
              "?'PRISM-POWER-CHANGED':'PRISM-POWER-FAILED'",
              "<prism-power-change>", &game_result)
          && strcmp(game_result.summary, "PRISM-POWER-CHANGED") == 0
          && browser_engine_advance_runtime(
              engine, 16, 8, &visible_layout_changed)
          && browser_engine_render_frame(engine, NULL));
    uint64_t power_elapsed =
        tilefinch_platform_monotonic_time_us() - power_started;
    uint64_t laser_started = tilefinch_platform_monotonic_time_us();
    CHECK(script_runtime_evaluate_diagnostic(
              navigation->page.runtime,
              "__prismBreakDebug.injectPower('laser');"
              "__prismBreakDebug.launch();__prismBreakDebug.step(1);"
              "globalThis.pocSummary=__prismBreakDebug.snapshot().shots===2"
              "?'PRISM-LASER-FIRED':'PRISM-LASER-FAILED'",
              "<prism-laser-fire>", &game_result)
          && strcmp(game_result.summary, "PRISM-LASER-FIRED") == 0
          && browser_engine_advance_runtime(
              engine, 16, 8, &visible_layout_changed)
          && browser_engine_render_frame(engine, NULL));
    uint64_t laser_elapsed =
        tilefinch_platform_monotonic_time_us() - laser_started;
    render = browser_engine_render_metrics_view(engine);
    fprintf(stderr,
            "prism-overlay-host: steady-average-us=%llu "
            "score-change-us=%llu power-change-us=%llu laser-fire-us=%llu "
            "patches=%zu patch-regions=%zu "
            "regions=%zu pixels=%zu\n",
            (unsigned long long) (steady_elapsed / 8u),
            (unsigned long long) score_elapsed,
            (unsigned long long) power_elapsed,
            (unsigned long long) laser_elapsed,
            render->canvas_overlay_patches - patches_before,
            render->canvas_overlay_patch_regions - patch_regions_before,
            render->canvas_overlay_region_count,
            render->canvas_overlay_pixel_count);
    CHECK(render->canvas_overlay_builds == title_builds + 1u
          && render->canvas_overlay_patches == patches_before
          && render->canvas_overlay_patch_regions == patch_regions_before);
    psp_offline_store_destroy(&route_store);
    browser_profile_destroy(profile);

    if (!keep_staged_app) {
        CHECK(offline_library_remove(&library, id));
        char index_path[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 32u];
        char backup_path[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 32u];
        char temporary_path[OFFLINE_LIBRARY_DIRECTORY_LIMIT + 32u];
        snprintf(index_path, sizeof(index_path), "%s/library.bin", directory);
        snprintf(backup_path, sizeof(backup_path), "%s/library.bin.bak",
                 directory);
        snprintf(temporary_path, sizeof(temporary_path), "%s/library.bin.tmp",
                 directory);
        (void) unlink(index_path);
        (void) unlink(backup_path);
        (void) unlink(temporary_path);
    }
    browser_engine_destroy(engine);
    if (!keep_staged_app) CHECK(rmdir(directory) == 0);
    free(snapshot_html);
    free(html);
    free(script);
    free(css);
    free(manifest_json);
    return true;
}

static bool run_validation_frame_packet(void)
{
    static const char html[] = "<!doctype html><body>packet</body>";
    Budget budget;
    budget_init(&budget, 24u * MIB);
    budget_install_lexbor(&budget);
    PocDocument document;
    CHECK(document_parse(&document, &budget, html, sizeof(html) - 1u, 17));
    ScriptRuntimeOptions options = {.defer_document_scripts = true};
    CHECK(viewport_context_init(&options.viewport, 480, 272, 480, 272));
    ScriptResult result;
    ScriptRuntime *runtime = script_runtime_create_configured(
        &document, &budget, 8u * MIB, 8000, "https://games.test/packet",
        &options, &result);
    CHECK(runtime != NULL && result.success);
    CHECK(script_runtime_evaluate_probe(runtime,
        "(() => {const input=new Uint8Array([99,1,2,3,4,99]);"
        "const output=new Uint32Array([99,0,0,99]);"
        "const view=new Uint8Array(input.buffer,1,4);"
        "let a=2166136261,b=0x9e3779b9;"
        "for(const byte of view){a=Math.imul(a^byte,16777619)>>>0;"
        "b=Math.imul(b^byte,2246822519)>>>0;}"
        "const sink=new Uint32Array(output.buffer,4,2);"
        "if(!__tilefinchValidationHashBytes(view,4,sink)||output[0]!==99"
        "||output[3]!==99||sink[0]!==a||sink[1]!==b)throw Error('hash offsets');"
        "if(__tilefinchValidationHashBytes(view,5,sink)"
        "||__tilefinchValidationHashBytes(view,524289,sink)"
        "||__tilefinchValidationHashBytes(view,4,new Uint32Array(1)))"
        "throw Error('hash bounds');"
        "let coerced=0;if(__tilefinchValidationHashBytes(view,"
        "{valueOf(){coerced++;return 4}},sink)||coerced)throw Error('hash coercion');"
        "let threw=false;try{__tilefinchValidationHashBytes("
        "new Proxy(view,{}),4,sink)}catch(e){threw=true}"
        "if(!threw)throw Error('hash proxy');})()",
        "<validation-hash>", &result));
    uint32_t words[4] = {9, 9, 9, 9};
    uint64_t origin = 0;
    CHECK(!script_runtime_copy_validation_frame_words(runtime, words, 4, &origin));
    JSAtom packet_atom = runtime->validation_frame_packet_atom;
    CHECK(packet_atom != JS_ATOM_NULL);
    BudgetQuickJSActivity before_probe, after_probe;
    budget_quickjs_pool_activity(runtime->quickjs_pool, &before_probe);
    for (size_t retry = 0; retry < 64; retry++) {
        CHECK(!script_runtime_copy_validation_frame_words(runtime, words, 4, NULL));
        CHECK(runtime->validation_frame_packet_atom == packet_atom);
    }
    budget_quickjs_pool_activity(runtime->quickjs_pool, &after_probe);
    CHECK(after_probe.allocation_calls == before_probe.allocation_calls
          && after_probe.reallocation_calls == before_probe.reallocation_calls);
    CHECK(script_runtime_evaluate_probe(runtime,
        "globalThis.__tilefinchValidationFrameMetrics="
        "new Uint32Array(new Uint32Array([99,1,2,3,4,99]).buffer,4,4)",
        "<packet>", &result));
    CHECK(script_runtime_copy_validation_frame_words(runtime, words, 4, &origin));
    CHECK(words[0] == 1 && words[3] == 4 && origin != 0);
    CHECK(!script_runtime_copy_validation_frame_words(runtime, words, 5, NULL));
    CHECK(!script_runtime_copy_validation_frame_words(runtime, words,
        SCRIPT_VALIDATION_FRAME_WORD_LIMIT + 1u, NULL));
    static const char *refusals[] = {
        "new Uint8Array(16)", "new Uint32Array(0)",
        "new Proxy(new Uint32Array(4),{get(){throw Error('read')}})",
        "{get buffer(){throw Error('read')}}"
    };
    for (size_t at = 0; at < sizeof(refusals) / sizeof(refusals[0]); at++) {
        char source[256];
        snprintf(source, sizeof(source),
            "globalThis.__tilefinchValidationFrameMetrics=%s", refusals[at]);
        CHECK(script_runtime_evaluate_probe(runtime, source, "<packet>", &result));
        CHECK(!script_runtime_copy_validation_frame_words(runtime, words, 4, NULL));
        CHECK(script_runtime_evaluate_probe(runtime, "1+1", "<after>", &result));
    }
    CHECK(script_runtime_evaluate_probe(runtime,
        "globalThis.packetGetterCalls=0;"
        "Object.defineProperty(globalThis,'__tilefinchValidationFrameMetrics',"
        "{configurable:true,get(){packetGetterCalls++;throw Error('getter must not run')}})",
        "<packet>", &result));
    CHECK(!script_runtime_copy_validation_frame_words(runtime, words, 4, NULL));
    CHECK(script_runtime_evaluate_probe(runtime,
        "if(packetGetterCalls!==0)throw Error('observer executed getter')",
        "<packet>", &result));
    CHECK(script_runtime_evaluate_probe(runtime,
        "Object.defineProperty(globalThis,'__tilefinchValidationFrameMetrics',"
        "{value:new Uint32Array(4),configurable:true,writable:true})",
        "<packet>", &result));
    JSValue global = JS_GetGlobalObject(runtime->context);
    JSValue view = JS_GetPropertyStr(runtime->context, global,
        "__tilefinchValidationFrameMetrics");
    JSValue buffer = JS_GetTypedArrayBuffer(runtime->context, view, NULL, NULL, NULL);
    JS_DetachArrayBuffer(runtime->context, buffer);
    JS_FreeValue(runtime->context, buffer);
    JS_FreeValue(runtime->context, view);
    JS_FreeValue(runtime->context, global);
    CHECK(!script_runtime_copy_validation_frame_words(runtime, words, 4, NULL));
    CHECK(script_runtime_evaluate_probe(runtime, "1+1", "<after>", &result));
    JS_ThrowInternalError(runtime->context, "pending-author-exception");
    CHECK(!script_runtime_copy_validation_frame_words(runtime, words, 4, NULL));
    CHECK(JS_HasException(runtime->context));
    JSValue pending = JS_GetException(runtime->context);
    JS_FreeValue(runtime->context, pending);
    script_runtime_destroy(runtime);
    document_destroy(&document);
    CHECK(budget.current == 0);
    budget_install_lexbor(NULL);
    return true;
}

static bool run_game_profile_script_admission(void)
{
    static const struct {
        BrowserPspMemoryProfile profile;
        size_t source_bytes;
        bool admitted;
    } cases[] = {
        /* Realistic is the PSP app's configuration, whose admission is
           memory-based; strict keeps an exact 256 KiB per-script limit. */
        {BROWSER_PSP_MEMORY_REALISTIC, 512u * 1024u, true},
        {BROWSER_PSP_MEMORY_STRICT, 256u * 1024u, true},
        {BROWSER_PSP_MEMORY_STRICT, 256u * 1024u + 1u, false}
    };
    static const char document_url[] = "https://game-profile.test/index.html";
    static const char html[] =
        "<!doctype html><body><script src=game.js></script></body>";
    static const char statement[] = "globalThis.gameProfileExecuted=true;";
    for (size_t at = 0; at < sizeof(cases) / sizeof(cases[0]); at++) {
        BrowserConfig config;
        browser_config_init(&config, NULL);
        CHECK(browser_config_apply_psp_memory_profile(&config, cases[at].profile));
        config.javascript.enabled = true;
        config.javascript.document_scripts_enabled = true;
        char error[256] = {0};
        BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
        CHECK(engine != NULL);
        char *source = malloc(cases[at].source_bytes + 1u);
        CHECK(source != NULL);
        /* Keep the actual executable statement after the padding, so neither
           source truncation nor a partial parse can masquerade as admission. */
        memset(source, ' ', cases[at].source_bytes);
        memcpy(source + cases[at].source_bytes - (sizeof(statement) - 1u),
               statement, sizeof(statement));
        BrowserOfflineCacheView resource = {
            .url = "https://game-profile.test/game.js",
            .data = (const unsigned char *) source,
            .length = cases[at].source_bytes,
            .content_type = "text/javascript",
            .kind = BROWSER_OFFLINE_CACHE_RESOURCE,
            .resource_grant = {
                .destination = TILEFINCH_DESTINATION_SCRIPT,
                .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
                .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
                .final_same_origin = true, .final_same_site = true,
                .mime_validated = true
            }
        };
        bool okay = browser_session_cache_restore_offline(
            browser_engine_session(engine), document_url, &resource);
        free(source);
        okay = okay && browser_engine_commit_html(
            engine, document_url, html, sizeof(html) - 1u, true);
        NavigationSession *navigation = browser_engine_navigation(engine);
        ScriptResult result = {0};
        okay = okay && navigation->script_loaded == (cases[at].admitted ? 1u : 0u)
            && navigation->script_bytes
                   == (cases[at].admitted ? cases[at].source_bytes : 0u)
            && (cases[at].admitted || navigation->script_skipped_quota != 0u);
        if (navigation->page.runtime != NULL) {
            okay = okay && script_runtime_evaluate_diagnostic(
                navigation->page.runtime,
                "globalThis.pocSummary=globalThis.gameProfileExecuted"
                "?'ADMITTED':'REFUSED';", "<game-profile-admission>", &result)
                && strcmp(result.summary, cases[at].admitted ? "ADMITTED" : "REFUSED") == 0;
        } else {
            okay = okay && !cases[at].admitted;
        }
        if (!okay) fprintf(stderr, "game profile admission: bytes=%zu admitted=%d error=%s\n",
                           cases[at].source_bytes, cases[at].admitted,
                           browser_engine_last_error(engine));
        bool clean = browser_engine_shutdown(engine);
        browser_engine_destroy(engine);
        CHECK(okay && clean);
    }
    return true;
}

/* canvas.toDataURL() output, byte for byte, against a PNG built here from
   the same pixels with the encoder's original definition: stored deflate
   blocks of at most 65535 bytes, a bit-at-a-time CRC-32 and an Adler-32
   reduced at every byte (what canvas.js computed before it used zlib's
   checksums through __tilefinchCanvasPngChecksum). The sizes put the
   filtered image data (height x (4 x width + 1) bytes) just below and
   above zlib's Adler NMAX of 5552 bytes and past twice it, exactly on and
   past one stored block, at the default and old.reddit.com sizes, and at
   the largest surface (480x272, the drawing-size limit) with every byte
   0xff, the largest Adler sums. */
static const struct {
    unsigned width, height;
    bool white;
} canvas_png_sizes[] = {
    {1, 1, false}, {198, 7, false}, {154, 9, false}, {132, 21, false},
    {480, 11, true}, {64, 255, false}, {64, 256, false}, {300, 150, false},
    {480, 48, false}, {480, 272, true}
};
#define CANVAS_PNG_SIZE_COUNT \
    (sizeof(canvas_png_sizes) / sizeof(canvas_png_sizes[0]))

static uint8_t canvas_png_channel(unsigned x, unsigned y, unsigned channel,
                                  bool white)
{
    if (white || channel == 3u) return 0xffu;
    return channel == 0u ? (uint8_t) ((x * 7u + y * 13u) & 255u)
        : channel == 1u ? (uint8_t) ((x * 29u + y * 3u + 85u) & 255u)
        : (uint8_t) ((x ^ y) & 255u);
}

static const char canvas_png_script[] =
    "(()=>{const sizes=[[1,1,0],[198,7,0],[154,9,0],[132,21,0],[480,11,1],"
    "[64,255,0],[64,256,0],[300,150,0],[480,48,0],[480,272,1]];"
    "globalThis.pngUrls=sizes.map(([w,h,white])=>{"
    "const c=document.createElement('canvas');c.width=w;c.height=h;"
    "const x=c.getContext('2d'),d=x.createImageData(w,h),p=d.data;"
    "for(let y=0;y<h;y++)for(let i=0;i<w;i++){const o=(y*w+i)*4;"
    "if(white){p[o]=p[o+1]=p[o+2]=p[o+3]=255;continue}"
    "p[o]=(i*7+y*13)&255;p[o+1]=(i*29+y*3+85)&255;p[o+2]=(i^y)&255;"
    "p[o+3]=255}x.putImageData(d,0,0);return c.toDataURL()});"
    "globalThis.pocSummary=pngUrls.map(u=>u.length).join(',')})()";

static uint32_t canvas_png_reference_crc(uint32_t crc, const uint8_t *bytes,
                                         size_t length)
{
    for (size_t at = 0; at < length; at++) {
        crc ^= bytes[at];
        for (unsigned bit = 0; bit < 8u; bit++)
            crc = (crc >> 1) ^ ((crc & 1u) ? UINT32_C(0xedb88320) : 0u);
    }
    return crc;
}

static void canvas_png_put32(uint8_t *at, uint32_t value)
{
    at[0] = (uint8_t) (value >> 24);
    at[1] = (uint8_t) (value >> 16);
    at[2] = (uint8_t) (value >> 8);
    at[3] = (uint8_t) value;
}

/* Appends one chunk (length, type, data, CRC) at png + *used. */
static void canvas_png_chunk(uint8_t *png, size_t *used, const char *type,
                             const uint8_t *data, size_t length)
{
    uint8_t *at = png + *used;
    canvas_png_put32(at, (uint32_t) length);
    memcpy(at + 4, type, 4);
    if (length != 0) memcpy(at + 8, data, length);
    uint32_t crc = canvas_png_reference_crc(UINT32_MAX, at + 4, 4 + length);
    canvas_png_put32(at + 8 + length, crc ^ UINT32_MAX);
    *used += 12 + length;
}

/* The reference PNG of one canvas_png_sizes entry, from the Budget. */
static uint8_t *canvas_png_reference(Budget *budget, unsigned width,
                                     unsigned height, bool white,
                                     size_t *png_length)
{
    size_t row = (size_t) width * 4u + 1u, raw_length = row * height;
    size_t blocks = (raw_length + 65534u) / 65535u;
    size_t idat_length = 2u + blocks * 5u + raw_length + 4u;
    uint8_t *raw = budget_malloc(budget, raw_length);
    uint8_t *idat = budget_malloc(budget, idat_length);
    uint8_t *png = budget_malloc(budget, 8u + 25u + 12u + idat_length + 12u);
    if (raw == NULL || idat == NULL || png == NULL) {
        budget_free(budget, raw);
        budget_free(budget, idat);
        budget_free(budget, png);
        return NULL;
    }
    for (unsigned y = 0; y < height; y++) {
        raw[y * row] = 0;
        for (unsigned x = 0; x < width; x++)
            for (unsigned c = 0; c < 4u; c++)
                raw[y * row + 1u + x * 4u + c] =
                    canvas_png_channel(x, y, c, white);
    }
    uint32_t a = 1, b = 0;
    for (size_t at = 0; at < raw_length; at++) {
        a = (a + raw[at]) % 65521u;
        b = (b + a) % 65521u;
    }
    size_t used = 0;
    idat[used++] = 0x78;
    idat[used++] = 0x01;
    for (size_t offset = 0; offset < raw_length; offset += 65535u) {
        size_t length = raw_length - offset < 65535u
            ? raw_length - offset : 65535u;
        idat[used++] = offset + length == raw_length ? 1u : 0u;
        idat[used++] = (uint8_t) length;
        idat[used++] = (uint8_t) (length >> 8);
        idat[used++] = (uint8_t) ~length;
        idat[used++] = (uint8_t) (~length >> 8);
        memcpy(idat + used, raw + offset, length);
        used += length;
    }
    canvas_png_put32(idat + used, (b << 16) | a);
    static const uint8_t signature[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    uint8_t header[13] = {0};
    canvas_png_put32(header, width);
    canvas_png_put32(header + 4, height);
    header[8] = 8;
    header[9] = 6;
    size_t length = 0;
    memcpy(png, signature, 8);
    length = 8;
    canvas_png_chunk(png, &length, "IHDR", header, sizeof(header));
    canvas_png_chunk(png, &length, "IDAT", idat, idat_length);
    canvas_png_chunk(png, &length, "IEND", NULL, 0);
    budget_free(budget, raw);
    budget_free(budget, idat);
    *png_length = length;
    return png;
}

static int canvas_base64_value(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    return c == '+' ? 62 : c == '/' ? 63 : -1;
}

/* Decodes padded base64 into out (capacity bytes); false if malformed. */
static bool canvas_base64_decode(const char *text, size_t length,
                                 uint8_t *out, size_t capacity,
                                 size_t *decoded)
{
    if (length % 4u != 0) return false;
    size_t used = 0;
    for (size_t at = 0; at < length; at += 4u) {
        int v[4];
        size_t pad = 0;
        for (size_t k = 0; k < 4u; k++) {
            if (text[at + k] == '=' && at + 4u == length && k >= 2u) {
                v[k] = 0;
                pad++;
            } else if ((v[k] = canvas_base64_value(text[at + k])) < 0
                       || pad != 0) {
                return false;
            }
        }
        uint32_t bits = ((uint32_t) v[0] << 18) | ((uint32_t) v[1] << 12)
            | ((uint32_t) v[2] << 6) | (uint32_t) v[3];
        for (size_t k = 0; k < 3u - pad; k++) {
            if (used == capacity) return false;
            out[used++] = (uint8_t) (bits >> (16u - 8u * k));
        }
    }
    *decoded = used;
    return true;
}

static bool run_canvas_png_bytes(void)
{
    Budget budget;
    budget_init(&budget, 40u * MIB);
    budget_install_lexbor(&budget);
    static const char html[] = "<!doctype html><html><body></body></html>";
    PocDocument document;
    CHECK(document_parse(&document, &budget, html, strlen(html), 17));
    ViewportContext viewport;
    CHECK(viewport_context_init(&viewport, 480, 272, 480, 272));
    ScriptExecutionPolicy policy;
    CHECK(script_execution_policy_for_profile(
        SCRIPT_EXECUTION_PROFILE_PSP_REALISTIC, &policy));
    policy.slow_compile_threshold_us = UINT64_MAX;
    policy.slow_callback_threshold_us = UINT64_MAX;
    ScriptRuntimeOptions options = {
        .viewport = viewport,
        .execution_policy = policy
    };
    ScriptResult result;
    ScriptRuntime *runtime = script_runtime_create_configured(
        &document, &budget, 24u * MIB, 60000, "https://games.test/png",
        &options, &result);
    CHECK(runtime != NULL && result.success);
    bool evaluated = script_runtime_evaluate_diagnostic(
        runtime, canvas_png_script, "<canvas-png>", &result);
    if (!evaluated) fprintf(stderr, "canvas-png: %s\n", result.error);
    CHECK(evaluated);
    size_t lengths[CANVAS_PNG_SIZE_COUNT] = {0};
    const char *cursor = result.summary;
    for (size_t i = 0; i < CANVAS_PNG_SIZE_COUNT; i++) {
        char *end = NULL;
        unsigned long value = strtoul(cursor, &end, 10);
        CHECK(end != cursor && (*end == ',' || *end == '\0'));
        lengths[i] = value;
        cursor = *end == ',' ? end + 1 : end;
    }
    static const char prefix[] = "data:image/png;base64,";
    for (size_t i = 0; i < CANVAS_PNG_SIZE_COUNT; i++) {
        size_t url_length = lengths[i];
        char *url = budget_malloc(&budget, url_length + 1u);
        CHECK(url != NULL);
        /* pocSummary holds 2 KiB: read the URL in slices. */
        for (size_t offset = 0; offset < url_length; offset += 1024u) {
            char slice[96];
            snprintf(slice, sizeof(slice),
                     "globalThis.pocSummary=pngUrls[%zu].slice(%zu,%zu)",
                     i, offset, offset + 1024u);
            CHECK(script_runtime_evaluate_diagnostic(
                runtime, slice, "<canvas-png-slice>", &result));
            size_t part = strlen(result.summary);
            CHECK(part == (url_length - offset < 1024u
                               ? url_length - offset : 1024u));
            memcpy(url + offset, result.summary, part);
        }
        url[url_length] = '\0';
        CHECK(url_length > sizeof(prefix) - 1u
              && memcmp(url, prefix, sizeof(prefix) - 1u) == 0);
        size_t expected_length = 0, decoded = 0;
        uint8_t *expected = canvas_png_reference(
            &budget, canvas_png_sizes[i].width, canvas_png_sizes[i].height,
            canvas_png_sizes[i].white, &expected_length);
        uint8_t *actual = budget_malloc(&budget, url_length);
        CHECK(expected != NULL && actual != NULL);
        bool decodes = canvas_base64_decode(
            url + sizeof(prefix) - 1u, url_length - (sizeof(prefix) - 1u),
            actual, url_length, &decoded);
        bool same = decodes && decoded == expected_length
            && memcmp(actual, expected, expected_length) == 0;
        if (!same)
            fprintf(stderr, "canvas-png %ux%u: decoded=%d %zu bytes, "
                    "expected %zu\n", canvas_png_sizes[i].width,
                    canvas_png_sizes[i].height, decodes, decoded,
                    expected_length);
        budget_free(&budget, actual);
        budget_free(&budget, expected);
        budget_free(&budget, url);
        CHECK(same);
    }
    script_runtime_destroy(runtime);
    document_destroy(&document);
    CHECK(budget.current == 0
          && budget_active_allocations(&budget, NULL) == 0);
    return true;
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--validation-frame-packet") == 0)
        return run_validation_frame_packet() ? 0 : 1;
    if (argc == 2 && strcmp(argv[1], "--native-buffer-detach") == 0)
        return run_native_buffer_detach() ? 0 : 1;
    if (argc == 2 && strcmp(argv[1], "--native-result-builders") == 0)
        return run_native_result_builders() ? 0 : 1;
    if (argc == 2 && strcmp(argv[1], "--canvas-origin-clean") == 0)
        return run_canvas_origin_clean() ? 0 : 1;
    if (argc == 2 && strcmp(argv[1], "--canvas-image-dispatch") == 0)
        return run_fixture("canvas-image-dispatch.js", "CANVAS-DISPATCH-PASS",
                           false, false) ? 0 : 1;
    if (argc == 2 && strcmp(argv[1], "--canvas-png-bytes") == 0)
        return run_canvas_png_bytes() ? 0 : 1;
    if (argc == 2 && strcmp(argv[1], "--canvas-taint-scene") == 0)
        return run_canvas_taint_scene() ? 0 : 1;
    if (argc == 2 && strcmp(argv[1], "--canvas-taint-hostile") == 0)
        return run_canvas_taint_hostile() ? 0 : 1;
    if (argc == 2 && strcmp(argv[1], "--webgl-paint-and-scratch") == 0)
        return run_webgl_paint_boundary() && run_small_webgl_scratch() ? 0 : 1;
    if (argc == 2 && strcmp(argv[1], "--webgl-scratch") == 0)
        return run_small_webgl_scratch() ? 0 : 1;
    if (argc == 2 && strcmp(argv[1], "--canvas-author-font") == 0)
        return run_author_canvas_font() ? 0 : 1;
    /* Run one fixture alone, e.g. --fixture webgl-seams.js WEBGL-SEAMS-PASS. */
    if (argc == 4 && strcmp(argv[1], "--fixture") == 0)
        return run_fixture(argv[2], argv[3], false, false) ? 0 : 1;
    if ((argc == 2 || argc == 3)
        && (strcmp(argv[1], "--treadline-host-profile") == 0
            || strcmp(argv[1], "--treadline-host-timing") == 0)) {
        treadline_host_profile = true;
        treadline_host_counters = strcmp(argv[1], "--treadline-host-timing") != 0;
        if (argc == 3) treadline_game_source = argv[2];
        return run_treadline_arena_game() ? 0 : 1;
    }
    if ((argc == 2 || argc == 3) && strcmp(argv[1], "--treadline-aim-guide") == 0) {
        treadline_aim_guide_only = true;
        if (argc == 3) treadline_game_source = argv[2];
        return run_treadline_arena_game() ? 0 : 1;
    }
    if ((argc == 2 || argc == 3) && strcmp(argv[1], "--treadline-features") == 0) {
        treadline_features_only = true;
        if (argc == 3) treadline_game_source = argv[2];
        return run_game_profile_script_admission()
            && run_treadline_arena_game() ? 0 : 1;
    }
    if ((argc == 3 || argc == 4)
        && strcmp(argv[1], "--treadline-league") == 0) {
        if (argc == 4) treadline_game_source = argv[3];
        char *end = NULL;
        unsigned long count = strtoul(argv[2], &end, 10);
        if (end == argv[2] || *end != '\0' || count < 1u || count > 1000u) return 2;
        treadline_league_matches = (unsigned)count;
        return run_treadline_arena_game() ? 0 : 1;
    }
    if (argc == 3 && strcmp(argv[1], "--treadline-campaign-sweep") == 0) {
        char *end = NULL;
        unsigned long seeds = strtoul(argv[2], &end, 10);
        if (end == argv[2] || *end != '\0' || seeds < 1u || seeds > 20u) return 2;
        treadline_campaign_sweep_seeds = (unsigned) seeds;
        return run_treadline_arena_game() ? 0 : 1;
    }
    if ((argc == 3 || argc == 4) && strcmp(argv[1], "--treadline-probe") == 0) {
        /* Load the invariant fixture for its helpers; optionally play its
           first N cases first, since cases inherit state from earlier ones. */
        treadline_invariants = true;
        treadline_invariants_first = argc == 4 ? 0u : 10000u;
        treadline_invariants_count = argc == 4 ? (unsigned) strtoul(argv[3], NULL, 10) : 1u;
        if (treadline_invariants_count == 0u) treadline_invariants_first = 10000u;
        treadline_probe_script = argv[2];
        return run_treadline_arena_game() ? 0 : 1;
    }
    if ((argc == 2 || argc == 4) && strcmp(argv[1], "--treadline-invariants") == 0) {
        treadline_invariants = true;
        if (argc == 4) {
            char *end = NULL, *end2 = NULL;
            unsigned long first = strtoul(argv[2], &end, 10);
            unsigned long count = strtoul(argv[3], &end2, 10);
            if (end == argv[2] || *end != '\0' || end2 == argv[3] || *end2 != '\0'
                || first > 10000u || count < 1u || count > 10000u) return 2;
            treadline_invariants_first = (unsigned) first;
            treadline_invariants_count = (unsigned) count;
        }
        return run_treadline_arena_game() ? 0 : 1;
    }
    if (argc != 1) return 2;
    puts("test: Game Profile classic script admission preserves exact byte limits");
    if (!run_game_profile_script_admission()) return 1;
    puts("test: validation frame packets never evaluate author accessors");
    if (!run_validation_frame_packet()) return 1;
    puts("test: native WebGL cache admission separates realm incarnations");
    if (!run_webgl_cache_epoch_admission()) return 1;
    puts("test: 2D canvas commits keep the opaque bit exact cheaply");
    if (!run_canvas_commit_opacity()) return 1;
    puts("test: translated WebGL geometry cache is exact and bounded");
    if (!run_webgl_geometry_cache_admission()) return 1;
    puts("test: WebGL texture cache keeps a steady scene resident");
    if (!run_webgl_texture_cache_policy()) return 1;
    puts("test: WebGL temporal AA admits only bounded camera motion");
    if (!run_webgl_temporal_matrix_admission()) return 1;
    puts("test: WebGL skips only disposable fully-cleared depth readback");
    if (!run_webgl_depth_readback_policy()) return 1;
    puts("test: WebGL AA work skips oversized meshes without consuming quota");
    if (!run_webgl_antialias_edge_policy()) return 1;
    puts("test: refused WebGL color/depth preparation leaves Budget ownership");
    if (!run_webgl_budget_refusal_ownership()) return 1;
    puts("test: clipped and blended integer image blits match affine pixels");
    if (!run_canvas_integer_blit()) return 1;
    puts("test: raster natives never touch a buffer an argument detached");
    if (!run_native_buffer_detach()) return 1;
    puts("test: canvas and WebGL natives build results without page code");
    if (!run_native_result_builders()) return 1;
    puts("test: cross-origin image pixels never reach page script");
    if (!run_canvas_origin_clean()) return 1;
    puts("test: canvas PNG bytes match the reference encoder at every size");
    if (!run_canvas_png_bytes()) return 1;
    puts("test: a tainted canvas draws as a clean one from native memory");
    if (!run_canvas_taint_scene()) return 1;
    puts("test: a hostile realm's builtins never see cross-origin pixels");
    if (!run_canvas_taint_hostile()) return 1;
    puts("test: representative Canvas game advances, responds, and pauses");
    if (!run_fixture("canvas-game.js", "CANVAS-GAME-PASS", true, true))
        return 1;
    puts("test: representative indexed WebGL game renders repeated frames");
    if (!run_fixture("webgl-game.js", "WEBGL-GAME-PASS", false, true))
        return 1;
    puts("test: bounded WebGL instancing retains geometry and transforms copies");
    if (!run_fixture(
            "webgl-instancing.js", "WEBGL-INSTANCING-PASS", false, false))
        return 1;
    puts("test: curated Canvas drawing and bounds conformance");
    if (!run_fixture(
            "canvas-conformance.js", "CANVAS-CONFORMANCE-PASS", false, false))
        return 1;
    puts("test: direct image dispatch preserves clipped and transformed pixels");
    if (!run_fixture("canvas-image-dispatch.js", "CANVAS-DISPATCH-PASS", false, false))
        return 1;
    puts("test: bounded WebGL stencil masking, depth failure, and resize");
    if (!run_fixture("webgl-stencil.js", "WEBGL-STENCIL-PASS", false, false))
        return 1;
    if (!run_fixture("webgl-task-boundary.js", "WEBGL-TASK-PASS", false, false))
        return 1;
    if (!run_fixture("webgl-atlas-generations.js", "WEBGL-ATLAS-PASS", false, false))
        return 1;
    if (!run_webgl_paint_boundary() || !run_small_webgl_scratch()) return 1;
    if (!run_fixture("webgl-transparent-stencil.js",
                     "WEBGL-TRANSPARENT-STENCIL-PASS", false, false))
        return 1;
    puts("test: budgeted exact ImageBitmap and software texture upload");
    if (!run_fixture("webgl-bitmap-upload.js", "WEBGL-BITMAP-PASS", false, false))
        return 1;
    if (!run_bitmap_page_reserve()) return 1;
    if (!run_bitmap_texture_origin()) return 1;
    if (!run_bitmap_reduced_svg()) return 1;
    if (!run_author_canvas_font()) return 1;
    if (!run_weighted_canvas_font()) return 1;
    puts("test: explicit context loss frees capability-probe slots");
    if (!run_fixture("webgl-loss-extension.js", "WEBGL-LOSS-PASS", false, false))
        return 1;
    puts("test: GLSL ES aliases and bounded affine sprite transforms");
    if (!run_fixture("webgl-affine-shader.js", "WEBGL-AFFINE-PASS", false, false))
        return 1;
    puts("test: curated WebGL object, error, draw, and bounds conformance");
    if (!run_fixture(
            "webgl-conformance.js", "WEBGL-CONFORMANCE-PASS", false, false))
        return 1;
    puts("test: built-in material shaders map onto GE lighting, fog, and points");
    if (!run_fixture(
            "webgl-materials.js", "WEBGL-MATERIALS-PASS", false, false))
        return 1;
    puts("test: WebGL triangles sharing edges cover each pixel exactly once");
    if (!run_fixture("webgl-seams.js", "WEBGL-SEAMS-PASS", false, false))
        return 1;
    puts("test: WebGL draws over one submission split exactly into parts");
    if (!run_fixture(
            "webgl-big-draws.js", "WEBGL-BIG-DRAWS-PASS", false, false))
        return 1;
    puts("test: EXT_blend_minmax takes per-channel minimum and maximum");
    if (!run_fixture(
            "webgl-blend-minmax.js", "WEBGL-BLEND-MINMAX-PASS", false, false))
        return 1;
    puts("test: FUNC_SUBTRACT and FUNC_REVERSE_SUBTRACT weight, subtract and clamp");
    if (!run_fixture(
            "webgl-blend-subtract.js", "WEBGL-BLEND-SUBTRACT-PASS", false, false))
        return 1;
    puts("test: every blend factor the GE takes, in both slots, with blendColor");
    if (!run_fixture(
            "webgl-blend-factors.js", "WEBGL-BLEND-FACTORS-PASS", false, false))
        return 1;
    puts("test: detached WebGL flush retains commands until reattachment");
    if (!run_deferred_webgl_flush()) return 1;
    puts("test: a WebGL frame flushed in parts is shown only once complete");
    if (!run_snapshot_copy_publication() || !run_webgl_frame_publication()) return 1;
    puts("test: a native canvas surface moves with its table");
    if (!run_native_surface_table_move()) return 1;
    if (!run_webgl_index_identity_invalidation()) return 1;
    if (!run_webgl_shader_diagnostics()) return 1;
    puts("test: installable Prism Break exercises levels, input, and effects");
    if (!run_prism_break_game()) return 1;
    puts("test: Treadline Arena exercises modes, gadgets, and tank combat");
    if (!run_treadline_arena_game()) return 1;
    puts("test: installed Prism Break reopens from its offline resource pack");
    if (!run_prism_break_offline_reopen()) return 1;
    puts("tilefinch-canvas-webgl-conformance-tests: all checks passed");
    return 0;
}

#include "js_runtime_internal.h"
#include "tilefinch/pixel_math.h"

#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

static lxb_dom_node_t *webgl_resolve_canvas(
    DomBridge *bridge, int64_t handle);

bool script_runtime_webgl_depth_readback_required(
    bool preserve_drawing_buffer, unsigned initial_clear_mask)
{
    return preserve_drawing_buffer
        || (initial_clear_mask & UINT32_C(0x00000100)) == 0u;
}

bool script_runtime_webgl_antialias_edges_admit(
    size_t admitted_indices, size_t requested_indices)
{
    const size_t limit = 512u;
    return admitted_indices <= limit
        && requested_indices <= limit - admitted_indices;
}

bool script_runtime_webgl_antialias_radius_admit(
    float projected_radius_squared)
{
    return isfinite(projected_radius_squared)
        && projected_radius_squared >= 9.0f;
}

bool script_runtime_webgl_temporal_matrix_admit(
    const float previous[16], const float current[16], bool *moved)
{
    if (moved != NULL) *moved = false;
    if (previous == NULL || current == NULL || moved == NULL) return false;
    float maximum_delta = 0.0f;
    for (size_t at = 0; at < 16u; at++) {
        if (!isfinite(previous[at]) || !isfinite(current[at])) return false;
        float delta = fabsf(previous[at] - current[at]);
        if (delta > maximum_delta) maximum_delta = delta;
    }
    /* A large camera cut gets no history. Tiny float noise gets no redundant
       draw. The admitted interval covers the bounded shake used by modest
       games while keeping a prior edge close enough to read as coverage. */
    if (maximum_delta > 0.20f) return false;
    *moved = maximum_delta >= 0.0005f;
    return true;
}

bool script_runtime_webgl_temporal_geometry_admit(
    bool has_instance_matrix, bool has_instance_transform)
{
    /* The bounded temporal pass retains the preceding camera matrix, not a
       second copy of every instance transform. Reprojecting current tank or
       sprite transforms through the old camera produces a false history edge
       at a position that never existed. Static/non-instanced geometry is the
       only shape for which the retained matrix is sufficient evidence. */
    return !has_instance_matrix && !has_instance_transform;
}

#if defined(__PSP__)
static bool webgl_temporal_matrix_same(const float left[16],
                                       const float right[16])
{
    if (left == NULL || right == NULL) return false;
    for (size_t at = 0; at < 16u; at++) {
        if (!isfinite(left[at]) || !isfinite(right[at])
            || fabsf(left[at] - right[at]) > 0.00001f) return false;
    }
    return true;
}
#endif

#if defined(__PSP__)
#include "tilefinch/ge_scratch.h"
#include "tilefinch/psp_display.h"
#include "tilefinch/psp_media_present.h"
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#include <pspge.h>
#include <pspgu.h>
#include <pspgum.h>
#include <pspkernel.h>
#pragma GCC diagnostic pop
#endif

/* This is intentionally a command translator, not a software implementation
   of GLSL. webgl.js admits a small fixed-function-compatible shader shape and
   serializes bounded draws here. Untrusted values are revalidated at this
   boundary before either the host rasterizer or PSP GE sees them. */
#define WEBGL_COMMAND_WORDS 96u
#define WEBGL_STENCIL_WORDS 7u
#define WEBGL_TEXTURE_WORDS 9u
#define WEBGL_WIRE_HEADER_WORDS 4u
#define WEBGL_COMMAND_WIRE_MAGIC UINT32_C(0x54465743)
#define WEBGL_TEXTURE_WIRE_MAGIC UINT32_C(0x54465754)
#define WEBGL_WIRE_VERSION 5u
#define WEBGL_COMMAND_LIMIT 64u
/* Material records (wire v5 extension): one 256-word record per command
   slot, selected by command word 95 = slot + 1. They carry the uniform
   terms the link-time semantic pass mapped onto GE fixed function. */
#define WEBGL_MATERIAL_WIRE_MAGIC UINT32_C(0x5446574d)
#define WEBGL_MATERIAL_WORDS 256u
#define WEBGL_MATERIAL_LIGHTS 4u
#define WEBGL_MATERIAL_LIGHTING 1u
#define WEBGL_MATERIAL_FOG 2u
#define WEBGL_MATERIAL_POINT_SIZE 4u
#define WEBGL_MATERIAL_TEXTURE_TRANSFORM 8u
#define WEBGL_MATERIAL_SPECULAR 16u
#define WEBGL_MATERIAL_ALPHA_TEST 32u
#define WEBGL_MATERIAL_POINT_COORD 64u
#define WEBGL_MATERIAL_POINT_COORD_FLIP 128u
#define WEBGL_MATERIAL_SPLIT 256u
#define WEBGL_MATERIAL_PROGRAM 512u
#define WEBGL_MATERIAL_FLAGS 1023u
/* Per-vertex program (webgl.js compileVertexProgram): header word, 32
   two-word steps, then 15 vec4 constants. Work is bounded per draw. */
#define WEBGL_PROGRAM_WORD 128u
#define WEBGL_PROGRAM_CONSTANT_WORD 194u
#define WEBGL_PROGRAM_STEPS 32u
#define WEBGL_PROGRAM_CONSTANTS 15u
#define WEBGL_PROGRAM_STEP_LIMIT 65536u
#define WEBGL_PROGRAM_OPS 38u
/* Material record words 116-117: the normal buffer's id and generation. */
#define WEBGL_MATERIAL_NORMAL_IDENTITY_WORD 116u
#define WEBGL_POINT_SIZE_LIMIT 64.0f
#define WEBGL_SOURCE_LIMIT 32u
#define WEBGL_TEXTURE_LIMIT 8u
#define WEBGL_VERTEX_LIMIT 4096u
#define WEBGL_INSTANCE_LIMIT 64u
#define WEBGL_PIXEL_LIMIT 131072u
#define WEBGL_RASTER_WORK_LIMIT (4u * 1024u * 1024u)

_Static_assert(WEBGL_SOURCE_LIMIT == 24u + WEBGL_TEXTURE_LIMIT,
               "24 buffer payloads plus eight texture payloads fill sources");
_Static_assert(sizeof(float) == sizeof(uint32_t),
               "the WebGL wire requires 32-bit native float words");

/* A process-wide incarnation is security authority, not page state.  Keep it
   as two 32-bit words protected by a tiny creation-time lock: Allegrex has no
   atomic 64-bit load/store, while realm creation is far outside frame paths. */
static atomic_flag webgl_realm_epoch_lock = ATOMIC_FLAG_INIT;
static uint32_t webgl_realm_epoch_next_high;
static uint32_t webgl_realm_epoch_next_low;

bool js_webgl_realm_epoch_advance(DomBridge *bridge)
{
    if (bridge == NULL) return false;
    bool locked = false;
    for (size_t attempt = 0; attempt < 1024u; attempt++) {
        if (!atomic_flag_test_and_set_explicit(
                &webgl_realm_epoch_lock, memory_order_acquire)) {
            locked = true;
            break;
        }
    }
    if (!locked) return false;
    if (webgl_realm_epoch_next_high == UINT32_MAX
        && webgl_realm_epoch_next_low == UINT32_MAX) {
        atomic_flag_clear_explicit(
            &webgl_realm_epoch_lock, memory_order_release);
        return false;
    }
    webgl_realm_epoch_next_low++;
    if (webgl_realm_epoch_next_low == 0u) webgl_realm_epoch_next_high++;
    bridge->webgl_realm_epoch_high = webgl_realm_epoch_next_high;
    bridge->webgl_realm_epoch_low = webgl_realm_epoch_next_low;
    atomic_flag_clear_explicit(
        &webgl_realm_epoch_lock, memory_order_release);
    return bridge->webgl_realm_epoch_high != 0u
        || bridge->webgl_realm_epoch_low != 0u;
}

bool script_runtime_webgl_cache_admit(
    ScriptWebglCacheAdmission *state,
    uint32_t realm_epoch_high,
    uint32_t realm_epoch_low,
    int64_t canvas_handle,
    bool *reset)
{
    if (state == NULL || reset == NULL
        || (realm_epoch_high == 0u && realm_epoch_low == 0u)) return false;
    *reset = !state->valid
        || state->realm_epoch_high != realm_epoch_high
        || state->realm_epoch_low != realm_epoch_low
        || state->canvas_handle != canvas_handle;
    if (*reset) {
        state->realm_epoch_high = realm_epoch_high;
        state->realm_epoch_low = realm_epoch_low;
        state->canvas_handle = canvas_handle;
        state->cached_entries = 0;
        state->cached_bytes = 0;
        state->valid = true;
    }
    return true;
}

static bool webgl_texture_key_equal(const ScriptWebglTextureKey *left,
                                    const ScriptWebglTextureKey *right)
{
    return left->identifier == right->identifier
        && left->generation == right->generation
        && left->width == right->width
        && left->height == right->height
        && left->bytes == right->bytes;
}

static size_t webgl_texture_cache_find(const ScriptWebglTextureCache *cache,
                                       const ScriptWebglTextureKey *key)
{
    for (size_t entry = 0; entry < SCRIPT_WEBGL_TEXTURE_CACHE_ENTRY_LIMIT;
         entry++) {
        if (cache->entries[entry].valid
            && webgl_texture_key_equal(&cache->entries[entry].key, key))
            return entry;
    }
    return SIZE_MAX;
}

/* First gap of `bytes` between the valid entries, which never overlap. */
static bool webgl_texture_cache_gap(const ScriptWebglTextureCache *cache,
                                    size_t capacity, size_t bytes,
                                    size_t *offset)
{
    size_t order[SCRIPT_WEBGL_TEXTURE_CACHE_ENTRY_LIMIT];
    size_t count = 0;
    for (size_t entry = 0; entry < SCRIPT_WEBGL_TEXTURE_CACHE_ENTRY_LIMIT;
         entry++) {
        if (!cache->entries[entry].valid) continue;
        size_t at = count++;
        while (at > 0 && cache->entries[order[at - 1u]].offset
                             > cache->entries[entry].offset) {
            order[at] = order[at - 1u];
            at--;
        }
        order[at] = entry;
    }
    size_t start = 0;
    for (size_t i = 0; i < count; i++) {
        const ScriptWebglTextureCacheEntry *entry = &cache->entries[order[i]];
        if (entry->offset >= start && bytes <= entry->offset - start) {
            *offset = start;
            return true;
        }
        start = entry->offset + entry->key.bytes;
    }
    if (start > capacity || bytes > capacity - start) return false;
    *offset = start;
    return true;
}

bool script_runtime_webgl_texture_cache_place(
    ScriptWebglTextureCache *cache, size_t capacity,
    const ScriptWebglTextureKey *textures, size_t count,
    size_t slots[], bool upload[], bool *reset)
{
    if (cache == NULL || reset == NULL
        || (count != 0u && (textures == NULL || slots == NULL
                            || upload == NULL))) return false;
    *reset = false;
    if (count > SCRIPT_WEBGL_TEXTURE_CACHE_ENTRY_LIMIT) {
        memset(cache, 0, sizeof(*cache));
        return false;
    }
    /* `last_used == clock` marks this frame's textures; a wrapped clock
       restarts every age rather than make old entries look current. */
    if (cache->clock == UINT32_MAX) {
        cache->clock = 0;
        for (size_t entry = 0; entry < SCRIPT_WEBGL_TEXTURE_CACHE_ENTRY_LIMIT;
             entry++) cache->entries[entry].last_used = 0;
    }
    uint32_t now = ++cache->clock;
    for (size_t i = 0; i < count; i++) {
        upload[i] = false;
        slots[i] = webgl_texture_cache_find(cache, &textures[i]);
        if (slots[i] != SIZE_MAX) cache->entries[slots[i]].last_used = now;
    }
    bool placed = true;
    for (size_t i = 0; i < count && placed; i++) {
        if (slots[i] != SIZE_MAX) continue;
        /* An identical texture placed earlier in this frame. */
        slots[i] = webgl_texture_cache_find(cache, &textures[i]);
        if (slots[i] != SIZE_MAX) continue;
        placed = false;
        for (size_t attempt = 0;
             attempt <= SCRIPT_WEBGL_TEXTURE_CACHE_ENTRY_LIMIT; attempt++) {
            size_t free_entry = SIZE_MAX, offset = 0;
            for (size_t entry = 0;
                 entry < SCRIPT_WEBGL_TEXTURE_CACHE_ENTRY_LIMIT; entry++) {
                if (!cache->entries[entry].valid) {
                    free_entry = entry;
                    break;
                }
            }
            if (free_entry != SIZE_MAX
                && webgl_texture_cache_gap(cache, capacity,
                                           textures[i].bytes, &offset)) {
                cache->entries[free_entry] = (ScriptWebglTextureCacheEntry) {
                    .key = textures[i], .offset = offset,
                    .last_used = now, .valid = true
                };
                slots[i] = free_entry;
                upload[i] = true;
                placed = true;
                break;
            }
            size_t victim = SIZE_MAX;
            for (size_t entry = 0;
                 entry < SCRIPT_WEBGL_TEXTURE_CACHE_ENTRY_LIMIT; entry++) {
                const ScriptWebglTextureCacheEntry *candidate =
                    &cache->entries[entry];
                if (!candidate->valid || candidate->last_used == now)
                    continue;
                if (victim == SIZE_MAX || candidate->last_used
                        < cache->entries[victim].last_used) victim = entry;
            }
            if (victim == SIZE_MAX) break;
            cache->entries[victim].valid = false;
        }
    }
    if (placed) return true;
    /* The frame's own textures leave no gap that fits: repack them all. */
    *reset = true;
    memset(cache->entries, 0, sizeof(cache->entries));
    size_t used = 0;
    for (size_t i = 0; i < count; i++) {
        slots[i] = webgl_texture_cache_find(cache, &textures[i]);
        upload[i] = false;
        if (slots[i] != SIZE_MAX) continue;
        if (textures[i].bytes > capacity - used) {
            memset(cache, 0, sizeof(*cache));
            return false;
        }
        cache->entries[i] = (ScriptWebglTextureCacheEntry) {
            .key = textures[i], .offset = used, .last_used = now,
            .valid = true
        };
        slots[i] = i;
        upload[i] = true;
        used += textures[i].bytes;
    }
    return true;
}

bool script_runtime_webgl_geometry_cache_admit(
    ScriptWebglGeometryCacheState *state,
    uint32_t realm_epoch_high,
    uint32_t realm_epoch_low,
    int64_t canvas_handle,
    const ScriptWebglGeometryCacheSignature *signature,
    size_t bytes,
    size_t *slot,
    bool *hit,
    bool *reset)
{
    if (state == NULL || signature == NULL || slot == NULL || hit == NULL
        || reset == NULL || bytes == 0u
        || bytes > SCRIPT_WEBGL_GEOMETRY_CACHE_BYTE_LIMIT
        || (realm_epoch_high == 0u && realm_epoch_low == 0u)) return false;
    *reset = !state->valid
        || state->realm_epoch_high != realm_epoch_high
        || state->realm_epoch_low != realm_epoch_low
        || state->canvas_handle != canvas_handle;
    if (*reset) {
        memset(state, 0, sizeof(*state));
        state->realm_epoch_high = realm_epoch_high;
        state->realm_epoch_low = realm_epoch_low;
        state->canvas_handle = canvas_handle;
        state->valid = true;
    }
    state->clock++;
    if (state->clock == 0u) {
        uint32_t old_ages[SCRIPT_WEBGL_GEOMETRY_CACHE_ENTRY_LIMIT];
        size_t valid_count = 0u;
        for (size_t i = 0; i < SCRIPT_WEBGL_GEOMETRY_CACHE_ENTRY_LIMIT; i++) {
            old_ages[i] = state->records[i].age;
            if (state->records[i].valid) valid_count++;
        }
        for (size_t i = 0; i < SCRIPT_WEBGL_GEOMETRY_CACHE_ENTRY_LIMIT; i++) {
            if (!state->records[i].valid) continue;
            uint32_t rank = 1u;
            for (size_t other = 0;
                 other < SCRIPT_WEBGL_GEOMETRY_CACHE_ENTRY_LIMIT; other++) {
                if (!state->records[other].valid || other == i) continue;
                if (old_ages[other] < old_ages[i]
                    || (old_ages[other] == old_ages[i] && other < i)) rank++;
            }
            state->records[i].age = rank;
        }
        state->clock = (uint32_t) valid_count + 1u;
    }
    for (size_t i = 0; i < SCRIPT_WEBGL_GEOMETRY_CACHE_ENTRY_LIMIT; i++) {
        ScriptWebglGeometryCacheRecord *record = &state->records[i];
        if (record->valid && record->bytes == bytes
            && memcmp(&record->signature, signature,
                      sizeof(*signature)) == 0) {
            record->age = state->clock;
            *slot = i;
            *hit = true;
            return true;
        }
    }
    size_t selected = SCRIPT_WEBGL_GEOMETRY_CACHE_ENTRY_LIMIT;
    for (size_t i = 0; i < SCRIPT_WEBGL_GEOMETRY_CACHE_ENTRY_LIMIT; i++) {
        if (!state->records[i].valid) { selected = i; break; }
    }
    if (selected == SCRIPT_WEBGL_GEOMETRY_CACHE_ENTRY_LIMIT) {
        selected = 0u;
        for (size_t i = 1; i < SCRIPT_WEBGL_GEOMETRY_CACHE_ENTRY_LIMIT; i++) {
            if (state->records[i].age < state->records[selected].age)
                selected = i;
        }
    }
    ScriptWebglGeometryCacheRecord *record = &state->records[selected];
    if (record->valid) state->retained_bytes -= record->bytes;
    record->valid = false;
    while (bytes > SCRIPT_WEBGL_GEOMETRY_CACHE_BYTE_LIMIT
                       - state->retained_bytes) {
        size_t victim = SCRIPT_WEBGL_GEOMETRY_CACHE_ENTRY_LIMIT;
        for (size_t i = 0; i < SCRIPT_WEBGL_GEOMETRY_CACHE_ENTRY_LIMIT; i++) {
            if (i == selected || !state->records[i].valid) continue;
            if (victim == SCRIPT_WEBGL_GEOMETRY_CACHE_ENTRY_LIMIT
                || state->records[i].age < state->records[victim].age) {
                victim = i;
            }
        }
        if (victim == SCRIPT_WEBGL_GEOMETRY_CACHE_ENTRY_LIMIT) return false;
        state->retained_bytes -= state->records[victim].bytes;
        memset(&state->records[victim], 0, sizeof(state->records[victim]));
    }
    *record = (ScriptWebglGeometryCacheRecord) {
        .signature = *signature,
        .bytes = bytes,
        .age = state->clock,
        .valid = true
    };
    state->retained_bytes += bytes;
    *slot = selected;
    *hit = false;
    return true;
}

bool script_runtime_webgl_geometry_cache_lit_layout(
    const ScriptWebglGeometryCacheState *state,
    uint32_t realm_epoch_high,
    uint32_t realm_epoch_low,
    int64_t canvas_handle,
    const ScriptWebglGeometryCacheSignature *signature,
    uint32_t *base,
    uint32_t *vertices,
    uint32_t *indices)
{
    if (state == NULL || signature == NULL || !state->valid
        || state->realm_epoch_high != realm_epoch_high
        || state->realm_epoch_low != realm_epoch_low
        || state->canvas_handle != canvas_handle) return false;
    for (size_t i = 0; i < SCRIPT_WEBGL_GEOMETRY_CACHE_ENTRY_LIMIT; i++) {
        const ScriptWebglGeometryCacheRecord *record = &state->records[i];
        if (!record->valid || !record->lit_layout
            || memcmp(&record->signature, signature, sizeof(*signature)) != 0)
            continue;
        *base = record->lit_base;
        *vertices = record->lit_vertices;
        *indices = record->lit_indices;
        return true;
    }
    return false;
}

bool script_runtime_webgl_lit_span_index(uint32_t base, uint32_t vertices,
                                         uint32_t index, uint16_t *rebased)
{
    if (index < base || index - base >= vertices
        || index - base > UINT16_MAX) return false;
    *rebased = (uint16_t) (index - base);
    return true;
}

void script_runtime_webgl_geometry_cache_set_lit_layout(
    ScriptWebglGeometryCacheState *state, size_t slot, uint32_t base,
    uint32_t vertices, uint32_t indices)
{
    if (state == NULL || slot >= SCRIPT_WEBGL_GEOMETRY_CACHE_ENTRY_LIMIT
        || !state->records[slot].valid) return;
    ScriptWebglGeometryCacheRecord *record = &state->records[slot];
    record->lit_layout = true;
    record->lit_base = base;
    record->lit_vertices = vertices;
    record->lit_indices = indices;
}

enum {
    WEBGL_POINTS = 0,
    WEBGL_LINES = 1,
    WEBGL_LINE_LOOP = 2,
    WEBGL_LINE_STRIP = 3,
    WEBGL_TRIANGLES = 4,
    WEBGL_TRIANGLE_STRIP = 5,
    WEBGL_TRIANGLE_FAN = 6,
    WEBGL_BYTE = 0x1400,
    WEBGL_UNSIGNED_BYTE = 0x1401,
    WEBGL_SHORT = 0x1402,
    WEBGL_UNSIGNED_SHORT = 0x1403,
    WEBGL_FLOAT = 0x1406,
    WEBGL_DEPTH_BUFFER_BIT = 0x0100,
    WEBGL_STENCIL_BUFFER_BIT = 0x0400,
    WEBGL_COLOR_BUFFER_BIT = 0x4000,
    WEBGL_SRC_COLOR = 0x0300,
    WEBGL_ONE_MINUS_SRC_COLOR = 0x0301,
    WEBGL_SRC_ALPHA = 0x0302,
    WEBGL_ONE_MINUS_SRC_ALPHA = 0x0303,
    WEBGL_DST_ALPHA = 0x0304,
    WEBGL_ONE_MINUS_DST_ALPHA = 0x0305,
    WEBGL_DST_COLOR = 0x0306,
    WEBGL_ONE_MINUS_DST_COLOR = 0x0307,
    WEBGL_SRC_ALPHA_SATURATE = 0x0308,
    WEBGL_ONE = 1,
    WEBGL_ZERO = 0
};

/* Command words 31 and 32 carry the source and destination blend factors:
   one of the enums above, or WEBGL_BLEND_FIXED | 0xBBGGRR, a fixed colour
   (the GE's GU_FIX layout) that webgl.js resolves from blendColor() for
   the constant factors. webgl.js sends DST_ALPHA as ONE, and
   ONE_MINUS_DST_ALPHA and SRC_ALPHA_SATURATE as ZERO: the drawing
   buffer's alpha is 1. */
#define WEBGL_BLEND_FIXED 0x01000000

static bool webgl_blend_fixed(int factor)
{
    return (factor & ~0x00ffffff) == WEBGL_BLEND_FIXED;
}

/* The factors each GE operand can weigh by (pspgu.h sceGuBlendFunc): both
   take the source alpha factors and a fixed colour, and each takes the
   other operand's colour (GU_OTHER_COLOR, GU_ONE_MINUS_OTHER_COLOR), so
   the source is weighed by DST_COLOR and the destination by SRC_COLOR,
   never the reverse. */
static bool webgl_blend_factor_valid(int factor, bool source)
{
    switch (factor) {
    case WEBGL_ZERO: case WEBGL_ONE:
    case WEBGL_SRC_ALPHA: case WEBGL_ONE_MINUS_SRC_ALPHA:
        return true;
    case WEBGL_DST_COLOR: case WEBGL_ONE_MINUS_DST_COLOR:
        return source;
    case WEBGL_SRC_COLOR: case WEBGL_ONE_MINUS_SRC_COLOR:
        return !source;
    default:
        return webgl_blend_fixed(factor);
    }
}

/* Command word 27: blending off, or the blend equation (webgl.js BLEND_WIRE). */
enum {
    WEBGL_BLEND_OFF = 0,
    WEBGL_BLEND_ADD = 1,
    WEBGL_BLEND_MIN = 2,
    WEBGL_BLEND_MAX = 3,
    WEBGL_BLEND_SUBTRACT = 4,
    WEBGL_BLEND_REVERSE_SUBTRACT = 5
};

static bool webgl_blend_alpha_factor(int factor)
{
    return factor == WEBGL_ZERO || factor == WEBGL_ONE
        || factor == WEBGL_SRC_ALPHA || factor == WEBGL_ONE_MINUS_SRC_ALPHA;
}

/* Only an unblended draw, or a FUNC_ADD draw weighed by ZERO, ONE and the
   source alpha, gets an antialiasing coverage fringe. The fringe is a
   partial-coverage blend of the fragment over the retained pixel (an
   "over" blend on the GE). MIN/MAX have no partial form, and a subtraction
   clamps each sample at zero before a multisample resolve would average
   it, so a coverage-weighted subtraction is not what a multisample buffer
   would give; the GE's fixed "over" fringe would even lighten the edge of
   a draw that darkens. A colour or fixed-colour factor (a multiply, a
   constant opacity) has no coverage form in the fragment's alpha either:
   the "over" fringe would draw a multiply's edge as a plain mix. */
static bool webgl_blend_has_fringe(int blend, int source_factor,
                                   int destination_factor)
{
    return blend == WEBGL_BLEND_OFF
        || (blend == WEBGL_BLEND_ADD
            && webgl_blend_alpha_factor(source_factor)
            && webgl_blend_alpha_factor(destination_factor));
}

typedef struct {
    const uint8_t *bytes;
    size_t length;
    JSValue buffer;
} WebglSource;

typedef struct {
    uint32_t identifier;
    uint32_t generation;
    int width;
    int height;
    int source;
    int minimum_filter;
    int magnification_filter;
    bool repeat_s;
    bool repeat_t;
    bool premultiply_on_sample;
} WebglTexture;

/* A software-raster vertex. clip is the homogeneous clip-space position;
   x, y (pixels, y down), z (0..1) and inverse_w are its projection, valid
   only when geometry_valid (inside the near and far planes and the guard
   band). clip_valid alone lets a triangle that crosses the near or far
   plane be clipped instead of dropped. */
typedef struct {
    float x;
    float y;
    float z;
    float inverse_w;
    float clip[4];
    float u;
    float v;
    float red;
    float green;
    float blue;
    float alpha;
    /* Material draws only: separate specular (0..255, added after the
       texture), the GE fog factor (1 = no fog) and the point size. */
    float specular[3];
    float fog;
    float point_size;
    bool clip_valid;
    bool geometry_valid;
} WebglVertex;

typedef struct {
    const WebglSource *source;
    size_t stride;
    size_t offset;
    int size;
    int type;
    bool normalized;
} WebglAttributeView;

typedef struct {
    int type; /* 1 directional (vector = direction), 2 point (position) */
    float vector[3];
    float diffuse[3];
    float specular[3];
    float attenuation[3];
} WebglMaterialLight;

typedef struct {
    uint32_t flags;
    uint32_t light_count;
    float model_view[16];
    float projection[16];
    float ambient[3];
    float emissive[3];
    float specular[3];
    float shininess;
    float fog_color[3];
    float fog_near;
    float fog_far;
    float point_size;
    float point_scale;
    float texture_transform[6];
    float alpha_reference;
    WebglAttributeView normal;
    WebglMaterialLight lights[WEBGL_MATERIAL_LIGHTS];
    /* WEBGL_MATERIAL_PROGRAM: the per-vertex colour program. */
    uint32_t program_steps;
    uint32_t program_outputs; /* 1 rgb factor, 2 alpha factor */
    uint32_t program_out;
    uint32_t program_code[WEBGL_PROGRAM_STEPS * 2u];
    float program_constants[WEBGL_PROGRAM_CONSTANTS][4];
} WebglMaterial;

typedef struct {
    const WebglSource *index_source;
    const WebglMaterial *material;
    WebglAttributeView position;
    WebglAttributeView color;
    WebglAttributeView texcoord;
    WebglAttributeView instance_matrix;
    WebglAttributeView instance_color;
    WebglAttributeView instance_transform;
    float matrix[16];
    float uniform[4];
    uint32_t first;
    size_t index_offset;
    int index_type;
    int viewport_x;
    int viewport_y;
    int viewport_width;
    int viewport_height;
    uint32_t instance_count;
    bool indexed;
} WebglDecodedDraw;

typedef enum {
    WEBGL_JS_READ_INVALID = 0,
    WEBGL_JS_READ_OK,
    WEBGL_JS_READ_EXCEPTION
} WebglJsReadResult;

static uint32_t webgl_wire_u32(const uint8_t *bytes, size_t index)
{
    uint32_t value = 0;
    memcpy(&value, bytes + index * sizeof(value), sizeof(value));
    return value;
}

static int32_t webgl_wire_i32(const uint8_t *bytes, size_t index)
{
    int32_t value = 0;
    memcpy(&value, bytes + index * sizeof(value), sizeof(value));
    return value;
}

static float webgl_wire_float(const uint8_t *bytes, size_t index)
{
    float value = 0.0f;
    memcpy(&value, bytes + index * sizeof(value), sizeof(value));
    return value;
}

static bool webgl_integer_in_range(int32_t value, int minimum, int maximum,
                                   int *output)
{
    if (output == NULL || value < minimum || value > maximum) return false;
    *output = (int) value;
    return true;
}

static bool webgl_wire_header(const uint8_t *bytes, size_t word_count,
                              uint32_t magic, size_t record_words,
                              size_t record_limit, size_t *record_count)
{
    if (bytes == NULL || record_count == NULL
        || word_count < WEBGL_WIRE_HEADER_WORDS
        || webgl_wire_u32(bytes, 0u) != magic
        || webgl_wire_u32(bytes, 1u) != WEBGL_WIRE_VERSION
        || webgl_wire_u32(bytes, 2u) != record_words) return false;
    uint32_t count = webgl_wire_u32(bytes, 3u);
    if (count > record_limit) return false;
    size_t used_words = WEBGL_WIRE_HEADER_WORDS
        + (size_t) count * record_words;
    size_t capacity_words = WEBGL_WIRE_HEADER_WORDS
        + record_limit * record_words;
    /* The browser uses one reusable maximum-capacity view to avoid a typed
       array allocation per flush. Native callers may instead pass the exact
       used prefix. Reject every other trailing/truncated shape so stale or
       hostile words cannot become an accidental extension of the wire ABI. */
    if (word_count != used_words && word_count != capacity_words)
        return false;
    *record_count = count;
    return true;
}

static WebglJsReadResult webgl_typed_values(
    JSContext *context, JSValueConst value, size_t element_size,
    const uint8_t **bytes, size_t *count, JSValue *buffer)
{
    size_t offset = 0, length = 0, bytes_per_element = 0;
    *buffer = JS_GetTypedArrayBuffer(
        context, value, &offset, &length, &bytes_per_element);
    if (JS_IsException(*buffer)) return WEBGL_JS_READ_EXCEPTION;
    size_t buffer_length = 0;
    uint8_t *storage = JS_GetArrayBuffer(context, &buffer_length, *buffer);
    if (storage == NULL || bytes_per_element != element_size
        || offset > buffer_length || length > buffer_length - offset
        || length % element_size != 0u) {
        JS_FreeValue(context, *buffer);
        *buffer = JS_UNDEFINED;
        return WEBGL_JS_READ_INVALID;
    }
    *bytes = storage + offset;
    *count = length / element_size;
    return WEBGL_JS_READ_OK;
}

static void webgl_sources_release(JSContext *context,
                                  WebglSource sources[WEBGL_SOURCE_LIMIT],
                                  size_t count)
{
    for (size_t i = 0; i < count; i++) JS_FreeValue(context, sources[i].buffer);
}

static void webgl_source_entries_release(JSContext *context,
                                         JSValue entries[WEBGL_SOURCE_LIMIT],
                                         size_t count)
{
    for (size_t i = 0; i < count; i++) JS_FreeValue(context, entries[i]);
}

/* Reading the author's source list runs getters and Proxy traps, which can
   detach any buffer. Collect the entries first, before any raw pointer is
   resolved; webgl_sources_resolve then reads them without calling back into
   JavaScript. */
static WebglJsReadResult webgl_source_entries_collect(
    JSContext *context, JSValueConst value,
    JSValue entries[WEBGL_SOURCE_LIMIT], size_t *count)
{
    *count = 0;
    JSValue length_value = JS_GetPropertyStr(context, value, "length");
    uint32_t length = 0;
    if (JS_IsException(length_value)) return WEBGL_JS_READ_EXCEPTION;
    if (JS_ToUint32(context, &length, length_value) < 0) {
        JS_FreeValue(context, length_value);
        return WEBGL_JS_READ_EXCEPTION;
    }
    JS_FreeValue(context, length_value);
    if (length > WEBGL_SOURCE_LIMIT) return WEBGL_JS_READ_INVALID;
    for (uint32_t i = 0; i < length; i++) {
        JSValue entry = JS_GetPropertyUint32(context, value, i);
        if (JS_IsException(entry)) {
            webgl_source_entries_release(context, entries, *count);
            *count = 0;
            return WEBGL_JS_READ_EXCEPTION;
        }
        entries[(*count)++] = entry;
    }
    return WEBGL_JS_READ_OK;
}

static WebglJsReadResult webgl_sources_resolve(
    JSContext *context, JSValue entries[WEBGL_SOURCE_LIMIT],
    size_t entry_count, WebglSource sources[WEBGL_SOURCE_LIMIT],
    size_t *count)
{
    *count = 0;
    for (size_t i = 0; i < entry_count; i++) {
        size_t offset = 0, byte_length = 0, bytes_per_element = 0;
        JSValue buffer = JS_GetTypedArrayBuffer(
            context, entries[i], &offset, &byte_length, &bytes_per_element);
        if (JS_IsException(buffer)) {
            webgl_sources_release(context, sources, *count);
            *count = 0;
            return WEBGL_JS_READ_EXCEPTION;
        }
        size_t storage_length = 0;
        uint8_t *storage = JS_GetArrayBuffer(context, &storage_length, buffer);
        if (storage == NULL || bytes_per_element == 0u
            || offset > storage_length
            || byte_length > storage_length - offset) {
            JS_FreeValue(context, buffer);
            webgl_sources_release(context, sources, *count);
            *count = 0;
            return WEBGL_JS_READ_INVALID;
        }
        sources[*count] = (WebglSource) {
            .bytes = storage + offset,
            .length = byte_length,
            .buffer = buffer
        };
        (*count)++;
    }
    return WEBGL_JS_READ_OK;
}

static bool webgl_textures_read(const uint8_t *values, size_t value_count,
                                const WebglSource *sources,
                                size_t source_count,
                                WebglTexture textures[WEBGL_TEXTURE_LIMIT],
                                size_t *texture_count, bool software)
{
    if (value_count % WEBGL_TEXTURE_WORDS != 0u
        || value_count / WEBGL_TEXTURE_WORDS > WEBGL_TEXTURE_LIMIT) {
        return false;
    }
    *texture_count = value_count / WEBGL_TEXTURE_WORDS;
    size_t retained = 0;
    const int dimension = software ? JS_SOFTWARE_TEXTURE_MAX_DIMENSION : 512;
    const size_t byte_limit = software ? JS_SOFTWARE_TEXTURE_MAX_BYTES : 416u * 1024u;
    for (size_t i = 0; i < *texture_count; i++) {
        size_t at = i * WEBGL_TEXTURE_WORDS;
        int identifier = 0, generation = 0, width = 0, height = 0;
        int source = 0, minimum = 0, magnification = 0;
        int repeat_s = 0, t_flags = 0;
        if (!webgl_integer_in_range(webgl_wire_i32(values, at), 1, INT_MAX,
                                  &identifier)
            || !webgl_integer_in_range(webgl_wire_i32(values, at + 1u),
                                     1, INT_MAX, &generation)
            || !webgl_integer_in_range(webgl_wire_i32(values, at + 2u),
                                     1, dimension, &width)
            || !webgl_integer_in_range(webgl_wire_i32(values, at + 3u),
                                     1, dimension, &height)
            || !webgl_integer_in_range(webgl_wire_i32(values, at + 4u),
                                     0, (int) source_count - 1, &source)
            || !webgl_integer_in_range(webgl_wire_i32(values, at + 5u),
                                     0, INT_MAX, &minimum)
            || !webgl_integer_in_range(webgl_wire_i32(values, at + 6u),
                                     0, INT_MAX, &magnification)
            || !webgl_integer_in_range(webgl_wire_i32(values, at + 7u),
                                     0, 1, &repeat_s)
            || !webgl_integer_in_range(webgl_wire_i32(values, at + 8u),
                                     0, software ? 3 : 1, &t_flags)) return false;
        size_t pixels = (size_t) width * (size_t) height;
        if (pixels > SIZE_MAX / 4u || pixels * 4u > sources[source].length
            || pixels * 4u > byte_limit - retained) return false;
        retained += pixels * 4u;
        textures[i] = (WebglTexture) {
            .identifier = (uint32_t) identifier,
            .generation = (uint32_t) generation,
            .width = width,
            .height = height,
            .source = source,
            .minimum_filter = minimum,
            .magnification_filter = magnification,
            .repeat_s = repeat_s != 0,
            .repeat_t = (t_flags & 1) != 0,
            .premultiply_on_sample = (t_flags & 2) != 0
        };
    }
    return true;
}

static bool webgl_source_scalar(const WebglSource *source, int type,
                                size_t offset, bool normalized, float *value)
{
    if (source == NULL || value == NULL) return false;
    if (type == WEBGL_FLOAT) {
        if (offset > source->length || sizeof(float) > source->length - offset)
            return false;
        memcpy(value, source->bytes + offset, sizeof(*value));
        /* NaN/Inf vertex data is valid buffer content. The primitive decoder
           discards affected geometry without treating the command contract
           as corrupt. */
        return true;
    }
    if (type == WEBGL_BYTE || type == WEBGL_UNSIGNED_BYTE) {
        if (offset >= source->length) return false;
        if (type == WEBGL_BYTE) {
            int8_t signed_value = 0;
            memcpy(&signed_value, source->bytes + offset, sizeof(signed_value));
            *value = normalized
                ? fmaxf(-1.0f, (float) signed_value / 127.0f)
                : (float) signed_value;
        } else {
            *value = normalized ? (float) source->bytes[offset] / 255.0f
                                : (float) source->bytes[offset];
        }
        return true;
    }
    if (type == WEBGL_SHORT || type == WEBGL_UNSIGNED_SHORT) {
        if (offset > source->length || 2u > source->length - offset)
            return false;
        uint16_t raw = 0;
        memcpy(&raw, source->bytes + offset, sizeof(raw));
        if (type == WEBGL_SHORT) {
            int16_t signed_raw = 0;
            memcpy(&signed_raw, &raw, sizeof(signed_raw));
            *value = normalized ? fmaxf(-1.0f, (float) signed_raw / 32767.0f)
                                : (float) signed_raw;
        } else {
            *value = normalized ? (float) raw / 65535.0f : (float) raw;
        }
        return true;
    }
    return false;
}

static size_t webgl_type_bytes(int type)
{
    if (type == WEBGL_BYTE || type == WEBGL_UNSIGNED_BYTE) return 1u;
    if (type == WEBGL_SHORT || type == WEBGL_UNSIGNED_SHORT) return 2u;
    if (type == WEBGL_FLOAT) return 4u;
    return 0u;
}

static uint8_t webgl_channel_byte(float value)
{
    if (!isfinite(value) || value <= 0.0f) return 0;
    if (value >= 255.0f) return 255;
    return (uint8_t) value;
}

#if defined(__PSP__)
static uint32_t webgl_color_modulate(uint32_t color, const float tint[4])
{
    return (uint32_t) webgl_channel_byte(
               (float) (color & 0xffu) * tint[0] + 0.5f)
        | (uint32_t) webgl_channel_byte(
              (float) ((color >> 8) & 0xffu) * tint[1] + 0.5f) << 8
        | (uint32_t) webgl_channel_byte(
              (float) ((color >> 16) & 0xffu) * tint[2] + 0.5f) << 16
        | (uint32_t) webgl_channel_byte(
              (float) (color >> 24) * tint[3] + 0.5f) << 24;
}
#endif

static uint8_t webgl_color_byte(float value)
{
    return webgl_channel_byte(value * 255.0f + 0.5f);
}

/* Same result as fmaxf(0, fminf(value, high)), including a NaN going
   to high. The PSP libc calls are expensive inside the fragment loop. */
static inline float webgl_clamp_unsigned(float value, float high)
{
    return value < high ? (value > 0.0f ? value : 0.0f) : high;
}

static bool webgl_attribute_view(
    const uint8_t *command, size_t slot,
    const WebglSource *sources, size_t source_count,
    WebglAttributeView *view)
{
    int source = 0, size = 0, type = 0, normalized = 0;
    int stride = 0, offset = 0;
    if (view == NULL
        || !webgl_integer_in_range(webgl_wire_i32(command, slot), -1,
                              (int) source_count - 1, &source)
        || !webgl_integer_in_range(webgl_wire_i32(command, slot + 1u),
                                 0, 4, &size)
        || !webgl_integer_in_range(webgl_wire_i32(command, slot + 2u),
                                 0, INT_MAX, &type)
        || !webgl_integer_in_range(webgl_wire_i32(command, slot + 3u),
                                 0, 1, &normalized)
        || !webgl_integer_in_range(webgl_wire_i32(command, slot + 4u),
                                 0, 255, &stride)
        || !webgl_integer_in_range(webgl_wire_i32(command, slot + 5u),
                                 0, INT_MAX, &offset)) return false;
    *view = (WebglAttributeView) {
        .source = source < 0 ? NULL : &sources[source],
        .offset = (size_t) offset,
        .size = size,
        .type = type,
        .normalized = normalized != 0
    };
    if (source < 0 || size == 0) return true;
    size_t scalar_bytes = webgl_type_bytes(type);
    if (scalar_bytes == 0u) return false;
    view->stride = stride != 0 ? (size_t) stride
                               : scalar_bytes * (size_t) size;
    return true;
}

static bool webgl_attribute_from_view(
    const WebglAttributeView *view, uint32_t vertex,
    float output[4], const float fallback[4])
{
    if (view == NULL || output == NULL || fallback == NULL) return false;
    memcpy(output, fallback, sizeof(float) * 4u);
    if (view->source == NULL || view->size == 0) return true;
    size_t scalar_bytes = webgl_type_bytes(view->type);
    if (scalar_bytes == 0u || view->stride == 0u
        || (size_t) vertex > (SIZE_MAX - view->offset) / view->stride)
        return false;
    size_t base = view->offset + (size_t) vertex * view->stride;
    if (view->type == WEBGL_FLOAT) {
        /* One bounds test covers every component: webgl_source_scalar's
           per-component test passes exactly when the last one fits. */
        size_t bytes = (size_t) view->size * sizeof(float);
        if (base > view->source->length
            || bytes > view->source->length - base) return false;
        memcpy(output, view->source->bytes + base, bytes);
        return true;
    }
    for (int component = 0; component < view->size; component++) {
        size_t component_offset = base + (size_t) component * scalar_bytes;
        if (component_offset < base
            || !webgl_source_scalar(view->source, view->type,
                                    component_offset, view->normalized,
                                    &output[component])) return false;
    }
    return true;
}

static bool webgl_decode_draw(const uint8_t *command,
                              const WebglSource *sources,
                              size_t source_count,
                              int surface_width, int surface_height,
                              WebglDecodedDraw *draw)
{
    int indexed = 0, first = 0, count = 0;
    int index_source = 0, index_type = 0;
    int index_offset = 0, instance_count = 0;
    if (draw == NULL
        || !webgl_integer_in_range(webgl_wire_i32(command, 2u), 0,
                              INT_MAX, &first)
        || !webgl_integer_in_range(webgl_wire_i32(command, 4u), 0, 1,
                                 &indexed)
        || !webgl_integer_in_range(webgl_wire_i32(command, 3u), 0,
                                 WEBGL_VERTEX_LIMIT, &count)) return false;
    *draw = (WebglDecodedDraw) {
        .first = (uint32_t) first,
        .indexed = indexed != 0
    };
    if (indexed) {
        if (!webgl_integer_in_range(webgl_wire_i32(command, 5u), 0,
                                  (int) source_count - 1, &index_source)
            || !webgl_integer_in_range(webgl_wire_i32(command, 6u), 0,
                                     INT_MAX, &index_type)
            || !webgl_integer_in_range(webgl_wire_i32(command, 7u), 0,
                                     INT_MAX, &index_offset)
            || (index_type != WEBGL_UNSIGNED_BYTE
                && index_type != WEBGL_UNSIGNED_SHORT)) return false;
        draw->index_source = &sources[index_source];
        draw->index_type = index_type;
        draw->index_offset = (size_t) index_offset;
    }
    if (!webgl_attribute_view(
            command, 8u, sources, source_count, &draw->position)
        || !webgl_attribute_view(
            command, 14u, sources, source_count, &draw->color)
        || !webgl_attribute_view(
            command, 20u, sources, source_count, &draw->texcoord)
        || !webgl_attribute_view(
            command, 77u, sources, source_count, &draw->instance_matrix)
        || !webgl_attribute_view(
            command, 83u, sources, source_count, &draw->instance_color)
        || !webgl_attribute_view(
            command, 89u, sources, source_count, &draw->instance_transform)
        || !webgl_integer_in_range(webgl_wire_i32(command, 35u), INT_MIN,
                                 INT_MAX, &draw->viewport_x)
        || !webgl_integer_in_range(webgl_wire_i32(command, 36u), INT_MIN,
                                 INT_MAX, &draw->viewport_y)
        || !webgl_integer_in_range(webgl_wire_i32(command, 37u), 0,
                                 surface_width, &draw->viewport_width)
        || !webgl_integer_in_range(webgl_wire_i32(command, 38u), 0,
                                 surface_height, &draw->viewport_height)
        || !webgl_integer_in_range(webgl_wire_i32(command, 76u), 1,
                                 WEBGL_INSTANCE_LIMIT, &instance_count)) {
        return false;
    }
    draw->instance_count = (uint32_t) instance_count;
    /* JavaScript enforces the same expanded-work ceiling, but the native
       boundary remains authoritative for hostile direct bridge calls. */
    if ((uint32_t) count > WEBGL_VERTEX_LIMIT / draw->instance_count)
        return false;
    if (draw->instance_matrix.source != NULL
        && (draw->instance_matrix.size != 4
            || draw->instance_matrix.type != WEBGL_FLOAT
            || draw->instance_matrix.normalized
            || draw->instance_matrix.stride < sizeof(float) * 16u)) {
        return false;
    }
    if (draw->instance_color.source != NULL
        && draw->instance_color.size != 4) return false;
    if (draw->instance_transform.source != NULL
        && (draw->instance_transform.size != 4
            || draw->instance_transform.type != WEBGL_FLOAT
            || draw->instance_transform.normalized
            || draw->instance_matrix.source != NULL)) return false;
    for (size_t at = 0; at < 16u; at++) {
        float raw = webgl_wire_float(command, 44u + at);
        if (!isfinite(raw)) return false;
        draw->matrix[at] = raw;
    }
    for (size_t at = 0; at < 4u; at++) {
        float raw = webgl_wire_float(command, 60u + at);
        if (!isfinite(raw)) return false;
        draw->uniform[at] = raw;
    }
    return true;
}

static bool webgl_instance_matrix(const WebglDecodedDraw *base,
                                  uint32_t instance, float matrix[16])
{
    if (base == NULL || matrix == NULL || instance >= base->instance_count)
        return false;
    const WebglAttributeView *view = &base->instance_matrix;
    if (view->source == NULL) {
        memset(matrix, 0, sizeof(float) * 16u);
        matrix[0] = matrix[5] = matrix[10] = matrix[15] = 1.0f;
        if (base->instance_transform.source != NULL) {
            float transform[4];
            static const float identity_transform[4] = {0, 0, 0, 1};
            if (!webgl_attribute_from_view(
                    &base->instance_transform, instance, transform,
                    identity_transform)) return false;
            for (size_t component = 0; component < 4u; component++)
                if (!isfinite(transform[component])) return false;
            matrix[0] = matrix[5] = matrix[10] = transform[3];
            matrix[12] = transform[0];
            matrix[13] = transform[1];
            matrix[14] = transform[2];
        }
        return true;
    }
    if ((size_t) instance > (SIZE_MAX - view->offset) / view->stride)
        return false;
    size_t offset = view->offset + (size_t) instance * view->stride;
    if (offset > view->source->length
        || sizeof(float) * 16u > view->source->length - offset) return false;
    memcpy(matrix, view->source->bytes + offset, sizeof(float) * 16u);
    for (size_t at = 0; at < 16u; at++)
        if (!isfinite(matrix[at])) return false;
    return true;
}

static bool webgl_instance_color(const WebglDecodedDraw *base,
                                 uint32_t instance, float color[4])
{
    static const float white[4] = {1, 1, 1, 1};
    if (base == NULL || color == NULL || instance >= base->instance_count)
        return false;
    const WebglAttributeView *view = &base->instance_color;
    /* Instanced game geometry overwhelmingly uses a tightly-packed FLOAT
       vec4 tint. Read that already-validated shape as one bounded copy
       rather than routing its four values through the generic scalar
       decoder. The generic path remains authoritative for every other
       admitted WebGL attribute representation. */
    if (view->source != NULL && view->size == 4
        && view->type == WEBGL_FLOAT && !view->normalized
        && view->stride == sizeof(float) * 4u) {
        if ((size_t) instance > (SIZE_MAX - view->offset) / view->stride)
            return false;
        size_t offset = view->offset + (size_t) instance * view->stride;
        if (offset > view->source->length
            || sizeof(float) * 4u > view->source->length - offset)
            return false;
        memcpy(color, view->source->bytes + offset, sizeof(float) * 4u);
    } else if (!webgl_attribute_from_view(view, instance, color, white)) {
        return false;
    }
    for (size_t component = 0; component < 4u; component++)
        if (!isfinite(color[component])) return false;
    return true;
}

static bool webgl_instance_draw(const WebglDecodedDraw *base,
                                uint32_t instance,
                                WebglDecodedDraw *output)
{
    if (base == NULL || output == NULL) return false;
    float matrix[16];
    if (!webgl_instance_matrix(base, instance, matrix)) return false;
    *output = *base;
    for (size_t column = 0; column < 4u; column++) {
        for (size_t row = 0; row < 4u; row++) {
            float value = 0.0f;
            for (size_t inner = 0; inner < 4u; inner++) {
                value += base->matrix[inner * 4u + row]
                    * matrix[column * 4u + inner];
            }
            if (!isfinite(value)) return false;
            output->matrix[column * 4u + row] = value;
        }
    }
    if (base->instance_color.source != NULL) {
        float color[4];
        if (!webgl_instance_color(base, instance, color)) return false;
        for (size_t component = 0; component < 4u; component++) {
            output->uniform[component] *= color[component];
            if (!isfinite(output->uniform[component])) return false;
        }
    }
    return true;
}

/* Decode command slot `slot`'s material record. present is false for an
   ordinary draw (word 95 = 0). Every float must be finite and every enum
   in range; a malformed record refuses the batch like any wire error. */
static bool webgl_material_decode(const uint8_t *command, size_t slot,
                                  const uint8_t *records, size_t record_count,
                                  const WebglSource *sources,
                                  size_t source_count,
                                  WebglMaterial *material, bool *present)
{
    *present = false;
    uint32_t selector = webgl_wire_u32(command, 95u);
    if (selector == 0u) return true;
    if (records == NULL || selector != slot + 1u || slot >= record_count)
        return false;
    const uint8_t *record = records
        + slot * WEBGL_MATERIAL_WORDS * sizeof(uint32_t);
    *material = (WebglMaterial) {0};
    material->flags = webgl_wire_u32(record, 0u);
    material->light_count = webgl_wire_u32(record, 1u);
    if ((material->flags & ~WEBGL_MATERIAL_FLAGS) != 0u
        || material->light_count > WEBGL_MATERIAL_LIGHTS) return false;
    float *fields[] = {
        material->model_view, material->projection, material->ambient,
        material->emissive, material->specular, &material->shininess,
        material->fog_color, &material->fog_near, &material->fog_far,
        &material->point_size, &material->point_scale,
        material->texture_transform, &material->alpha_reference
    };
    static const size_t widths[] = {16, 16, 3, 3, 3, 1, 3, 1, 1, 1, 1, 6, 1};
    size_t word = 2u;
    for (size_t field = 0; field < sizeof(widths) / sizeof(widths[0]);
         field++) {
        for (size_t at = 0; at < widths[field]; at++, word++) {
            float value = webgl_wire_float(record, word);
            if (!isfinite(value)) return false;
            fields[field][at] = value;
        }
    }
    if (!webgl_attribute_view(record, 58u, sources, source_count,
                              &material->normal)) return false;
    for (uint32_t light = 0; light < material->light_count; light++) {
        size_t base = 64u + (size_t) light * 13u;
        WebglMaterialLight *entry = &material->lights[light];
        entry->type = webgl_wire_i32(record, base);
        if (entry->type != 1 && entry->type != 2) return false;
        float *values[] = {entry->vector, entry->diffuse, entry->specular,
                           entry->attenuation};
        for (size_t group = 0; group < 4u; group++)
            for (size_t at = 0; at < 3u; at++) {
                float value = webgl_wire_float(
                    record, base + 1u + group * 3u + at);
                if (!isfinite(value)) return false;
                values[group][at] = value;
            }
    }
    if ((material->flags & WEBGL_MATERIAL_PROGRAM) != 0u) {
        uint32_t header = webgl_wire_u32(record, WEBGL_PROGRAM_WORD);
        uint32_t steps = header & 0xffu, constants = (header >> 8) & 0xffu;
        material->program_steps = steps;
        material->program_outputs = (header >> 16) & 15u;
        material->program_out = (header >> 20) & 15u;
        if (steps == 0u || steps > WEBGL_PROGRAM_STEPS
            || constants > WEBGL_PROGRAM_CONSTANTS
            || material->program_outputs == 0u
            || material->program_outputs > 3u) return false;
        for (uint32_t step = 0; step < steps; step++) {
            uint32_t word = webgl_wire_u32(
                record, WEBGL_PROGRAM_WORD + 2u + step * 2u);
            uint32_t op = word & 63u, imm = word >> 22;
            if (op >= WEBGL_PROGRAM_OPS
                || (op == 28u && imm >= constants)
                || (op == 29u && (((word >> 14) & 15u) < 3u
                                  || ((word >> 14) & 15u) > 4u
                                  || imm + ((word >> 14) & 15u)
                                      > constants))
                || (op == 27u && (imm < 1u || imm > 4u))) return false;
            material->program_code[step * 2u] = word;
            material->program_code[step * 2u + 1u] = webgl_wire_u32(
                record, WEBGL_PROGRAM_WORD + 3u + step * 2u);
        }
        for (uint32_t at = 0; at < constants * 4u; at++) {
            float value = webgl_wire_float(
                record, WEBGL_PROGRAM_CONSTANT_WORD + at);
            if (!isfinite(value)) return false;
            material->program_constants[at / 4u][at % 4u] = value;
        }
    }
    *present = true;
    return true;
}

static float webgl_clamp_unit(float value)
{
    return value <= 0.0f ? 0.0f : value >= 1.0f ? 1.0f : value;
}

/* The GE's per-vertex lighting equation (colour material on ambient and
   diffuse, non-local viewer off, separate specular), evaluated in the eye
   space MODEL = model-view, VIEW = identity gives it on the PSP. */
static void webgl_material_light(const WebglMaterial *material,
                                 const float eye[3], const float normal[3],
                                 const float base[4], float lit[3],
                                 float specular[3])
{
    float n[3] = {
        material->model_view[0] * normal[0] + material->model_view[4] * normal[1]
            + material->model_view[8] * normal[2],
        material->model_view[1] * normal[0] + material->model_view[5] * normal[1]
            + material->model_view[9] * normal[2],
        material->model_view[2] * normal[0] + material->model_view[6] * normal[1]
            + material->model_view[10] * normal[2]
    };
    float length = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    if (length > 0.000001f) { n[0] /= length; n[1] /= length; n[2] /= length; }
    for (int k = 0; k < 3; k++) {
        lit[k] = material->emissive[k] + base[k] * material->ambient[k];
        specular[k] = 0.0f;
    }
    for (uint32_t index = 0; index < material->light_count; index++) {
        const WebglMaterialLight *light = &material->lights[index];
        float l[3], attenuation = 1.0f;
        if (light->type == 1) {
            memcpy(l, light->vector, sizeof(l));
        } else {
            for (int k = 0; k < 3; k++) l[k] = light->vector[k] - eye[k];
        }
        float distance = sqrtf(l[0] * l[0] + l[1] * l[1] + l[2] * l[2]);
        if (distance > 0.000001f) {
            l[0] /= distance; l[1] /= distance; l[2] /= distance;
        }
        if (light->type == 2) {
            float divisor = light->attenuation[0]
                + light->attenuation[1] * distance
                + light->attenuation[2] * distance * distance;
            attenuation = divisor > 0.000001f ? 1.0f / divisor : 0.0f;
            if (attenuation > 1.0f) attenuation = 1.0f;
        }
        float diffuse = n[0] * l[0] + n[1] * l[1] + n[2] * l[2];
        if (diffuse <= 0.0f) continue;
        for (int k = 0; k < 3; k++)
            lit[k] += attenuation * base[k]
                * webgl_clamp_unit(light->diffuse[k]) * diffuse;
        if ((material->flags & WEBGL_MATERIAL_SPECULAR) == 0u) continue;
        float h[3] = {l[0], l[1], l[2] + 1.0f};
        float h_length = sqrtf(h[0] * h[0] + h[1] * h[1] + h[2] * h[2]);
        if (h_length <= 0.000001f) continue;
        float facing = (n[0] * h[0] + n[1] * h[1] + n[2] * h[2]) / h_length;
        if (facing <= 0.0f) continue;
        float lobe = powf(facing, material->shininess);
        for (int k = 0; k < 3; k++)
            specular[k] += attenuation * webgl_clamp_unit(material->specular[k])
                * webgl_clamp_unit(light->specular[k]) * lobe;
    }
    for (int k = 0; k < 3; k++) {
        lit[k] = webgl_clamp_unit(lit[k]);
        specular[k] = webgl_clamp_unit(specular[k]);
    }
}

/* Per-fragment material terms: alpha test (the GE's GEQUAL reference
   test), separate specular after the texture, then linear fog. Returns
   false for a fragment the alpha test removes. */
static bool webgl_material_shade(const WebglMaterial *material,
                                 const float specular[3], float fog,
                                 float color[4])
{
    if (material == NULL) return true;
    if ((material->flags & WEBGL_MATERIAL_ALPHA_TEST) != 0u
        && color[3] < material->alpha_reference * 255.0f - 0.5f) return false;
    for (int k = 0; k < 3; k++) {
        float value = color[k] + specular[k];
        if ((material->flags & WEBGL_MATERIAL_FOG) != 0u) {
            float f = webgl_clamp_unit(fog);
            value = f * value + (1.0f - f)
                * webgl_clamp_unit(material->fog_color[k]) * 255.0f;
        }
        color[k] = value > 255.0f ? 255.0f : value;
    }
    return true;
}

/* One transcendental step over four lanes: on the PSP on the VFPU (C400,
   saved and restored around the step), elsewhere in C. vsin.q and vcos.q
   take quarter turns, so the lanes are scaled by 2/pi first. */
static void webgl_program_transcendental(uint32_t op, const float in[4],
                                         float out[4])
{
#if defined(_MIPS_ARCH_ALLEGREX)
    float lanes[4] __attribute__((aligned(16)));
    float saved[4] __attribute__((aligned(16)));
    float scale = op == 12u || op == 13u ? 0.63661977f
        : op == 16u ? 1.44269504f : 1.0f;
    for (int k = 0; k < 4; k++) lanes[k] = in[k] * scale;
    switch (op) {
    case 12u:
        __asm__ volatile ("sv.q C400,0(%1)\n" "lv.q C400,0(%0)\n"
            "vsin.q C400,C400\n" "sv.q C400,0(%0)\n" "lv.q C400,0(%1)\n"
            : : "r" (lanes), "r" (saved) : "memory");
        break;
    case 13u:
        __asm__ volatile ("sv.q C400,0(%1)\n" "lv.q C400,0(%0)\n"
            "vcos.q C400,C400\n" "sv.q C400,0(%0)\n" "lv.q C400,0(%1)\n"
            : : "r" (lanes), "r" (saved) : "memory");
        break;
    case 14u:
        __asm__ volatile ("sv.q C400,0(%1)\n" "lv.q C400,0(%0)\n"
            "vsqrt.q C400,C400\n" "sv.q C400,0(%0)\n" "lv.q C400,0(%1)\n"
            : : "r" (lanes), "r" (saved) : "memory");
        break;
    case 15u:
        __asm__ volatile ("sv.q C400,0(%1)\n" "lv.q C400,0(%0)\n"
            "vrsq.q C400,C400\n" "sv.q C400,0(%0)\n" "lv.q C400,0(%1)\n"
            : : "r" (lanes), "r" (saved) : "memory");
        break;
    case 16u: case 17u:
        __asm__ volatile ("sv.q C400,0(%1)\n" "lv.q C400,0(%0)\n"
            "vexp2.q C400,C400\n" "sv.q C400,0(%0)\n" "lv.q C400,0(%1)\n"
            : : "r" (lanes), "r" (saved) : "memory");
        break;
    default:
        __asm__ volatile ("sv.q C400,0(%1)\n" "lv.q C400,0(%0)\n"
            "vlog2.q C400,C400\n" "sv.q C400,0(%0)\n" "lv.q C400,0(%1)\n"
            : : "r" (lanes), "r" (saved) : "memory");
        if (op == 18u)
            for (int k = 0; k < 4; k++) lanes[k] *= 0.69314718f;
        break;
    }
    memcpy(out, lanes, sizeof(lanes));
#else
    for (int k = 0; k < 4; k++) {
        float x = in[k];
        out[k] = op == 12u ? sinf(x) : op == 13u ? cosf(x)
            : op == 14u ? sqrtf(x) : op == 15u ? 1.0f / sqrtf(x)
            : op == 16u ? expf(x) : op == 17u ? exp2f(x)
            : op == 18u ? logf(x) : log2f(x);
    }
#endif
}

/* Runs the material's per-vertex colour program (webgl.js
   compileVertexProgram) with r0-r2 holding the position, texture-
   coordinate and normal attributes. False when an output is not finite:
   the vertex is dropped like non-finite attribute data. */
static bool webgl_program_run(const WebglMaterial *material,
                              float r[16][4], float out[4])
{
    for (uint32_t step = 0; step < material->program_steps; step++) {
        uint32_t w0 = material->program_code[step * 2u];
        uint32_t w1 = material->program_code[step * 2u + 1u];
        uint32_t op = w0 & 63u, dst = (w0 >> 6) & 15u;
        uint32_t ra = (w0 >> 10) & 15u, rb = (w0 >> 14) & 15u;
        uint32_t rc = (w0 >> 18) & 15u, imm = w0 >> 22;
        float a[4], b[4], c[4], v[4] = {0, 0, 0, 0};
        for (int k = 0; k < 4; k++) {
            a[k] = r[ra][(w1 >> (k * 2)) & 3u];
            b[k] = r[rb][(w1 >> (8 + k * 2)) & 3u];
            c[k] = r[rc][(w1 >> (16 + k * 2)) & 3u];
        }
        if (op >= 12u && op <= 19u) {
            webgl_program_transcendental(op, a, v);
        } else if (op == 27u) {
            float sum = 0.0f;
            for (uint32_t k = 0; k < imm; k++) sum += a[k] * b[k];
            v[0] = v[1] = v[2] = v[3] = sum;
        } else if (op == 28u) {
            memcpy(v, material->program_constants[imm], sizeof(v));
        } else if (op == 29u) {
            for (uint32_t row = 0; row < rb; row++)
                for (uint32_t k = 0; k < rb; k++)
                    v[row] += material->program_constants[imm + k][row] * a[k];
        } else {
            for (int k = 0; k < 4; k++) {
                float x = a[k], y = b[k], z = c[k], t;
                switch (op) {
                case 0u: t = x; break;
                case 1u: t = x + y; break;
                case 2u: t = x - y; break;
                case 3u: t = x * y; break;
                case 4u: t = x / y; break;
                case 5u: t = -x; break;
                case 6u: t = y < x ? y : x; break;
                case 7u: t = y > x ? y : x; break;
                case 8u: t = fabsf(x); break;
                case 9u: t = floorf(x); break;
                case 10u: t = ceilf(x); break;
                case 11u: t = x - floorf(x); break;
                case 20u: t = powf(x, y); break;
                case 21u: t = y >= x ? 1.0f : 0.0f; break;
                case 22u: t = x - y * floorf(x / y); break;
                case 23u: t = x > 0.0f ? 1.0f : x < 0.0f ? -1.0f : 0.0f; break;
                case 24u: t = x * (1.0f - z) + y * z; break;
                case 25u: t = x < y ? y : x; t = t > z ? z : t; break;
                case 26u:
                    t = (z - x) / (y - x);
                    t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
                    t = t * t * (3.0f - 2.0f * t);
                    break;
                case 30u: t = x != 0.0f ? y : z; break;
                case 31u: t = x < y ? 1.0f : 0.0f; break;
                case 32u: t = x <= y ? 1.0f : 0.0f; break;
                case 33u: t = x > y ? 1.0f : 0.0f; break;
                case 34u: t = x >= y ? 1.0f : 0.0f; break;
                case 35u: t = x == y ? 1.0f : 0.0f; break;
                case 36u: t = x != y ? 1.0f : 0.0f; break;
                default: t = x == 0.0f ? 1.0f : 0.0f; break;
                }
                v[k] = t;
            }
        }
        for (int k = 0; k < 4; k++)
            if ((w1 >> (24 + k)) & 1u) r[dst][k] = v[k];
    }
    memcpy(out, r[material->program_out], sizeof(float) * 4u);
    bool finite = true;
    for (int k = 0; k < 4; k++)
        if ((k < 3 ? material->program_outputs & 1u
                   : material->program_outputs & 2u) != 0u)
            finite = finite && isfinite(out[k]);
    return finite;
}

/* The per-draw program budget webgl.js enforces before it records a draw:
   vertices x instances x steps. A draw past it is dropped. */
static bool webgl_program_bounded(const WebglMaterial *material,
                                  int count, uint32_t instances)
{
    if ((material->flags & WEBGL_MATERIAL_PROGRAM) == 0u) return true;
    uint64_t work = (uint64_t) (count > 0 ? count : 0) * instances
        * material->program_steps;
    return work <= WEBGL_PROGRAM_STEP_LIMIT;
}

/* Multiplies color by the program's per-vertex factor for this vertex.
   *drawn is false when the factor is not finite. False is a read error. */
static bool webgl_program_color(const WebglMaterial *material,
                                uint32_t index, const float position[4],
                                const float texcoord[4], float color[4],
                                bool *drawn)
{
    static const float normal_fallback[4] = {0, 0, 1, 0};
    float r[16][4] = {{0}};
    memcpy(r[0], position, sizeof(r[0]));
    memcpy(r[1], texcoord, sizeof(r[1]));
    if (!webgl_attribute_from_view(&material->normal, index, r[2],
                                   normal_fallback)) return false;
    float factor[4];
    *drawn = webgl_program_run(material, r, factor);
    if (!*drawn) return true;
    if ((material->program_outputs & 1u) != 0u)
        for (int k = 0; k < 3; k++) color[k] *= factor[k];
    if ((material->program_outputs & 2u) != 0u) color[3] *= factor[3];
    return true;
}

static bool webgl_draw_vertex_index(const WebglDecodedDraw *draw,
                                    uint32_t sequence, uint32_t *vertex)
{
    if (draw == NULL || vertex == NULL) return false;
    if (!draw->indexed) {
        if (draw->first > UINT32_MAX - sequence) return false;
        *vertex = draw->first + sequence;
        return true;
    }
    size_t element = draw->index_type == WEBGL_UNSIGNED_BYTE ? 1u : 2u;
    if (sequence > (SIZE_MAX - draw->index_offset) / element) return false;
    size_t at = draw->index_offset + (size_t) sequence * element;
    if (at > draw->index_source->length
        || element > draw->index_source->length - at) return false;
    if (element == 1u) *vertex = draw->index_source->bytes[at];
    else {
        uint16_t value = 0;
        memcpy(&value, draw->index_source->bytes + at, sizeof(value));
        *vertex = value;
    }
    return true;
}

/* Project a clip-space vertex to the surface. A vertex outside the near or
   far plane, or beyond the 2^20-pixel guard band (which also bounds the
   raster's fixed-point coordinates), is left !geometry_valid. */
static void webgl_vertex_project(const WebglDecodedDraw *draw,
                                 int surface_height, WebglVertex *vertex)
{
    const float *clip = vertex->clip;
    vertex->geometry_valid = false;
    if (clip[3] < 0.000001f || clip[2] < -clip[3] || clip[2] > clip[3])
        return;
    float ndc_x = clip[0] / clip[3];
    float ndc_y = clip[1] / clip[3];
    float ndc_z = clip[2] / clip[3];
    vertex->x = (float) draw->viewport_x
        + (ndc_x + 1.0f) * 0.5f * (float) draw->viewport_width;
    vertex->y = (float) surface_height
        - ((float) draw->viewport_y
           + (ndc_y + 1.0f) * 0.5f * (float) draw->viewport_height);
    vertex->z = (ndc_z + 1.0f) * 0.5f;
    vertex->inverse_w = 1.0f / clip[3];
    vertex->geometry_valid = isfinite(vertex->inverse_w)
        && vertex->x >= -1048576.0f && vertex->x <= 1048576.0f
        && vertex->y >= -1048576.0f && vertex->y <= 1048576.0f
        && vertex->z >= -1048576.0f && vertex->z <= 1048576.0f;
}

/* The material point transform: the clip matrix's rows and the
   model-view row giving eye-space z (identity's z row when the record has
   no split model-view). On the PSP, webgl_point_transform_begin parks the
   rows in VFPU registers for the whole draw (clip rows in C000..C030, the
   eye row in C100; C200, C300 and C310 are per-point scratch) and each
   vertex then costs four vdot.q and a vdot.t. Elsewhere the same rows are
   applied in C, in the order webgl_decode_vertex's own loop sums them, so
   the host lab draws the same points. Only unlit point draws use it:
   lighting needs the full eye position. */
typedef struct {
    float rows[5][4] __attribute__((aligned(16)));
#if defined(_MIPS_ARCH_ALLEGREX)
    float saved[8][4] __attribute__((aligned(16)));
    uint32_t prefix[3];
#endif
} WebglPointTransform;

static void webgl_point_transform_begin(const WebglDecodedDraw *draw,
                                        WebglPointTransform *transform)
{
    for (int row = 0; row < 4; row++)
        for (int column = 0; column < 4; column++)
            transform->rows[row][column] = draw->matrix[column * 4 + row];
    const WebglMaterial *material = draw->material;
    bool split = material != NULL
        && (material->flags & WEBGL_MATERIAL_SPLIT) != 0u;
    for (int column = 0; column < 4; column++)
        transform->rows[4][column] = split
            ? material->model_view[column * 4 + 2]
            : column == 2 ? 1.0f : 0.0f;
#if defined(_MIPS_ARCH_ALLEGREX)
    /* Other VFPU users on this thread save and restore what they borrow;
       so does this, and it clears any pending prefix before the dots. */
    __asm__ volatile (
        "sv.q C000,0(%3)\n" "sv.q C010,16(%3)\n" "sv.q C020,32(%3)\n"
        "sv.q C030,48(%3)\n" "sv.q C100,64(%3)\n" "sv.q C200,80(%3)\n"
        "sv.q C300,96(%3)\n" "sv.q C310,112(%3)\n"
        "mfvc %0,$128\n" "mfvc %1,$129\n" "mfvc %2,$130\n"
        "mtvc %5,$128\n" "mtvc %5,$129\n" "mtvc $0,$130\n"
        "lv.q C000,0(%4)\n" "lv.q C010,16(%4)\n" "lv.q C020,32(%4)\n"
        "lv.q C030,48(%4)\n" "lv.q C100,64(%4)\n"
        : "=&r" (transform->prefix[0]), "=&r" (transform->prefix[1]),
          "=&r" (transform->prefix[2])
        : "r" (transform->saved), "r" (transform->rows),
          "r" (UINT32_C(0xe4)) : "memory");
#endif
}

static void webgl_point_transform_end(WebglPointTransform *transform)
{
#if defined(_MIPS_ARCH_ALLEGREX)
    __asm__ volatile (
        "lv.q C000,0(%3)\n" "lv.q C010,16(%3)\n" "lv.q C020,32(%3)\n"
        "lv.q C030,48(%3)\n" "lv.q C100,64(%3)\n" "lv.q C200,80(%3)\n"
        "lv.q C300,96(%3)\n" "lv.q C310,112(%3)\n"
        "mtvc %0,$128\n" "mtvc %1,$129\n" "mtvc %2,$130\n"
        : : "r" (transform->prefix[0]), "r" (transform->prefix[1]),
            "r" (transform->prefix[2]), "r" (transform->saved)
        : "memory");
#else
    (void) transform;
#endif
}

/* clip = rows[0..3] . position and *eye_z = rows[4] . (x, y, z, 1), as
   webgl_decode_vertex computes them (the authored w, within 1e-6 of one,
   enters the clip product only). */
static void webgl_point_transform_apply(const WebglPointTransform *transform,
                                        const float position[4],
                                        float clip[4], float *eye_z)
{
#if defined(_MIPS_ARCH_ALLEGREX)
    float in[4] __attribute__((aligned(16))) = {
        position[0], position[1], position[2], position[3]
    };
    float out[8] __attribute__((aligned(16)));
    (void) transform;
    __asm__ volatile (
        "lv.q C200,0(%1)\n"
        "vdot.q S300,C000,C200\n" "vdot.q S301,C010,C200\n"
        "vdot.q S302,C020,C200\n" "vdot.q S303,C030,C200\n"
        "vdot.t S310,C100,C200\n" "vadd.s S310,S310,S103\n"
        "sv.q C300,0(%0)\n" "sv.s S310,16(%0)\n"
        : : "r" (out), "r" (in) : "memory");
    memcpy(clip, out, sizeof(float) * 4u);
    *eye_z = out[4];
#else
    for (int row = 0; row < 4; row++) {
        float value = 0.0f;
        for (int column = 0; column < 4; column++)
            value += transform->rows[row][column] * position[column];
        clip[row] = value;
    }
    const float *eye = transform->rows[4];
    *eye_z = eye[0] * position[0] + eye[1] * position[1]
        + eye[2] * position[2] + eye[3];
#endif
}

static bool webgl_decode_vertex(const WebglDecodedDraw *draw,
                                uint32_t sequence,
                                int surface_height,
                                const WebglPointTransform *transform,
                                WebglVertex *output)
{
    uint32_t index = 0;
    float position[4], color[4], texcoord[4];
    static const float position_fallback[4] = {0, 0, 0, 1};
    static const float color_fallback[4] = {1, 1, 1, 1};
    static const float texcoord_fallback[4] = {0, 0, 0, 1};
    if (output == NULL) return false;
    *output = (WebglVertex) {0};
    if (!webgl_draw_vertex_index(draw, sequence, &index)
        || !webgl_attribute_from_view(
            &draw->position, index, position, position_fallback)
        || !webgl_attribute_from_view(
            &draw->color, index, color, color_fallback)
        || !webgl_attribute_from_view(
            &draw->texcoord, index, texcoord, texcoord_fallback)) return false;
    for (int component = 0; component < 4; component++) {
        if (!isfinite(position[component]) || !isfinite(color[component])
            || !isfinite(texcoord[component])) return true;
    }
    /* The GE vertex format carries xyz and an implicit object-space w of 1.
       Keep host and PSP behavior identical by refusing the uncommon authored
       non-unit position w; perspective generated by matrices remains fully
       supported. */
    if (fabsf(position[3] - 1.0f) > 0.000001f) return true;
    if (draw->material != NULL
        && (draw->material->flags & WEBGL_MATERIAL_PROGRAM) != 0u) {
        bool drawn = true;
        if (!webgl_program_color(draw->material, index, position, texcoord,
                                 color, &drawn)) return false;
        if (!drawn) return true;
    }
    float transformed[4] = {0, 0, 0, 0};
    float transformed_eye_z = 0.0f;
    if (transform != NULL) {
        webgl_point_transform_apply(transform, position, transformed,
                                    &transformed_eye_z);
    } else {
        for (int row = 0; row < 4; row++) {
            for (int column = 0; column < 4; column++) {
                transformed[row] += draw->matrix[(size_t) column * 4u
                                                  + (size_t) row]
                                    * position[column];
            }
        }
    }
    for (int component = 0; component < 4; component++)
        if (!isfinite(transformed[component])) return true;
    memcpy(output->clip, transformed, sizeof(output->clip));
    output->u = texcoord[0]; output->v = texcoord[1];
    output->red = webgl_color_byte(color[0] * draw->uniform[0]);
    output->green = webgl_color_byte(color[1] * draw->uniform[1]);
    output->blue = webgl_color_byte(color[2] * draw->uniform[2]);
    output->alpha = webgl_color_byte(color[3] * draw->uniform[3]);
    output->fog = 1.0f;
    output->point_size = 1.0f;
    const WebglMaterial *material = draw->material;
    if (material != NULL) {
        float eye[3] = {position[0], position[1], position[2]};
        if (transform != NULL
            && (material->flags & WEBGL_MATERIAL_LIGHTING) == 0u) {
            eye[2] = transformed_eye_z;
        } else if ((material->flags & WEBGL_MATERIAL_SPLIT) != 0u) {
            for (int row = 0; row < 3; row++)
                eye[row] = material->model_view[row]
                    * position[0] + material->model_view[4 + row] * position[1]
                    + material->model_view[8 + row] * position[2]
                    + material->model_view[12 + row];
        }
        if ((material->flags & WEBGL_MATERIAL_LIGHTING) != 0u) {
            float normal[4];
            static const float normal_fallback[4] = {0, 0, 1, 0};
            if (!webgl_attribute_from_view(&material->normal, index, normal,
                                           normal_fallback)) return false;
            float base[4] = {
                output->red / 255.0f, output->green / 255.0f,
                output->blue / 255.0f, output->alpha / 255.0f
            }, lit[3], specular[3];
            webgl_material_light(material, eye, normal, base, lit, specular);
            output->red = webgl_color_byte(lit[0]);
            output->green = webgl_color_byte(lit[1]);
            output->blue = webgl_color_byte(lit[2]);
            for (int k = 0; k < 3; k++)
                output->specular[k] = webgl_color_byte(specular[k]);
        }
        if ((material->flags & WEBGL_MATERIAL_TEXTURE_TRANSFORM) != 0u) {
            const float *t = material->texture_transform;
            output->u = t[0] * texcoord[0] + t[1] * texcoord[1] + t[2];
            output->v = t[3] * texcoord[0] + t[4] * texcoord[1] + t[5];
        }
        float depth = -eye[2];
        if ((material->flags & WEBGL_MATERIAL_FOG) != 0u) {
            float range = material->fog_far - material->fog_near;
            output->fog = fabsf(range) < 0.000001f ? (depth < material->fog_far)
                : webgl_clamp_unit((material->fog_far - depth) / range);
        }
        if ((material->flags & WEBGL_MATERIAL_POINT_SIZE) != 0u) {
            float size = material->point_size;
            if (material->point_scale != 0.0f)
                size += depth > 0.000001f ? material->point_scale / depth
                                          : WEBGL_POINT_SIZE_LIMIT;
            output->point_size = size < 1.0f ? 1.0f
                : size > WEBGL_POINT_SIZE_LIMIT ? WEBGL_POINT_SIZE_LIMIT : size;
        }
    }
    output->clip_valid = true;
    webgl_vertex_project(draw, surface_height, output);
    return true;
}

static bool webgl_software_blend_factor_valid(int factor, bool source)
{
    return webgl_blend_factor_valid(factor, source)
        || factor == WEBGL_DST_ALPHA || factor == WEBGL_ONE_MINUS_DST_ALPHA
        || (source && factor == WEBGL_SRC_ALPHA_SATURATE);
}

static bool webgl_blend_factors(const uint8_t *command, bool blend,
                                int *source, int *destination)
{
    if (source == NULL || destination == NULL) return false;
    *source = WEBGL_ONE;
    *destination = WEBGL_ZERO;
    if (!blend) return true;
    if (!webgl_integer_in_range(webgl_wire_i32(command, 31u), 0, INT_MAX,
                              source)
        || !webgl_integer_in_range(webgl_wire_i32(command, 32u), 0, INT_MAX,
                                 destination)) return false;
    return webgl_blend_factor_valid(*source, true)
        && webgl_blend_factor_valid(*destination, false);
}

/* The weight of one colour channel. SOURCE and DESTINATION are that
   channel of the fragment and the drawing buffer, in [0, 1]. */
static float webgl_blend_weight(int factor, size_t channel,
                                float source_alpha, float source,
                                float destination_alpha, float destination)
{
    switch (factor) {
    case WEBGL_ZERO: return 0.0f;
    case WEBGL_ONE: return 1.0f;
    case WEBGL_SRC_ALPHA: return source_alpha;
    case WEBGL_ONE_MINUS_SRC_ALPHA: return 1.0f - source_alpha;
    case WEBGL_DST_ALPHA: return destination_alpha;
    case WEBGL_ONE_MINUS_DST_ALPHA: return 1.0f - destination_alpha;
    case WEBGL_SRC_ALPHA_SATURATE: return fminf(source_alpha, 1.0f - destination_alpha);
    case WEBGL_SRC_COLOR: return source;
    case WEBGL_ONE_MINUS_SRC_COLOR: return 1.0f - source;
    case WEBGL_DST_COLOR: return destination;
    case WEBGL_ONE_MINUS_DST_COLOR: return 1.0f - destination;
    default:
        return (float) (((unsigned) factor >> (8u * channel)) & 0xffu)
            / 255.0f;
    }
}

/* BLEND is the command's blend word: WEBGL_BLEND_OFF, or the equation
   (FUNC_ADD, FUNC_SUBTRACT or FUNC_REVERSE_SUBTRACT with the factors, or
   EXT_blend_minmax's MIN/MAX, which take no factors, per channel, as the
   GE's GU_MIN/GU_MAX). A subtraction clamps at zero, as a unorm buffer
   does after the equation. */
static void webgl_pixel(uint8_t *surface, int width, int height, int x, int y,
                        float red, float green, float blue, float alpha,
                        int blend, int source_factor,
                        int destination_factor, unsigned color_mask, bool opaque)
{
    if (color_mask == 0u || x < 0 || y < 0 || x >= width || y >= height)
        return;
    size_t at = ((size_t) y * (size_t) width + (size_t) x) * 4u;
    float source_alpha = webgl_clamp_unsigned(alpha / 255.0f, 1.0f);
    if (blend == WEBGL_BLEND_MIN || blend == WEBGL_BLEND_MAX) {
        const float source[3] = {red, green, blue};
        for (size_t channel = 0; channel < 3u; channel++) {
            /* The fragment's colour as an unblended draw writes it. */
            if ((color_mask & (1u << channel)) == 0u) continue;
            uint8_t value = webgl_channel_byte(source[channel]);
            uint8_t retained = surface[at + channel];
            surface[at + channel] = blend == WEBGL_BLEND_MIN
                ? (value < retained ? value : retained)
                : (value > retained ? value : retained);
        }
    } else if (blend != WEBGL_BLEND_OFF) {
        /* The source and destination signs of the equation. */
        float source_sign = blend == WEBGL_BLEND_REVERSE_SUBTRACT
            ? -1.0f : 1.0f;
        float destination_sign = blend == WEBGL_BLEND_SUBTRACT
            ? -1.0f : 1.0f;
        const float source[3] = {red, green, blue};
        float destination_alpha = opaque ? 1.0f : surface[at + 3u] / 255.0f;
        for (size_t channel = 0; channel < 3u; channel++) {
            float value = webgl_clamp_unsigned(source[channel], 255.0f);
            if ((color_mask & (1u << channel)) == 0u) continue;
            float retained = (float) surface[at + channel];
            float source_weight = webgl_blend_weight(
                source_factor, channel, source_alpha, value / 255.0f,
                destination_alpha, retained / 255.0f);
            float destination_weight = webgl_blend_weight(
                destination_factor, channel, source_alpha, value / 255.0f,
                destination_alpha, retained / 255.0f);
            surface[at + channel] = webgl_channel_byte(
                source_sign * source[channel] * source_weight
                    + destination_sign * retained * destination_weight
                    + 0.5f);
        }
    } else {
        if (color_mask & 1u) surface[at] = webgl_channel_byte(red);
        if (color_mask & 2u) surface[at + 1u] = webgl_channel_byte(green);
        if (color_mask & 4u) surface[at + 2u] = webgl_channel_byte(blue);
    }
    if (opaque) surface[at + 3u] = 255u;
}

typedef struct {
    bool enabled;
    int64_t left;
    int64_t top;
    int64_t right;
    int64_t bottom;
} WebglScissorBounds;

typedef struct {
    WebglScissorBounds scissor;
    int source_factor;
    int destination_factor;
    int depth_function;
    int cull_face;
    int front_face;
    int blend;
    int alpha_blend;
    int alpha_source;
    int alpha_destination;
    bool depth;
    bool cull;
    bool depth_write;
    bool transparent;
    bool premultiplied_over;
    unsigned color_mask;
    uint8_t *stencil;
    uint32_t stencil_face[2];
    uint32_t stencil_masks[2];
    const WebglMaterial *material;
} WebglRasterState;

static void webgl_raster_pixel(uint8_t *surface, int width, int height,
                               int x, int y, float red, float green, float blue,
                               float alpha, const WebglRasterState *state)
{
    webgl_pixel(surface, width, height, x, y, red, green, blue, alpha,
                state->blend, state->source_factor, state->destination_factor,
                state->color_mask & 7u, !state->transparent);
    if (!state->transparent || (state->color_mask & 8u) == 0u
        || x < 0 || y < 0 || x >= width || y >= height) return;
    uint8_t *a = surface + ((size_t) y * (size_t) width + (size_t) x) * 4u + 3u;
    float s = webgl_clamp_unsigned(alpha, 255.0f), d = *a;
    int equation = state->alpha_blend;
    if (equation == WEBGL_BLEND_OFF) *a = webgl_channel_byte(s);
    else if (equation == WEBGL_BLEND_MIN || equation == WEBGL_BLEND_MAX)
        *a = webgl_channel_byte(equation == WEBGL_BLEND_MIN ? fminf(s, d) : fmaxf(s, d));
    else {
        float src = webgl_blend_weight(state->alpha_source, 0, s / 255.0f,
                                       s / 255.0f, d / 255.0f, d / 255.0f);
        float dst = webgl_blend_weight(state->alpha_destination, 0, s / 255.0f,
                                       s / 255.0f, d / 255.0f, d / 255.0f);
        *a = webgl_channel_byte((equation == WEBGL_BLEND_REVERSE_SUBTRACT ? -s : s) * src
                      + (equation == WEBGL_BLEND_SUBTRACT ? -d : d) * dst + 0.5f);
    }
}

/* Resolve a partially covered edge sample without allocating a multisample
   framebuffer.  Coverage is distinct from authored alpha: when blending is
   disabled it still blends the covered fraction over the retained pixel,
   which is the resolve step a multisample buffer would have performed. */
static void webgl_pixel_coverage(
    uint8_t *surface, int width, int height, int x, int y,
    float red, float green, float blue, float alpha,
    const WebglRasterState *state, float coverage)
{
    if (coverage >= 0.999f) {
        /* Triangle coordinates were already clipped. A full-mask source-
           over draw uses the same factors for every channel. */
        if (state->premultiplied_over) {
            uint8_t *pixel = surface + ((size_t)y * (size_t)width + (size_t)x) * 4u;
            float keep = 1.0f - webgl_clamp_unsigned(alpha / 255.0f, 1.0f);
            pixel[0] = webgl_channel_byte(red + pixel[0] * keep + 0.5f);
            pixel[1] = webgl_channel_byte(green + pixel[1] * keep + 0.5f);
            pixel[2] = webgl_channel_byte(blue + pixel[2] * keep + 0.5f);
            pixel[3] = state->transparent ? webgl_channel_byte(
                webgl_clamp_unsigned(alpha, 255.0f) + pixel[3] * keep + 0.5f) : 255u;
            return;
        }
        webgl_raster_pixel(surface, width, height, x, y,
                           red, green, blue, alpha, state);
        return;
    }
    /* MIN/MAX, subtract and colour-factor draws keep only the pixels they
       own (webgl_blend_has_fringe), and the GE draws no fringe for them. */
    if (coverage <= 0.0f
        || !webgl_blend_has_fringe(state->blend, state->source_factor,
                                   state->destination_factor)) return;
    if (!state->blend) {
        webgl_pixel(surface, width, height, x, y,
                    red, green, blue, coverage * 255.0f, true,
                    WEBGL_SRC_ALPHA, WEBGL_ONE_MINUS_SRC_ALPHA,
                    state->color_mask, true);
        return;
    }
    if (state->source_factor == WEBGL_ONE) {
        red *= coverage;
        green *= coverage;
        blue *= coverage;
    }
    webgl_pixel(surface, width, height, x, y,
                red, green, blue, alpha * coverage, true,
                state->source_factor, state->destination_factor,
                state->color_mask, true);
}

static bool webgl_scissor_decode(const uint8_t *command, int surface_height,
                                 WebglScissorBounds *bounds)
{
    int enabled = 0;
    if (bounds == NULL
        || !webgl_integer_in_range(
            webgl_wire_i32(command, 39u), 0, 1, &enabled))
        return false;
    *bounds = (WebglScissorBounds) {
        .enabled = enabled != 0,
        .left = INT64_MIN,
        .top = INT64_MIN,
        .right = INT64_MAX,
        .bottom = INT64_MAX
    };
    if (!enabled) return true;
    int left = 0, bottom = 0, width = 0, height = 0;
    if (!webgl_integer_in_range(webgl_wire_i32(command, 40u), INT_MIN,
                              INT_MAX, &left)
        || !webgl_integer_in_range(webgl_wire_i32(command, 41u), INT_MIN,
                                 INT_MAX, &bottom)
        || !webgl_integer_in_range(webgl_wire_i32(command, 42u), 0,
                                 INT_MAX, &width)
        || !webgl_integer_in_range(webgl_wire_i32(command, 43u), 0,
                                 INT_MAX, &height)) return false;
    bounds->left = left;
    bounds->top = (int64_t) surface_height - bottom - height;
    bounds->right = (int64_t) left + width;
    bounds->bottom = bounds->top + height;
    return true;
}

static bool webgl_scissor_contains(const WebglScissorBounds *bounds,
                                   int x, int y)
{
    return bounds != NULL
        && (!bounds->enabled
            || ((int64_t) x >= bounds->left && (int64_t) x < bounds->right
                && (int64_t) y >= bounds->top
                && (int64_t) y < bounds->bottom));
}

static bool webgl_raster_state_decode(const uint8_t *command,
                                      int surface_height,
                                      WebglRasterState *state, bool transparent)
{
    if (state == NULL) return false;
    int blend = 0, depth = 0, cull = 0;
    *state = (WebglRasterState) {0};
    if (!webgl_scissor_decode(command, surface_height, &state->scissor)
        || !webgl_integer_in_range(webgl_wire_i32(command, 27u),
                                   WEBGL_BLEND_OFF,
                                   WEBGL_BLEND_REVERSE_SUBTRACT, &blend)
        || !webgl_integer_in_range(webgl_wire_i32(command, 28u), 0, 1,
                                   &depth)
        || !webgl_integer_in_range(webgl_wire_i32(command, 29u), 0, 1,
                                   &cull)
        || (!transparent && !webgl_blend_factors(command, blend != 0,
                                &state->source_factor,
                                &state->destination_factor))) return false;
    state->transparent = transparent;
    if (transparent && blend != 0) {
        state->source_factor = webgl_wire_i32(command, 31u);
        state->destination_factor = webgl_wire_i32(command, 32u);
        if (!webgl_software_blend_factor_valid(state->source_factor, true)
            || !webgl_software_blend_factor_valid(state->destination_factor, false))
            return false;
    }
    state->blend = blend;
    state->depth = depth != 0;
    state->cull = cull != 0;
    if (state->depth
        && !webgl_integer_in_range(webgl_wire_i32(command, 30u),
                                   0x0200, 0x0207,
                                   &state->depth_function)) return false;
    if (state->cull
        && (!webgl_integer_in_range(webgl_wire_i32(command, 33u),
                                    0, INT_MAX, &state->cull_face)
            || !webgl_integer_in_range(webgl_wire_i32(command, 34u),
                                       0, INT_MAX,
                                       &state->front_face))) return false;
    return true;
}

#define WEBGL_NEAREST 0x2600
#define WEBGL_TEXEL_ONE 65536

static inline unsigned webgl_texel_channel(const uint8_t *pixel,
                                            unsigned channel, bool premultiply)
{
    unsigned value = pixel[channel];
    return premultiply && channel != 3u
        ? tilefinch_div255_u16(value * pixel[3] + 127u) : value;
}

static inline int webgl_texel_address(int index, int size, bool repeat)
{
    if (index < 0) return repeat ? size - 1 : 0;
    if (index >= size) return repeat ? 0 : size - 1;
    return index;
}

/* Coordinates in Q16 texels, shared by the scalar and affine span paths.
   The fractional weights have eight bits and are rounded once after both
   axes. For a borrowed premultiplied bitmap, premultiply each tap, not
   the interpolated result (which would fringe across transparent edges). */
static void webgl_sample_linear(const WebglTexture *texture,
                                 const uint8_t *bytes, int u, int v,
                                 uint8_t output[4])
{
    u -= WEBGL_TEXEL_ONE / 2;
    v -= WEBGL_TEXEL_ONE / 2;
    int x = u < 0 ? -1 : u / WEBGL_TEXEL_ONE;
    int y = v < 0 ? -1 : v / WEBGL_TEXEL_ONE;
    unsigned wx = (unsigned)(u - x * WEBGL_TEXEL_ONE + 128) >> 8;
    unsigned wy = (unsigned)(v - y * WEBGL_TEXEL_ONE + 128) >> 8;
    int x1 = webgl_texel_address(x + 1, texture->width, texture->repeat_s);
    int y1 = webgl_texel_address(y + 1, texture->height, texture->repeat_t);
    x = webgl_texel_address(x, texture->width, texture->repeat_s);
    y = webgl_texel_address(y, texture->height, texture->repeat_t);
    size_t stride = (size_t)texture->width * 4u;
    const uint8_t *row = bytes + (size_t)y * stride;
    const uint8_t *next = bytes + (size_t)y1 * stride;
    const uint8_t *a = row + (size_t)x * 4u, *b = row + (size_t)x1 * 4u;
    const uint8_t *c = next + (size_t)x * 4u, *d = next + (size_t)x1 * 4u;
    bool premultiply = texture->premultiply_on_sample;
    for (unsigned k = 0u; k < 4u; k++) {
        unsigned top = webgl_texel_channel(a, k, premultiply) * (256u - wx)
            + webgl_texel_channel(b, k, premultiply) * wx;
        unsigned bottom = webgl_texel_channel(c, k, premultiply) * (256u - wx)
            + webgl_texel_channel(d, k, premultiply) * wx;
        output[k] = (uint8_t)((top * (256u - wy) + bottom * wy + 32768u) >> 16);
    }
}

static void webgl_sample_texture(const WebglTexture *texture,
                                 const WebglSource *sources,
                                 float u, float v, bool linear, uint8_t output[4])
{
    if (texture == NULL) {
        memset(output, 255, 4u);
        return;
    }
    if (texture->repeat_s) u -= floorf(u);
    if (texture->repeat_t) v -= floorf(v);
    u = webgl_clamp_unsigned(u, 1.0f);
    v = webgl_clamp_unsigned(v, 1.0f);
    /* Row 0 of the uploaded data is v = 0, as in WebGL (UNPACK_FLIP_Y is
       applied at upload). Sampling (1 - v) drew every texture upside down;
       Chromium and the PSP GE path both sample v directly. */
    /* Both coordinates are now nonnegative, so truncation is floor. */
    int x = (int) (u * (float) texture->width);
    int y = (int) (v * (float) texture->height);
    if (linear) {
        webgl_sample_linear(texture, sources[texture->source].bytes,
            (int)(u * (float)(texture->width * WEBGL_TEXEL_ONE) + 0.5f),
            (int)(v * (float)(texture->height * WEBGL_TEXEL_ONE) + 0.5f),
            output);
        return;
    }
    if (x >= texture->width) x = texture->width - 1;
    if (y >= texture->height) y = texture->height - 1;
    size_t at = ((size_t) y * (size_t) texture->width + (size_t) x) * 4u;
    const uint8_t *pixel = sources[texture->source].bytes + at;
    for (unsigned c = 0; c < 4u; c++) output[c] = pixel[c];
    if (texture->premultiply_on_sample && output[3] != 255u)
        for (unsigned c = 0; c < 3u; c++)
            output[c] = (uint8_t)((output[c] * output[3] + 127u) / 255u);
}

static bool webgl_depth_test_write(uint16_t *depth, int width, int height,
                                   int x, int y, float value, bool write,
                                   const WebglRasterState *state);

static bool webgl_stencil_compare(unsigned func, unsigned reference,
                                   unsigned retained)
{
    switch (func) {
        case 0: return false;
        case 1: return reference < retained;
        case 2: return reference == retained;
        case 3: return reference <= retained;
        case 4: return reference > retained;
        case 5: return reference != retained;
        case 6: return reference >= retained;
        default: return true;
    }
}

/* Pick the face before winding normalization. Lines and points always use
   the front state. Neither a stencil fail nor a depth fail writes color. */
static bool webgl_fragment_test(uint16_t *depth, int width, int height,
    int x, int y, float z, bool write, bool front, const WebglRasterState *state)
{
    if (state->stencil == NULL)
        return webgl_depth_test_write(
            depth, width, height, x, y, z, write && state->depth_write, state);
    if (x < 0 || y < 0 || x >= width || y >= height) return false;
    size_t at = (size_t) y * (size_t) width + (size_t) x;
    unsigned face = front ? 0u : 1u;
    unsigned packed = state->stencil_face[face];
    unsigned masks = state->stencil_masks[face];
    unsigned ref = masks & 255u, compare = (masks >> 8) & 255u;
    unsigned write_mask = masks >> 16;
    unsigned old = state->stencil[at];
    bool passes_stencil = webgl_stencil_compare(
        packed & 7u, ref & compare, old & compare);
    bool passes_depth = passes_stencil && webgl_depth_test_write(
        depth, width, height, x, y, z, write && state->depth_write, state);
    if (write && write_mask != 0u) {
        unsigned shift = !passes_stencil ? 3u : passes_depth ? 9u : 6u;
        unsigned value = old;
        switch ((packed >> shift) & 7u) {
            case 1: value = 0; break;
            case 2: value = ref; break;
            case 3: if (old < 255u) value++; break;
            case 4: if (old > 0u) value--; break;
            case 5: value = ~old; break;
            case 6: value++; break;
            case 7: value--; break;
            default: break;
        }
        state->stencil[at] = (uint8_t)
            ((old & ~write_mask) | (value & write_mask));
    }
    return passes_depth;
}

/* Triangle setup is in 1/16-pixel fixed point with exact integer edge
   functions and the top-left fill rule. Triangles that share an edge share
   its two vertices, so they snap to the same integers and evaluate exactly
   opposite edge values: every pixel centre on or near the edge belongs to
   exactly one of them. (Float barycentrics with an inclusion epsilon hit
   such pixels twice, and the old per-sample coverage blend let the clear
   colour through along every shared edge.) */
#define WEBGL_SUBPIXEL 16
#define WEBGL_SUBPIXEL_HALF 8

typedef struct {
    int64_t row;       /* value at the current row's first pixel centre */
    int64_t step_x;    /* change per pixel to the right */
    int64_t step_y;    /* change per row down */
    int64_t bias;      /* 0 on a top or left edge, -1 otherwise */
    int64_t sample[4]; /* pixel centre to each antialiasing sample */
} WebglEdge;

static void webgl_edge_setup(WebglEdge *edge, int64_t x0, int64_t y0,
                             int64_t x1, int64_t y1, int64_t px, int64_t py)
{
    /* The samples of the old 2x2 pattern, a quarter pixel from the centre. */
    static const int64_t offsets[4][2] = {{-4, -4}, {4, -4}, {-4, 4}, {4, 4}};
    int64_t dx = x1 - x0, dy = y1 - y0;
    edge->row = dx * (py - y0) - dy * (px - x0);
    edge->step_x = -dy * WEBGL_SUBPIXEL;
    edge->step_y = dx * WEBGL_SUBPIXEL;
    /* Inside is where the value grows, along (-dy, dx); y points down. */
    edge->bias = dy < 0 || (dy == 0 && dx > 0) ? 0 : -1;
    for (size_t sample = 0; sample < 4u; sample++)
        edge->sample[sample] =
            offsets[sample][1] * dx - offsets[sample][0] * dy;
}

static int64_t webgl_floor_div(int64_t value, int64_t divisor)
{
    int64_t quotient = value / divisor;
    return quotient - (value % divisor != 0 && value < 0 ? 1 : 0);
}

static bool webgl_unit_white(const WebglVertex *vertex)
{
    return vertex->inverse_w == 1.0f && vertex->red == 255.0f
        && vertex->green == 255.0f && vertex->blue == 255.0f
        && vertex->alpha == 255.0f;
}

typedef struct {
    float du_dx, dv_dx, dq_dx;
    float du_dy, dv_dy, dq_dy;
} WebglTextureGradient;

static bool webgl_texture_linear(const WebglTexture *texture,
    const WebglTextureGradient *g, float u, float v, float q)
{
    /* Norm of the larger texel-space derivative, compared to one texel.
       For perspective divide the homogeneous derivative by q after
       subtracting the change in reciprocal W (quotient rule). */
    float ux = (g->du_dx - u * g->dq_dx) * (float) texture->width;
    float vx = (g->dv_dx - v * g->dq_dx) * (float) texture->height;
    float uy = (g->du_dy - u * g->dq_dy) * (float) texture->width;
    float vy = (g->dv_dy - v * g->dq_dy) * (float) texture->height;
    bool minify = ux * ux + vx * vx > q * q || uy * uy + vy * vy > q * q;
    return (minify ? texture->minimum_filter : texture->magnification_filter)
        != WEBGL_NEAREST;
}

#include "webgl_affine_span.inc"

static bool webgl_raster_triangle(uint8_t *surface, int width, int height,
                                  uint16_t *depth,
                                  const WebglVertex *a,
                                  const WebglVertex *b,
                                  const WebglVertex *c,
                                  const WebglRasterState *state,
                                  const WebglTexture *texture,
                                  const WebglSource *sources,
                                  bool antialias, size_t *work)
{
    if (!a->geometry_valid || !b->geometry_valid || !c->geometry_valid)
        return true;
    /* The guard band keeps |coordinate| <= 2^20 pixels, so snapped values
       fit 2^24 and every edge product fits comfortably in 64 bits. */
    int64_t ax = (int64_t) lrintf(a->x * (float) WEBGL_SUBPIXEL);
    int64_t ay = (int64_t) lrintf(a->y * (float) WEBGL_SUBPIXEL);
    int64_t bx = (int64_t) lrintf(b->x * (float) WEBGL_SUBPIXEL);
    int64_t by = (int64_t) lrintf(b->y * (float) WEBGL_SUBPIXEL);
    int64_t cx = (int64_t) lrintf(c->x * (float) WEBGL_SUBPIXEL);
    int64_t cy = (int64_t) lrintf(c->y * (float) WEBGL_SUBPIXEL);
    int64_t area = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
    if (area == 0) return true;
    bool front = state->front_face == 0x0901 ? area < 0 : area > 0;
    if (state->cull && (state->cull_face == 0x0408
        || (state->cull_face == 0x0405 && !front)
        || (state->cull_face == 0x0404 && front))) return true;
    if (area < 0) {
        const WebglVertex *swap = b; b = c; c = swap;
        int64_t swap_x = bx, swap_y = by;
        bx = cx; by = cy; cx = swap_x; cy = swap_y;
        area = -area;
    }
    /* Pixels whose centre or any antialiasing sample (a quarter pixel
       either side) can lie inside, clipped to the surface and scissor. */
    int64_t min_x = ax < bx ? (ax < cx ? ax : cx) : (bx < cx ? bx : cx);
    int64_t max_x = ax > bx ? (ax > cx ? ax : cx) : (bx > cx ? bx : cx);
    int64_t min_y = ay < by ? (ay < cy ? ay : cy) : (by < cy ? by : cy);
    int64_t max_y = ay > by ? (ay > cy ? ay : cy) : (by > cy ? by : cy);
    int64_t left = webgl_floor_div(min_x - 12 + WEBGL_SUBPIXEL - 1,
                                   WEBGL_SUBPIXEL);
    int64_t right = webgl_floor_div(max_x - 4, WEBGL_SUBPIXEL) + 1;
    int64_t top = webgl_floor_div(min_y - 12 + WEBGL_SUBPIXEL - 1,
                                  WEBGL_SUBPIXEL);
    int64_t bottom = webgl_floor_div(max_y - 4, WEBGL_SUBPIXEL) + 1;
    if (left < 0) left = 0;
    if (top < 0) top = 0;
    if (right > width) right = width;
    if (bottom > height) bottom = height;
    if (left < state->scissor.left) left = state->scissor.left;
    if (top < state->scissor.top) top = state->scissor.top;
    if (right > state->scissor.right) right = state->scissor.right;
    if (bottom > state->scissor.bottom) bottom = state->scissor.bottom;
    if (right <= left || bottom <= top) return true;
    size_t pixels = (size_t) (right - left) * (size_t) (bottom - top);
    /* Exhausting a page-controlled raster budget drops this primitive. It is
       bounded degradation, not corruption of the JS/native command stream. */
    size_t work_per_pixel = antialias ? 4u : 1u;
    if (pixels > (WEBGL_RASTER_WORK_LIMIT - *work) / work_per_pixel)
        return true;
    *work += pixels * work_per_pixel;
    int64_t origin_x = left * WEBGL_SUBPIXEL + WEBGL_SUBPIXEL_HALF;
    int64_t origin_y = top * WEBGL_SUBPIXEL + WEBGL_SUBPIXEL_HALF;
    WebglEdge edges[3];
    webgl_edge_setup(&edges[0], bx, by, cx, cy, origin_x, origin_y);
    webgl_edge_setup(&edges[1], cx, cy, ax, ay, origin_x, origin_y);
    webgl_edge_setup(&edges[2], ax, ay, bx, by, origin_x, origin_y);
    bool narrow_area = area <= INT32_MAX;
    float inverse_area = 1.0f / (narrow_area ? (float) (int32_t) area : (float) area);
    bool white_over = !antialias && state->premultiplied_over && webgl_unit_white(a)
        && webgl_unit_white(b) && webgl_unit_white(c);
    bool byte_over = white_over && state->material == NULL;
    /* A vertex program or texture transform is already baked into the
       decoded vertices. Only these terms need the full fragment shader. */
    uint32_t material_flags = state->material == NULL ? 0u : state->material->flags;
    bool fragment_terms = (material_flags & (WEBGL_MATERIAL_SPECULAR
        | WEBGL_MATERIAL_FOG | WEBGL_MATERIAL_ALPHA_TEST)) != 0u;
    bool linear = texture != NULL && texture->magnification_filter != WEBGL_NEAREST;
    bool varying_filter = false;
    WebglTextureGradient gradient = {0};
    if (texture != NULL && texture->minimum_filter != texture->magnification_filter) {
        const WebglVertex *vertices[] = {a, b, c};
        for (unsigned k = 0; k < 3u; k++) {
            const WebglVertex *vertex = vertices[k];
            float dx = (float)edges[k].step_x * inverse_area * vertex->inverse_w;
            float dy = (float)edges[k].step_y * inverse_area * vertex->inverse_w;
            gradient.du_dx += dx * vertex->u;
            gradient.dv_dx += dx * vertex->v;
            gradient.dq_dx += dx;
            gradient.du_dy += dy * vertex->u;
            gradient.dv_dy += dy * vertex->v;
            gradient.dq_dy += dy;
        }
        if (a->inverse_w == b->inverse_w && a->inverse_w == c->inverse_w) {
            gradient.dq_dx = gradient.dq_dy = 0.0f;
            linear = webgl_texture_linear(texture, &gradient, 0.0f, 0.0f,
                                           a->inverse_w);
        } else varying_filter = true;
    }
    if (white_over && !fragment_terms && narrow_area
        && webgl_raster_affine_span(surface, width, (int)left, (int)top,
                (int)right, (int)bottom, a, b, c, edges, (int32_t)area,
                inverse_area, state, texture, sources, linear)) {
        return true;
    }
    for (int y = (int) top; y < (int) bottom; y++) {
        int64_t ea = edges[0].row, eb = edges[1].row, ec = edges[2].row;
        for (int x = (int) left; x < (int) right; x++,
             ea += edges[0].step_x, eb += edges[1].step_x,
             ec += edges[2].step_x) {
            float wa, wb, wc, coverage = 1.0f;
            /* The pixel centre is the authoritative sample: it decides
               which triangle owns the pixel and writes depth, exactly as
               without antialiasing. A neighbour that reaches the pixel
               only with its quarter-pixel samples adds a fringe blended by
               the covered fraction over whatever the owner left, so a
               shared edge mixes the two triangles and never the clear
               colour behind them. */
            bool centre = ea + edges[0].bias >= 0
                && eb + edges[1].bias >= 0 && ec + edges[2].bias >= 0;
            if (centre) {
                /* Inside the triangle the three nonnegative edges sum to
                   area. Allegrex converts 32-bit integers in hardware. */
                wa = (narrow_area ? (float) (int32_t) ea : (float) ea) * inverse_area;
                wb = (narrow_area ? (float) (int32_t) eb : (float) eb) * inverse_area;
                wc = (narrow_area ? (float) (int32_t) ec : (float) ec) * inverse_area;
            } else {
                if (!antialias) continue;
                int64_t sum_a = 0, sum_b = 0, sum_c = 0;
                unsigned covered = 0;
                for (size_t sample = 0; sample < 4u; sample++) {
                    int64_t sa = ea + edges[0].sample[sample];
                    int64_t sb = eb + edges[1].sample[sample];
                    int64_t sc = ec + edges[2].sample[sample];
                    if (sa + edges[0].bias < 0 || sb + edges[1].bias < 0
                        || sc + edges[2].bias < 0) continue;
                    sum_a += sa; sum_b += sb; sum_c += sc; covered++;
                }
                if (covered == 0u) continue;
                float scale = inverse_area / (float) covered;
                wa = (float) sum_a * scale;
                wb = (float) sum_b * scale;
                wc = (float) sum_c * scale;
                coverage = (float) covered * 0.25f;
            }
            float perspective_sum = wa * a->inverse_w
                + wb * b->inverse_w + wc * c->inverse_w;
            if (!isfinite(perspective_sum)
                || fabsf(perspective_sum) < 0.000001f) continue;
            float pa = wa * a->inverse_w / perspective_sum;
            float pb = wb * b->inverse_w / perspective_sum;
            float pc = wc * c->inverse_w / perspective_sum;
            uint8_t sample[4];
            if (state->material == NULL && (state->stencil != NULL || state->depth)
                && !webgl_fragment_test(depth, width, height, x, y,
                    wa * a->z + wb * b->z + wc * c->z, centre, front, state))
                continue;
            float u = pa * a->u + pb * b->u + pc * c->u;
            float v = pa * a->v + pb * b->v + pc * c->v;
            bool use_linear = varying_filter
                ? webgl_texture_linear(texture, &gradient, u, v, perspective_sum)
                : linear;
            webgl_sample_texture(texture, sources, u, v, use_linear, sample);
            if (state->material != NULL) {
                float shaded[4] = {
                    (pa * a->red + pb * b->red + pc * c->red) * sample[0] / 255.0f,
                    (pa * a->green + pb * b->green + pc * c->green) * sample[1] / 255.0f,
                    (pa * a->blue + pb * b->blue + pc * c->blue) * sample[2] / 255.0f,
                    (pa * a->alpha + pb * b->alpha + pc * c->alpha) * sample[3] / 255.0f
                }, specular[3];
                for (int k = 0; k < 3; k++)
                    specular[k] = pa * a->specular[k] + pb * b->specular[k]
                        + pc * c->specular[k];
                if (!webgl_material_shade(state->material, specular,
                        pa * a->fog + pb * b->fog + pc * c->fog, shaded)
                    || !webgl_fragment_test(
                        depth, width, height, x, y,
                        wa * a->z + wb * b->z + wc * c->z, centre, front, state))
                    continue;
                webgl_pixel_coverage(surface, width, height, x, y,
                    shaded[0], shaded[1], shaded[2], shaded[3], state, coverage);
                continue;
            }
            if (byte_over) {
                /* The unit-W white interpolation only contributed rounding
                   noise. An 8-bit source-over result has denominator 255,
                   at least 1/510 away from a half-integer; the float error
                   of these normalized weights is less than that. */
                uint8_t *dst = surface + ((size_t)y * (size_t)width + (size_t)x) * 4u;
                webgl_white_over(dst, sample, state->transparent);
                continue;
            }
            webgl_pixel_coverage(surface, width, height, x, y,
                (pa * a->red + pb * b->red + pc * c->red) * sample[0] / 255.0f,
                (pa * a->green + pb * b->green + pc * c->green) * sample[1] / 255.0f,
                (pa * a->blue + pb * b->blue + pc * c->blue) * sample[2] / 255.0f,
                (pa * a->alpha + pb * b->alpha + pc * c->alpha) * sample[3] / 255.0f,
                state, coverage);
        }
        for (size_t edge = 0; edge < 3u; edge++)
            edges[edge].row += edges[edge].step_y;
    }
    return true;
}

/* Signed distance inside the near (plane 0: z >= -w) or far (plane 1:
   z <= w) clip plane. */
static float webgl_clip_distance(const WebglVertex *vertex, int plane)
{
    return plane == 0 ? vertex->clip[2] + vertex->clip[3]
                      : vertex->clip[3] - vertex->clip[2];
}

/* The point where the edge from an inside to an outside vertex meets the
   plane. Always interpolating from the inside end makes the result a
   function of the unordered edge, so the two triangles that share a
   clipped edge get bit-identical new vertices (and the integer raster then
   keeps them watertight). */
static void webgl_clip_edge(const WebglVertex *inside,
                            const WebglVertex *outside, int plane,
                            WebglVertex *output)
{
    float inside_distance = webgl_clip_distance(inside, plane);
    float t = inside_distance
        / (inside_distance - webgl_clip_distance(outside, plane));
    *output = *inside;
    for (size_t component = 0; component < 4u; component++)
        output->clip[component] += t
            * (outside->clip[component] - inside->clip[component]);
    output->clip[2] = plane == 0 ? -output->clip[3] : output->clip[3];
    output->u += t * (outside->u - inside->u);
    output->v += t * (outside->v - inside->v);
    output->red += t * (outside->red - inside->red);
    output->green += t * (outside->green - inside->green);
    output->blue += t * (outside->blue - inside->blue);
    output->alpha += t * (outside->alpha - inside->alpha);
    for (size_t component = 0; component < 3u; component++)
        output->specular[component] += t
            * (outside->specular[component] - inside->specular[component]);
    output->fog += t * (outside->fog - inside->fog);
}

/* Rasterize a triangle, clipping it against the near and far planes in
   homogeneous space (as WebGL requires) when a vertex lies beyond one. */
static bool webgl_raster_clipped_triangle(
    uint8_t *surface, int width, int height, uint16_t *depth,
    const WebglDecodedDraw *draw,
    const WebglVertex *a, const WebglVertex *b, const WebglVertex *c,
    const WebglRasterState *state, const WebglTexture *texture,
    const WebglSource *sources, bool antialias, size_t *work)
{
    if (a->geometry_valid && b->geometry_valid && c->geometry_valid)
        return webgl_raster_triangle(surface, width, height, depth, a, b, c,
                                     state, texture, sources, antialias,
                                     work);
    if (!a->clip_valid || !b->clip_valid || !c->clip_valid) return true;
    /* Each plane adds at most one vertex to the convex polygon in exact
       arithmetic. Rounding can make the far-plane test of the vertices the
       near plane created alternate (in, out, in, out), which would emit a
       sixth vertex, so the row is never written past its end: keeping five
       of them still leaves a convex polygon. */
    WebglVertex polygon[2][5] = {{*a, *b, *c}};
    const size_t polygon_limit = sizeof(polygon[0]) / sizeof(polygon[0][0]);
    size_t count = 3u;
    for (int plane = 0; plane < 2; plane++) {
        const WebglVertex *input = polygon[plane];
        WebglVertex *output = polygon[plane ^ 1];
        size_t kept = 0;
        for (size_t at = 0; at < count && kept < polygon_limit; at++) {
            const WebglVertex *from = &input[at];
            const WebglVertex *to = &input[(at + 1u) % count];
            bool from_inside = webgl_clip_distance(from, plane) >= 0.0f;
            bool to_inside = webgl_clip_distance(to, plane) >= 0.0f;
            if (from_inside) output[kept++] = *from;
            if (from_inside != to_inside && kept < polygon_limit)
                webgl_clip_edge(from_inside ? from : to,
                                from_inside ? to : from, plane,
                                &output[kept++]);
        }
        count = kept;
        if (count < 3u) return true;
    }
    WebglVertex *clipped = polygon[0];
    for (size_t at = 0; at < count; at++)
        webgl_vertex_project(draw, height, &clipped[at]);
    for (size_t at = 1; at + 1u < count; at++) {
        if (!webgl_raster_triangle(surface, width, height, depth,
                                   &clipped[0], &clipped[at],
                                   &clipped[at + 1u], state, texture,
                                   sources, antialias, work)) return false;
    }
    return true;
}

static bool webgl_depth_test_write(uint16_t *depth, int width, int height,
                                   int x, int y, float value, bool write,
                                   const WebglRasterState *state)
{
    if (state == NULL || !state->depth) return true;
    if (depth == NULL || !isfinite(value)
        || x < 0 || y < 0 || x >= width || y >= height) return false;
    uint16_t incoming = value <= 0.0f ? UINT16_MAX
        : value >= 1.0f ? 0u
        : (uint16_t) ((1.0f - value) * 65535.0f + 0.5f);
    size_t at = (size_t) y * (size_t) width + (size_t) x;
    uint16_t retained = depth[at];
    int function = state->depth_function;
    bool passes = function == 0x0207
        || (function == 0x0201 && incoming > retained)
        || (function == 0x0202 && incoming == retained)
        || (function == 0x0203 && incoming >= retained)
        || (function == 0x0204 && incoming < retained)
        || (function == 0x0205 && incoming != retained)
        || (function == 0x0206 && incoming <= retained);
    if (passes && write) depth[at] = incoming;
    return passes;
}

static bool webgl_raster_line(uint8_t *surface, uint16_t *depth,
                              int width, int height,
                              const WebglVertex *a, const WebglVertex *b,
                              const WebglRasterState *state, size_t *work)
{
    if (!a->geometry_valid || !b->geometry_valid) return true;
    float dx = b->x - a->x, dy = b->y - a->y;
    int steps = (int) ceilf(fmaxf(fabsf(dx), fabsf(dy)));
    if (steps < 1) steps = 1;
    if ((size_t) steps > WEBGL_RASTER_WORK_LIMIT - *work) return true;
    *work += (size_t) steps;
    for (int i = 0; i <= steps; i++) {
        float ratio = (float) i / (float) steps;
        int x = (int) floorf(a->x + dx * ratio);
        int y = (int) floorf(a->y + dy * ratio);
        if (!webgl_scissor_contains(&state->scissor, x, y)) continue;
        float perspective_sum = (1.0f - ratio) * a->inverse_w
            + ratio * b->inverse_w;
        if (!isfinite(perspective_sum)
            || fabsf(perspective_sum) < 0.000001f) continue;
        float right = ratio * b->inverse_w / perspective_sum;
        float left = 1.0f - right;
        float shaded[4] = {
            left * a->red + right * b->red,
            left * a->green + right * b->green,
            left * a->blue + right * b->blue,
            left * a->alpha + right * b->alpha
        }, specular[3];
        for (int k = 0; k < 3; k++)
            specular[k] = left * a->specular[k] + right * b->specular[k];
        if (!webgl_material_shade(state->material, specular,
                                  left * a->fog + right * b->fog, shaded))
            continue;
        if (!webgl_fragment_test(
                depth, width, height, x, y,
                (1.0f - ratio) * a->z + ratio * b->z, true, true, state))
            continue;
        webgl_raster_pixel(surface, width, height, x, y,
                           shaded[0], shaded[1], shaded[2], shaded[3], state);
    }
    return true;
}

/* A material point is a square sprite of its point size (the GE draws
   the same square as a through-mode GU_SPRITES pair), textured over
   gl_PointCoord when the shader samples it, else with the one texel at the
   point's own (transformed) texcoord, as WebGL samples a varying that is
   constant over the point. */
static bool webgl_raster_point(uint8_t *surface, uint16_t *depth,
                               int width, int height,
                               const WebglVertex *point,
                               const WebglRasterState *state,
                               const WebglTexture *texture,
                               const WebglSource *sources, size_t *work)
{
    if (!point->geometry_valid) return true;
    const WebglMaterial *material = state->material;
    float size = point->point_size;
    float left = point->x - size * 0.5f, top = point->y - size * 0.5f;
    int x0 = (int) floorf(left + 0.5f), y0 = (int) floorf(top + 0.5f);
    int extent = (int) floorf(size + 0.5f);
    if (extent < 1) extent = 1;
    if ((size_t) extent * (size_t) extent > WEBGL_RASTER_WORK_LIMIT - *work)
        return false;
    *work += (size_t) extent * (size_t) extent;
    bool coord = (material->flags & WEBGL_MATERIAL_POINT_COORD) != 0u;
    bool linear = texture != NULL && texture->magnification_filter != WEBGL_NEAREST;
    if (coord && texture != NULL
        && texture->minimum_filter != texture->magnification_filter) {
        WebglTextureGradient gradient = {.du_dx = 1.0f, .dv_dy = 1.0f};
        if ((material->flags & WEBGL_MATERIAL_TEXTURE_TRANSFORM) != 0u) {
            const float *m = material->texture_transform;
            gradient.du_dx = m[0]; gradient.dv_dx = m[3];
            gradient.du_dy = m[1]; gradient.dv_dy = m[4];
        }
        linear = webgl_texture_linear(texture, &gradient, 0.0f, 0.0f, size);
    }
    uint8_t point_sample[4] = {255, 255, 255, 255};
    if (!coord) webgl_sample_texture(texture, sources, point->u, point->v,
                                     linear, point_sample);
    for (int y = y0; y < y0 + extent; y++) {
        for (int x = x0; x < x0 + extent; x++) {
            if (x < 0 || y < 0 || x >= width || y >= height
                || !webgl_scissor_contains(&state->scissor, x, y)) continue;
            uint8_t sample[4];
            memcpy(sample, point_sample, sizeof(sample));
            if (coord) {
                float s = ((float) x + 0.5f - left) / size;
                float t = ((float) y + 0.5f - top) / size;
                if ((material->flags & WEBGL_MATERIAL_POINT_COORD_FLIP) != 0u)
                    t = 1.0f - t;
                float u = s, v = t;
                if ((material->flags & WEBGL_MATERIAL_TEXTURE_TRANSFORM) != 0u) {
                    const float *m = material->texture_transform;
                    u = m[0] * s + m[1] * t + m[2];
                    v = m[3] * s + m[4] * t + m[5];
                }
                webgl_sample_texture(texture, sources, u, v, linear, sample);
            }
            float shaded[4] = {
                point->red * sample[0] / 255.0f,
                point->green * sample[1] / 255.0f,
                point->blue * sample[2] / 255.0f,
                point->alpha * sample[3] / 255.0f
            };
            if (!webgl_material_shade(material, point->specular, point->fog,
                                      shaded)
                || !webgl_fragment_test(depth, width, height, x, y,
                                        point->z, true, true, state)) continue;
            webgl_raster_pixel(surface, width, height, x, y,
                               shaded[0], shaded[1], shaded[2], shaded[3], state);
        }
    }
    return true;
}

#if defined(__PSP__)
__attribute__((unused))
#endif
static bool webgl_render_software(Budget *budget, uint8_t *surface,
                                  uint16_t *depth, int width, int height,
                                  const uint8_t *commands,
                                  size_t command_count,
                                  const WebglSource *sources,
                                  size_t source_count,
                                  const WebglTexture *textures,
                                  size_t texture_count, bool antialias,
                                  const uint8_t *materials,
                                  size_t material_count, uint8_t *stencil,
                                  const uint8_t *stencil_packets, bool transparent,
                                  size_t maximum_draw_vertices)
{
    size_t work = 0;
    WebglVertex *decoded = NULL;
    if (maximum_draw_vertices != 0u) {
        decoded = budget_malloc_category(budget, BUDGET_CATEGORY_RENDER,
            maximum_draw_vertices * sizeof(*decoded));
        if (decoded == NULL) return false;
    }
    bool rendered = true;
    for (size_t command_index = 0; command_index < command_count;
         command_index++) {
        const uint8_t *command = commands
            + command_index * WEBGL_COMMAND_WORDS * sizeof(uint32_t);
        const uint8_t *packet = stencil_packets == NULL ? NULL
            : stencil_packets + command_index * WEBGL_STENCIL_WORDS
              * sizeof(uint32_t);
        uint32_t state = packet == NULL ? 0x3eu : webgl_wire_u32(packet, 0u);
        unsigned color_mask = (state >> 1) & (transparent ? 15u : 7u);
        bool depth_write = (state & 32u) != 0u;
        int kind = 0;
        if (!webgl_integer_in_range(webgl_wire_i32(command, 0u), 0, 1, &kind))
            { rendered = false; break; }
        if (kind == 0) {
            int mask = 0;
            WebglScissorBounds scissor;
            if (!webgl_integer_in_range(webgl_wire_i32(command, 1u), 0,
                                      INT_MAX, &mask)
                || !webgl_scissor_decode(command, height, &scissor)) {
                rendered = false; break;
            }
            if ((mask & WEBGL_COLOR_BUFFER_BIT) != 0 && color_mask != 0u) {
                uint8_t color[4];
                for (int component = 0; component < 4; component++) {
                    float raw = webgl_wire_float(
                        command, 2u + (size_t) component);
                    if (!isfinite(raw)) { rendered = false; break; }
                    color[component] = webgl_color_byte((float) raw);
                }
                if (!transparent) color[3] = 255u;
                if (!rendered) break;
                if ((size_t) width * (size_t) height
                    > WEBGL_RASTER_WORK_LIMIT - work) {
                    budget_free(budget, decoded); return true;
                }
                work += (size_t) width * (size_t) height;
                if (!scissor.enabled && color_mask == (transparent ? 15u : 7u)
                    && color[0] == color[1] && color[0] == color[2] && color[0] == color[3]) {
                    memset(surface, color[0], (size_t)width * (size_t)height * 4u);
                } else {
                    for (int y = 0; y < height; y++) {
                        for (int x = 0; x < width; x++) {
                            if (!webgl_scissor_contains(&scissor, x, y))
                                continue;
                            uint8_t *pixel = surface + ((size_t) y * (size_t) width
                                                        + (size_t) x) * 4u;
                            if (color_mask == (transparent ? 15u : 7u))
                                memcpy(pixel, color, sizeof(color));
                            else {
                                for (unsigned c = 0; c < 4u; c++)
                                    if (color_mask & (1u << c)) pixel[c] = color[c];
                                if (!transparent) pixel[3] = 255u;
                            }
                        }
                    }
                }
            }
            if ((mask & WEBGL_DEPTH_BUFFER_BIT) != 0 && depth != NULL
                && depth_write) {
                float raw = webgl_wire_float(command, 6u);
                if (!isfinite(raw)) { rendered = false; break; }
                uint16_t value = raw <= 0.0f ? UINT16_MAX : raw >= 1.0f ? 0u
                    : (uint16_t) ((1.0f - raw) * 65535.0f + 0.5f);
                if ((size_t) width * (size_t) height
                    > WEBGL_RASTER_WORK_LIMIT - work) {
                    budget_free(budget, decoded); return true;
                }
                work += (size_t) width * (size_t) height;
                if (!scissor.enabled && (value == 0u || value == UINT16_MAX)) {
                    memset(depth, (int)(value & 255u), (size_t)width * (size_t)height * sizeof(*depth));
                } else {
                    for (int y = 0; y < height; y++) {
                        for (int x = 0; x < width; x++) {
                            if (webgl_scissor_contains(&scissor, x, y))
                                depth[(size_t) y * (size_t) width + (size_t) x] = value;
                        }
                    }
                }
            }
            if ((mask & WEBGL_STENCIL_BUFFER_BIT) != 0 && stencil != NULL) {
                unsigned write_mask = (webgl_wire_u32(packet, 2u) >> 16) & 255u;
                unsigned clear = ((state >> 8) & 255u) & write_mask;
                size_t pixels = (size_t) width * (size_t) height;
                if (write_mask != 0u) {
                    if (pixels > WEBGL_RASTER_WORK_LIMIT - work) {
                        budget_free(budget, decoded); return true;
                    }
                    work += pixels;
                    if (write_mask == 255u && !scissor.enabled)
                        memset(stencil, (int) clear, pixels);
                    else for (int y = 0; y < height; y++) {
                        for (int x = 0; x < width; x++) {
                            if (!webgl_scissor_contains(&scissor, x, y))
                                continue;
                            uint8_t *pixel = stencil
                                + (size_t) y * (size_t) width + (size_t) x;
                            *pixel = (uint8_t) ((*pixel & ~write_mask) | clear);
                        }
                    }
                }
            }
            continue;
        }
        int mode = 0, count = 0, texture_index = 0;
        if (!webgl_integer_in_range(webgl_wire_i32(command, 1u), WEBGL_POINTS,
                                  WEBGL_TRIANGLE_FAN, &mode)
            || !webgl_integer_in_range(webgl_wire_i32(command, 3u), 0,
                                     (int) maximum_draw_vertices, &count)
            || !webgl_integer_in_range(webgl_wire_i32(command, 26u), -1,
                                     (int) texture_count - 1,
                                     &texture_index)) { rendered = false; break; }
        WebglDecodedDraw base_draw;
        WebglRasterState raster_state;
        WebglMaterial material;
        bool material_present = false;
        if (!webgl_decode_draw(command, sources, source_count,
                               width, height, &base_draw)
            || !webgl_raster_state_decode(command, height, &raster_state, transparent)
            || !webgl_material_decode(command, command_index, materials,
                                      material_count, sources, source_count,
                                      &material, &material_present)) {
            rendered = false;
            break;
        }
        if (material_present
            && !webgl_program_bounded(&material, count,
                                      base_draw.instance_count)) continue;
        raster_state.color_mask = color_mask;
        raster_state.depth_write = depth_write;
        if (transparent && raster_state.blend != WEBGL_BLEND_OFF) {
            raster_state.alpha_blend = (state >> 16) & 7u;
            raster_state.alpha_source = webgl_wire_i32(packet, 5u);
            raster_state.alpha_destination = webgl_wire_i32(packet, 6u);
            if (raster_state.alpha_blend < WEBGL_BLEND_ADD
                || raster_state.alpha_blend > WEBGL_BLEND_REVERSE_SUBTRACT
                || !webgl_software_blend_factor_valid(raster_state.alpha_source, true)
                || !webgl_software_blend_factor_valid(raster_state.alpha_destination, false)) {
                rendered = false;
                break;
            }
        }
        raster_state.premultiplied_over = color_mask == (transparent ? 15u : 7u)
            && raster_state.blend == WEBGL_BLEND_ADD
            && raster_state.source_factor == WEBGL_ONE
            && raster_state.destination_factor == WEBGL_ONE_MINUS_SRC_ALPHA
            && (!transparent || (raster_state.alpha_blend == WEBGL_BLEND_ADD
                && raster_state.alpha_source == WEBGL_ONE
                && raster_state.alpha_destination == WEBGL_ONE_MINUS_SRC_ALPHA));
        if (packet != NULL && (state & 1u) != 0u) {
            if (!webgl_integer_in_range(webgl_wire_i32(command, 34u),
                                        0x0900, 0x0901,
                                        &raster_state.front_face)) {
                rendered = false;
                break;
            }
            raster_state.stencil = stencil;
            raster_state.stencil_face[0] = webgl_wire_u32(packet, 1u);
            raster_state.stencil_face[1] = webgl_wire_u32(packet, 3u);
            raster_state.stencil_masks[0] = webgl_wire_u32(packet, 2u) & 0xffffffu;
            raster_state.stencil_masks[1] = webgl_wire_u32(packet, 4u) & 0xffffffu;
        }
        if (material_present) {
            base_draw.material = &material;
            raster_state.material = &material;
        }
        const WebglTexture *texture = texture_index >= 0
            ? &textures[texture_index] : NULL;
        for (uint32_t instance = 0; instance < base_draw.instance_count;
             instance++) {
            WebglDecodedDraw draw;
            if (!webgl_instance_draw(&base_draw, instance, &draw)) {
                rendered = false; break;
            }
            /* Unlit material points take the shared point transform, as
               the PSP's sprite path does. */
            bool point_transform = mode == WEBGL_POINTS
                && material_present
                && (material.flags & WEBGL_MATERIAL_LIGHTING) == 0u;
            WebglPointTransform transform;
            if (point_transform) webgl_point_transform_begin(&draw, &transform);
            for (int i = 0; i < count; i++) {
                if (!webgl_decode_vertex(&draw, (uint32_t) i, height,
                                         point_transform ? &transform : NULL,
                                         &decoded[i])) {
                    rendered = false; break;
                }
            }
            if (point_transform) webgl_point_transform_end(&transform);
            if (!rendered) break;
            if (mode == WEBGL_POINTS) {
            if ((size_t) count > WEBGL_RASTER_WORK_LIMIT - work) {
                budget_free(budget, decoded); return true;
            }
            work += (size_t) count;
            if (raster_state.material != NULL) {
                for (int i = 0; i < count; i++) {
                    if (!webgl_raster_point(surface, depth, width, height,
                                            &decoded[i], &raster_state,
                                            texture, sources, &work)) break;
                }
                continue;
            }
            for (int i = 0; i < count; i++) {
                if (!decoded[i].geometry_valid) continue;
                int pixel_x = (int) decoded[i].x;
                int pixel_y = (int) decoded[i].y;
                if (!webgl_scissor_contains(
                        &raster_state.scissor, pixel_x, pixel_y)) continue;
                if (!webgl_fragment_test(
                        depth, width, height, pixel_x, pixel_y,
                        decoded[i].z, true, true, &raster_state)) continue;
                webgl_raster_pixel(
                    surface, width, height, pixel_x, pixel_y,
                    decoded[i].red, decoded[i].green,
                    decoded[i].blue, decoded[i].alpha, &raster_state);
            }
            } else if (mode == WEBGL_LINES || mode == WEBGL_LINE_STRIP
                       || mode == WEBGL_LINE_LOOP) {
            int segments = mode == WEBGL_LINES ? count / 2 : count - 1;
            for (int i = 0; i < segments; i++) {
                int left = mode == WEBGL_LINES ? i * 2 : i;
                if (!webgl_raster_line(surface, depth, width, height,
                                       &decoded[left], &decoded[left + 1],
                                       &raster_state, &work)) {
                    rendered = false; break;
                }
            }
            if (!rendered) break;
            if (mode == WEBGL_LINE_LOOP && count > 2
                && !webgl_raster_line(surface, depth, width, height,
                                      &decoded[count - 1], &decoded[0],
                                      &raster_state, &work)) {
                rendered = false; break;
            }
            } else {
            int triangles = mode == WEBGL_TRIANGLES ? count / 3 : count - 2;
            for (int i = 0; i < triangles; i++) {
                int ia = mode == WEBGL_TRIANGLES ? i * 3 : 0;
                int ib = mode == WEBGL_TRIANGLES ? ia + 1
                       : mode == WEBGL_TRIANGLE_STRIP ? i : i + 1;
                int ic = mode == WEBGL_TRIANGLES ? ia + 2
                       : mode == WEBGL_TRIANGLE_STRIP ? i + 1 : i + 2;
                if (mode == WEBGL_TRIANGLE_STRIP) {
                    ia = i; ib = i + 1; ic = i + 2;
                    if ((i & 1) != 0) { int swap = ia; ia = ib; ib = swap; }
                }
                if (!webgl_raster_clipped_triangle(
                        surface, width, height, depth, &draw,
                        &decoded[ia], &decoded[ib], &decoded[ic],
                        &raster_state, texture, sources, antialias, &work)) {
                    rendered = false; break;
                }
            }
            if (!rendered) break;
            }
        }
        if (!rendered) break;
    }
    budget_free(budget, decoded);
    return rendered;
}

#if defined(__PSP__)
#define WEBGL_GE_LIST_BYTES (64u * 1024u)
/* Scratch slots one flush may reserve: every vertex, LINE_LOOP closing
   and material doubling, plus a material draw's two spare slots. */
#define WEBGL_GE_SCRATCH_SLOT_LIMIT \
    (2u * (WEBGL_VERTEX_LIMIT + 2u * WEBGL_COMMAND_LIMIT))
#define WEBGL_GE_COLOR_OFFSET ((size_t) 0x0cc000)
#define WEBGL_GE_DEPTH_OFFSET ((size_t) 0x154000)
#define WEBGL_GE_TEXTURE_OFFSET ((size_t) 0x198000)
#define WEBGL_GE_UNCACHED UINT32_C(0x40000000)
/* Edge coverage is cosmetic and must not scale with a full 4,096-vertex
   primary mesh. Large filled meshes retain their ordinary draw; 512 indices
   leave room for compact moving geometry without a command-time spike. */
#define WEBGL_GE_AA_INDEX_LIMIT 256u
/* The PSP has no multisample target, so triangle smoothing is a second GE
   submission of the visible edges. Keep that cosmetic pass bounded per frame:
   primary geometry always renders, and ordinary scenes remain below the cap,
   while particle storms cannot turn dozens of tiny fringes into a frame-time
   spike. Instance order is retained, so authored foreground geometry wins. */
#define WEBGL_GE_AA_DRAW_LIMIT 4u
/* Temporal stability is an edge-history problem, not permission for another
   framebuffer. Reproject at most six prior fringes and 384 endpoints; the
   filled scene is always current and a large camera cut rejects history. */
#define WEBGL_GE_TAA_DRAW_LIMIT 6u
#define WEBGL_GE_TAA_VERTEX_LIMIT 384u

typedef struct {
    float u, v;
    uint32_t color;
    float x, y, z;
} WebglGeVertex;

#ifdef TILEFINCH_PSP_VALIDATION_LOG
/* Validation-only same-binary switch and census for tint sharing. */
static bool webgl_tint_share_disabled;
static uint64_t webgl_tint_instances, webgl_tint_slices;

void script_runtime_webgl_validation_tint_share(bool enabled)
{
    webgl_tint_share_disabled = !enabled;
}

void script_runtime_webgl_validation_tint_counts(uint64_t *instances,
                                                 uint64_t *slices)
{
    if (instances != NULL) *instances = webgl_tint_instances;
    if (slices != NULL) *slices = webgl_tint_slices;
}

static bool webgl_direct_geometry_disabled;
static uint64_t webgl_direct_draws, webgl_direct_retired;

void script_runtime_webgl_validation_direct_geometry(bool enabled)
{
    webgl_direct_geometry_disabled = !enabled;
}

void script_runtime_webgl_validation_direct_counts(uint64_t *direct,
                                                   uint64_t *retired)
{
    if (direct != NULL) *direct = webgl_direct_draws;
    if (retired != NULL) *retired = webgl_direct_retired;
}
#endif

/* Instances of one draw whose tints are bit-identical share one colored
   vertex slice: the output of webgl_color_modulate depends only on the
   packed color and the tint, so the GE drawing the same slice under each
   instance's model matrix is exact. Only the first WEBGL_GE_TINT_SEARCH
   distinct tints are searched; later ones still get their own slice. */
#define WEBGL_GE_TINT_SEARCH 32u

/* Modulates the colors of `count` vertices by `tint` in place. Indexed
   meshes commonly repeat a small authored face palette, so each distinct
   packed color is modulated once instead of repeating four Allegrex float
   conversions per expanded index. Eight entries cover the measured box/game
   meshes; excess colors use the same calculation without growing storage.
   (A fused copy-and-tint pass measured slower on a PSP-3000 than this
   color-only pass over a freshly memcpy'd, cache-resident slice.) */
static void webgl_ge_tint_colors(WebglGeVertex *vertices, size_t count,
                                 const float tint[4])
{
    uint32_t source_colors[8], tinted_colors[8];
    size_t cached_colors = 0;
    uint32_t last_source = 0, last_tinted = 0;
    bool have_last = false;
    for (size_t vertex = 0; vertex < count; vertex++) {
        uint32_t color = vertices[vertex].color;
        uint32_t tinted = last_tinted;
        if (!have_last || color != last_source) {
            size_t cached = 0;
            while (cached < cached_colors && source_colors[cached] != color)
                cached++;
            tinted = cached < cached_colors
                ? tinted_colors[cached] : webgl_color_modulate(color, tint);
            if (cached == cached_colors && cached_colors < 8u) {
                source_colors[cached_colors] = color;
                tinted_colors[cached_colors] = tinted;
                cached_colors++;
            }
            last_source = color;
            last_tinted = tinted;
            have_last = true;
        }
        vertices[vertex].color = tinted;
    }
}

static bool webgl_ge_stable_signature(
    const uint8_t *command, ScriptWebglGeometryCacheSignature *signature,
    size_t *used)
{
    if (command == NULL || signature == NULL) return false;
    memset(signature, 0, sizeof(*signature));
    const size_t identity_slots[4] = {64u, 67u, 70u, 73u};
    const size_t source_slots[4] = {5u, 8u, 14u, 20u};
    bool indexed = webgl_wire_i32(command, 4u) != 0;
    for (size_t i = 0; i < 4u; i++) {
        bool present = i == 0u ? indexed
            : webgl_wire_i32(command, source_slots[i]) >= 0;
        if (!present) continue;
        if (webgl_wire_i32(command, identity_slots[i]) <= 0
            || webgl_wire_i32(command, identity_slots[i] + 1u) <= 0)
            return false;
    }
    size_t out = 0;
    const size_t fixed_slots[] = {1u, 2u, 3u, 4u, 6u, 7u};
    for (size_t i = 0; i < sizeof(fixed_slots) / sizeof(fixed_slots[0]); i++)
        signature->words[out++] = webgl_wire_u32(command, fixed_slots[i]);
    const size_t attribute_slots[] = {8u, 14u, 20u};
    for (size_t view = 0; view < 3u; view++) {
        size_t slot = attribute_slots[view];
        for (size_t field = 1u; field < 6u; field++)
            signature->words[out++] = webgl_wire_u32(command, slot + field);
    }
    for (size_t slot = 64u; slot < 76u; slot++)
        signature->words[out++] = webgl_wire_u32(command, slot);
    for (size_t slot = 60u; slot < 64u; slot++)
        signature->words[out++] = webgl_wire_u32(command, slot);
    if (used != NULL) *used = out;
    return out <= SCRIPT_WEBGL_GEOMETRY_CACHE_SIGNATURE_WORDS;
}

static bool webgl_ge_fast_layout(const WebglDecodedDraw *draw)
{
    if (draw == NULL || draw->position.source == NULL
        || draw->position.type != WEBGL_FLOAT
        || (draw->position.size != 2 && draw->position.size != 3)
        || draw->position.normalized
        || draw->position.stride
            < (size_t) draw->position.size * sizeof(float)
        || draw->position.stride % sizeof(float) != 0u)
        return false;
    if (draw->indexed && draw->index_type != WEBGL_UNSIGNED_SHORT)
        return false;
    if (draw->color.source != NULL
        && (draw->color.type != WEBGL_FLOAT || draw->color.size != 4
            || draw->color.normalized || draw->color.stride < 16u
            || draw->color.stride % sizeof(float) != 0u))
        return false;
    if (draw->texcoord.source != NULL
        && (draw->texcoord.type != WEBGL_FLOAT || draw->texcoord.size != 2
            || draw->texcoord.normalized || draw->texcoord.stride < 8u
            || draw->texcoord.stride % sizeof(float) != 0u))
        return false;
    return true;
}

static bool webgl_ge_vertex(const WebglDecodedDraw *draw, uint32_t sequence,
                            bool fast, WebglGeVertex *output, bool *valid)
{
    if (draw == NULL || output == NULL || valid == NULL) return false;
    uint32_t index = 0;
    if (!webgl_draw_vertex_index(draw, sequence, &index)) return false;
    float position[4] = {0, 0, 0, 1};
    float color[4] = {1, 1, 1, 1};
    float texcoord[4] = {0, 0, 0, 1};
    if (fast) {
        const WebglAttributeView *views[3] = {
            &draw->position, &draw->color, &draw->texcoord
        };
        float *outputs[3] = {position, color, texcoord};
        const size_t components[3] = {
            (size_t) draw->position.size, 4u, 2u
        };
        for (size_t view = 0; view < 3u; view++) {
            if (views[view]->source == NULL) continue;
            if ((size_t) index > (SIZE_MAX - views[view]->offset)
                                      / views[view]->stride) return false;
            size_t at = views[view]->offset
                + (size_t) index * views[view]->stride;
            size_t bytes = components[view] * sizeof(float);
            if (at > views[view]->source->length
                || bytes > views[view]->source->length - at) return false;
            memcpy(outputs[view], views[view]->source->bytes + at, bytes);
        }
    } else {
        static const float position_fallback[4] = {0, 0, 0, 1};
        static const float color_fallback[4] = {1, 1, 1, 1};
        static const float texcoord_fallback[4] = {0, 0, 0, 1};
        if (!webgl_attribute_from_view(
                &draw->position, index, position, position_fallback)
            || !webgl_attribute_from_view(
                &draw->color, index, color, color_fallback)
            || !webgl_attribute_from_view(
                &draw->texcoord, index, texcoord, texcoord_fallback))
            return false;
    }
    *valid = true;
    for (size_t component = 0; component < 4u; component++) {
        if (!isfinite(position[component]) || !isfinite(color[component])
            || !isfinite(texcoord[component])) *valid = false;
    }
    /* Only finite values reach the range test: an ordered comparison with
       NaN traps on the PSP FPU unless exceptions are masked. */
    if (*valid
        && (fabsf(position[3] - 1.0f) > 0.000001f
            || fabsf(position[0]) > 1048576.0f
            || fabsf(position[1]) > 1048576.0f
            || fabsf(position[2]) > 1048576.0f)) *valid = false;
    *output = (WebglGeVertex) {
        .u = texcoord[0], .v = texcoord[1],
        .color = (uint32_t) webgl_color_byte(color[0] * draw->uniform[0])
            | (uint32_t) webgl_color_byte(color[1] * draw->uniform[1]) << 8
            | (uint32_t) webgl_color_byte(color[2] * draw->uniform[2]) << 16
            | (uint32_t) webgl_color_byte(color[3] * draw->uniform[3]) << 24,
        .x = position[0], .y = position[1], .z = position[2]
    };
    return true;
}

static const ScePspFMatrix4 webgl_ge_identity = {
    .x = {1.0f, 0.0f, 0.0f, 0.0f},
    .y = {0.0f, 1.0f, 0.0f, 0.0f},
    .z = {0.0f, 0.0f, 1.0f, 0.0f},
    .w = {0.0f, 0.0f, 0.0f, 1.0f}
};

_Static_assert(sizeof(ScePspFMatrix4) == sizeof(float) * 16u,
               "PSP GE matrix must retain 16 WebGL column-major floats");

/* The display list is held only while a realm renders WebGL (ge_scratch.h):
   allocated by the first frame, reused by every later one, and freed when
   the realm that last rendered is destroyed. Every webgl_render_ge() exit
   after sceGuStart() waits in sceGuSync(), so outside a render the GE never
   reads it. Written through the uncached alias only. */
static GeScratch webgl_ge_list_scratch;
static unsigned int *webgl_ge_list;
/* Identity only, never dereferenced. Not the realm epoch: releasing a
   surface advances that while the realm keeps rendering. */
static const DomBridge *webgl_ge_list_owner;
static const GeScratchOps webgl_ge_list_ops = {
    .allocate = ge_scratch_heap_allocate,
    .release = ge_scratch_heap_release
};

/* Most list bytes one step between two webgl_ge_list_make_room() calls can
   emit. The largest step is a command's state block with its sceGuClear
   strip, well under 1 KiB; an instance's dirty matrices and draw, or an
   antialias instance's history and edge draws, are a few hundred bytes. */
#define WEBGL_GE_LIST_STEP_BYTES 4096u
_Static_assert(WEBGL_GE_LIST_STEP_BYTES < WEBGL_GE_LIST_BYTES / 4u,
               "the step reserve must leave most of the list for draws");

/* Nothing bounds the draws one frame emits (64 commands of 64 instances,
   each with antialias passes, is valid input), and GU_DIRECT has no
   overflow check of its own (R-05). Before a step could pass the end,
   submit what the list holds, wait for it, and continue in a fresh list
   from the same buffer. GE registers and libgu's state persist across
   lists, so the frame's output is unchanged; sceGuStart only re-sends the
   draw buffer, which this frame already set. */
static void webgl_ge_list_make_room(void)
{
    int used = sceGuCheckList();
    if (used >= 0 && (size_t) used <= WEBGL_GE_LIST_BYTES
        && WEBGL_GE_LIST_BYTES - (size_t) used >= WEBGL_GE_LIST_STEP_BYTES)
        return;
    sceGuFinish();
    sceGuSync(0, 0);
    sceGuStart(GU_DIRECT, (void *) ((uintptr_t) webgl_ge_list
                                    | WEBGL_GE_UNCACHED));
}


static ScriptWebglCacheAdmission webgl_ge_texture_owner;
static uint32_t webgl_ge_display_content_epoch;
typedef struct {
    uint32_t realm_epoch_high;
    uint32_t realm_epoch_low;
    int64_t canvas_handle;
    int width;
    int height;
    uint32_t display_epoch;
    float temporal_matrix[16];
    bool temporal_matrix_valid;
    bool valid;
} WebglGeSurfaceOwner;
static WebglGeSurfaceOwner webgl_ge_surface_owner;
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
/* Replay only temporal AA history. EDRAM ownership and its current display
   epoch must never be rewound along with a simulation snapshot. */
static WebglGeSurfaceOwner webgl_ge_validation_history;
bool script_runtime_webgl_validation_history(ScriptRuntime *runtime, bool restore)
{
    if (!runtime || !webgl_ge_surface_owner.valid
        || webgl_ge_surface_owner.realm_epoch_high != runtime->bridge.webgl_realm_epoch_high
        || webgl_ge_surface_owner.realm_epoch_low != runtime->bridge.webgl_realm_epoch_low)
        return false;
    if (!restore) {
        webgl_ge_validation_history = webgl_ge_surface_owner;
        return true;
    }
    if (!webgl_ge_validation_history.valid
        || webgl_ge_validation_history.realm_epoch_high != webgl_ge_surface_owner.realm_epoch_high
        || webgl_ge_validation_history.realm_epoch_low != webgl_ge_surface_owner.realm_epoch_low
        || webgl_ge_validation_history.canvas_handle != webgl_ge_surface_owner.canvas_handle
        || webgl_ge_validation_history.width != webgl_ge_surface_owner.width
        || webgl_ge_validation_history.height != webgl_ge_surface_owner.height)
        return false;
    memcpy(webgl_ge_surface_owner.temporal_matrix,
        webgl_ge_validation_history.temporal_matrix,
        sizeof(webgl_ge_surface_owner.temporal_matrix));
    webgl_ge_surface_owner.temporal_matrix_valid =
        webgl_ge_validation_history.temporal_matrix_valid;
    return true;
}
#endif
_Static_assert(SCRIPT_WEBGL_TEXTURE_CACHE_ENTRY_LIMIT == WEBGL_TEXTURE_LIMIT,
               "every texture of one frame must have a cache entry");
static ScriptWebglTextureCache webgl_ge_texture_cache;
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
static ScriptWebglNativeMetrics webgl_native_metrics;
#define WEBGL_NATIVE_TIMING_SAMPLE_LIMIT 1024u
static uint32_t webgl_native_total_samples[WEBGL_NATIVE_TIMING_SAMPLE_LIMIT];
static uint32_t webgl_native_sorted_samples[WEBGL_NATIVE_TIMING_SAMPLE_LIMIT];
static size_t webgl_native_total_sample_count;
#endif

static unsigned webgl_power_of_two(unsigned value)
{
    unsigned result = 1;
    while (result < value && result < 512u) result <<= 1;
    return result;
}

/* A GE texture row is at least 16 bytes (four 8888 texels): a narrower
   buffer width sampled nothing on a PSP-3000 (a 1-wide texture drew black). */
static unsigned webgl_ge_texture_stride(unsigned width)
{
    unsigned stride = webgl_power_of_two(width);
    return stride < 4u ? 4u : stride;
}

static int webgl_ge_primitive(int mode)
{
    static const int primitives[] = {
        GU_POINTS, GU_LINES, GU_LINE_STRIP, GU_LINE_STRIP,
        GU_TRIANGLES, GU_TRIANGLE_STRIP, GU_TRIANGLE_FAN
    };
    return mode >= WEBGL_POINTS && mode <= WEBGL_TRIANGLE_FAN
        ? primitives[mode] : -1;
}

static unsigned webgl_ge_initial_full_clear_mask(
    const uint8_t *commands, size_t command_count)
{
    if (commands == NULL || command_count == 0) return 0;
    int kind = 0, mask = 0, scissor_enabled = 0;
    if (!webgl_integer_in_range(webgl_wire_i32(commands, 0u), 0, 1, &kind)
        || kind != 0
        || !webgl_integer_in_range(webgl_wire_i32(commands, 1u), 0,
                                 INT_MAX, &mask)
        || !webgl_integer_in_range(webgl_wire_i32(commands, 39u), 0, 1,
                                 &scissor_enabled)
        || scissor_enabled != 0) return 0;
    return (unsigned) mask;
}

static bool webgl_ge_vertex_storage_required(
    const uint8_t *commands, size_t command_count, bool antialias,
    size_t *vertex_capacity, size_t *validity_capacity,
    size_t *edge_index_capacity, size_t *instance_capacity)
{
    if (commands == NULL || vertex_capacity == NULL
        || validity_capacity == NULL || edge_index_capacity == NULL
        || instance_capacity == NULL)
        return false;
    size_t vertices = 0, maximum_draw = 0, edge_indices = 0;
    size_t maximum_instances = 0;
    for (size_t at = 0; at < command_count; at++) {
        const uint8_t *command = commands
            + at * WEBGL_COMMAND_WORDS * sizeof(uint32_t);
        int kind = 0;
        if (!webgl_integer_in_range(webgl_wire_i32(command, 0u), 0, 1,
                                    &kind)) return false;
        if (kind == 0) continue;
        int mode = 0, count = 0, instances = 0;
        if (!webgl_integer_in_range(webgl_wire_i32(command, 1u),
                                    WEBGL_POINTS, WEBGL_TRIANGLE_FAN, &mode)
            || !webgl_integer_in_range(webgl_wire_i32(command, 3u), 0,
                                       WEBGL_VERTEX_LIMIT, &count)
            || !webgl_integer_in_range(webgl_wire_i32(command, 76u), 1,
                                       WEBGL_INSTANCE_LIMIT, &instances)
            || (count != 0 && (size_t) instances
                   > WEBGL_VERTEX_LIMIT / (size_t) count)) return false;
        size_t required = (size_t) count
            + (mode == WEBGL_LINE_LOOP && count > 1 ? 1u : 0u);
        int instance_color_source = 0;
        if (!webgl_integer_in_range(webgl_wire_i32(command, 83u), -1,
                                    WEBGL_SOURCE_LIMIT - 1,
                                    &instance_color_source)) return false;
        if (instance_color_source >= 0) {
            if (required != 0u
                && (size_t) instances > SIZE_MAX / required) return false;
            required *= (size_t) instances;
        }
        bool material = webgl_wire_u32(command, 95u) != 0u;
        /* A material draw's lit block is 36 bytes a vertex, and an indexed
           one adds up to one spare span vertex and 2-byte indices:
           36 (count + 1) + 2 (count + 1) bytes fits 2 (count + 1) 24-byte
           slots for every count (2 count alone is short below four). */
        if (required > WEBGL_VERTEX_LIMIT + 1u
            || vertices > WEBGL_GE_SCRATCH_SLOT_LIMIT
            || (material ? 2u * required + 2u : required)
                > WEBGL_GE_SCRATCH_SLOT_LIMIT - vertices)
            return false;
        if (material) required = 2u * required + 2u;
        vertices += required;
        if ((size_t) count > maximum_draw) maximum_draw = (size_t) count;
        if ((size_t) instances > maximum_instances)
            maximum_instances = (size_t) instances;
        if (antialias && mode >= WEBGL_TRIANGLES) {
            size_t triangles = mode == WEBGL_TRIANGLES
                ? (size_t) count / 3u
                : count > 2 ? (size_t) count - 2u : 0u;
            size_t wanted = triangles * 6u;
            if (script_runtime_webgl_antialias_edges_admit(
                    edge_indices, wanted))
                edge_indices += wanted;
        }
    }
    *vertex_capacity = vertices;
    *validity_capacity = maximum_draw;
    *edge_index_capacity = edge_indices;
    *instance_capacity = maximum_instances;
    return true;
}

static size_t webgl_ge_triangle_edge_indices(
    int mode, int count, const WebglGeVertex *vertices,
    uint16_t *indices, size_t capacity)
{
    if (indices == NULL || vertices == NULL || count < 3
        || mode < WEBGL_TRIANGLES
        || mode > WEBGL_TRIANGLE_FAN) return 0;
    size_t triangles = mode == WEBGL_TRIANGLES
        ? (size_t) count / 3u : (size_t) count - 2u;
    if (triangles > capacity / 6u) return 0;
    size_t out = 0;
    /* Exported box meshes commonly place the two triangles of one face next
       to each other.  Cancel their one byte-identical shared edge locally;
       this removes the invisible diagonal with constant work and no mesh-
       sized hash table.  Other topology keeps the conservative full fringe. */
    if (mode == WEBGL_TRIANGLES) {
        size_t triangle = 0;
        for (; triangle + 1u < triangles; triangle += 2u) {
            unsigned edge_vertices[6][2] = {
                {(unsigned) triangle * 3u,
                 (unsigned) triangle * 3u + 1u},
                {(unsigned) triangle * 3u + 1u,
                 (unsigned) triangle * 3u + 2u},
                {(unsigned) triangle * 3u + 2u,
                 (unsigned) triangle * 3u},
                {(unsigned) triangle * 3u + 3u,
                 (unsigned) triangle * 3u + 4u},
                {(unsigned) triangle * 3u + 4u,
                 (unsigned) triangle * 3u + 5u},
                {(unsigned) triangle * 3u + 5u,
                 (unsigned) triangle * 3u + 3u}
            };
            int shared_left = -1, shared_right = -1;
            for (int left = 0; left < 3 && shared_left < 0; left++) {
                for (int right = 3; right < 6; right++) {
                    const WebglGeVertex *la =
                        &vertices[edge_vertices[left][0]];
                    const WebglGeVertex *lb =
                        &vertices[edge_vertices[left][1]];
                    const WebglGeVertex *ra =
                        &vertices[edge_vertices[right][0]];
                    const WebglGeVertex *rb =
                        &vertices[edge_vertices[right][1]];
                    if ((memcmp(la, ra, sizeof(*la)) == 0
                         && memcmp(lb, rb, sizeof(*lb)) == 0)
                        || (memcmp(la, rb, sizeof(*la)) == 0
                            && memcmp(lb, ra, sizeof(*lb)) == 0)) {
                        shared_left = left;
                        shared_right = right;
                        break;
                    }
                }
            }
            for (int edge = 0; edge < 6; edge++) {
                if (edge == shared_left || edge == shared_right) continue;
                indices[out++] = (uint16_t) edge_vertices[edge][0];
                indices[out++] = (uint16_t) edge_vertices[edge][1];
            }
        }
        if (triangle < triangles) {
            unsigned a = (unsigned) triangle * 3u;
            indices[out++] = (uint16_t) a;
            indices[out++] = (uint16_t) (a + 1u);
            indices[out++] = (uint16_t) (a + 1u);
            indices[out++] = (uint16_t) (a + 2u);
            indices[out++] = (uint16_t) (a + 2u);
            indices[out++] = (uint16_t) a;
        }
        return out;
    }
    for (size_t triangle = 0; triangle < triangles; triangle++) {
        unsigned a = 0, b = 0, c = 0;
        if (mode == WEBGL_TRIANGLE_STRIP) {
            a = (unsigned) triangle;
            b = a + 1u;
            c = a + 2u;
            if ((triangle & 1u) != 0u) {
                unsigned swap = a; a = b; b = swap;
            }
        } else {
            a = 0u;
            b = (unsigned) triangle + 1u;
            c = (unsigned) triangle + 2u;
        }
        indices[out++] = (uint16_t) a;
        indices[out++] = (uint16_t) b;
        indices[out++] = (uint16_t) b;
        indices[out++] = (uint16_t) c;
        indices[out++] = (uint16_t) c;
        indices[out++] = (uint16_t) a;
    }
    return out;
}

/* A smoothed fringe cannot improve a compact instance whose complete
   projected radius is below three output pixels. At one or two pixels the
   PSP's line-coverage result changes discontinuously as moving geometry
   crosses a pixel center; retaining only the filled primitive is steadier.
   Estimate a conservative
   squared screen radius from the three transformed object axes. Comparing
   squared values keeps the per-instance decision out of PSP soft-float sqrt;
   only this explicit compact transform form takes the shortcut. Full matrices
   retain the exact AA path because they may contain perspective or shear. */
static bool webgl_ge_compact_mesh_extent(
    const WebglGeVertex *vertices, size_t count, float extent[3])
{
    if (vertices == NULL || count == 0u || extent == NULL) return false;
    extent[0] = extent[1] = extent[2] = 0.0f;
    for (size_t vertex = 0; vertex < count; vertex++) {
        float values[3] = {
            fabsf(vertices[vertex].x), fabsf(vertices[vertex].y),
            fabsf(vertices[vertex].z)
        };
        for (size_t axis = 0; axis < 3u; axis++) {
            if (!isfinite(values[axis])) return false;
            if (values[axis] > extent[axis]) extent[axis] = values[axis];
        }
    }
    return true;
}

static bool webgl_ge_compact_instance_needs_antialias(
    const WebglDecodedDraw *draw, const float instance_matrix[16],
    const float extent[3], float *projected_radius_squared)
{
    if (projected_radius_squared != NULL)
        *projected_radius_squared = -1.0f;
    if (draw == NULL || extent == NULL
        || instance_matrix == NULL
        || draw->instance_transform.source == NULL
        || draw->instance_matrix.source != NULL) return true;
    float transform[4] = {
        instance_matrix[12], instance_matrix[13], instance_matrix[14],
        instance_matrix[0]
    };
    float center[4];
    for (size_t row = 0; row < 4u; row++) {
        center[row] = draw->matrix[12u + row]
            + transform[0] * draw->matrix[row]
            + transform[1] * draw->matrix[4u + row]
            + transform[2] * draw->matrix[8u + row];
        if (!isfinite(center[row])) return true;
    }
    if (fabsf(center[3]) < 0.0001f) return true;
    float center_x = center[0] / center[3];
    float center_y = center[1] / center[3];
    float radius_pixels_squared = 0.0f;
    for (size_t axis = 0; axis < 3u; axis++) {
        float scale = transform[3] * extent[axis];
        float sample_w = center[3] + draw->matrix[axis * 4u + 3u] * scale;
        if (!isfinite(scale) || fabsf(sample_w) < 0.0001f) return true;
        float sample_x = (center[0] + draw->matrix[axis * 4u] * scale)
            / sample_w;
        float sample_y = (center[1] + draw->matrix[axis * 4u + 1u] * scale)
            / sample_w;
        float dx = (sample_x - center_x) * draw->viewport_width * 0.5f;
        float dy = (sample_y - center_y) * draw->viewport_height * 0.5f;
        float contribution_squared = dx * dx + dy * dy;
        if (!isfinite(contribution_squared)) return true;
        radius_pixels_squared += contribution_squared;
    }
    if (projected_radius_squared != NULL)
        *projected_radius_squared = radius_pixels_squared;
    return script_runtime_webgl_antialias_radius_admit(
        radius_pixels_squared);
}

/* Frees blocks retired by an earlier frame; that frame's list has
   completed (every render ends in, or fails through, sceGuSync). */
static void webgl_ge_geometry_retired_release(DomBridge *bridge)
{
    for (size_t i = 0; i < bridge->webgl_geometry_retired_count; i++) {
        budget_free(bridge->budget, bridge->webgl_geometry_retired[i]);
        bridge->webgl_geometry_retired[i] = NULL;
    }
    bridge->webgl_geometry_retired_count = 0;
}

/* Drops slot's retained block. A block the GE was told to read earlier in
   the frame being built must outlive that list, so it is retired instead of
   freed (bounded: each direct draw reserves one retirement). */
static void webgl_ge_geometry_release_slot(DomBridge *bridge, size_t slot,
                                           uint32_t *direct_slots)
{
    void *block = bridge->webgl_geometry_vertices[slot];
    bridge->webgl_geometry_vertices[slot] = NULL;
    if (block == NULL) return;
    if ((*direct_slots & (UINT32_C(1) << slot)) != 0u
        && bridge->webgl_geometry_retired_count
               < SCRIPT_WEBGL_GEOMETRY_DIRECT_DRAW_LIMIT) {
        *direct_slots &= ~(UINT32_C(1) << slot);
        bridge->webgl_geometry_retired[
            bridge->webgl_geometry_retired_count++] = block;
#ifdef TILEFINCH_PSP_VALIDATION_LOG
        webgl_direct_retired++;
#endif
        return;
    }
    budget_free(bridge->budget, block);
}

static void webgl_ge_geometry_cache_clear(DomBridge *bridge)
{
    if (bridge == NULL) return;
    for (size_t i = 0; i < SCRIPT_WEBGL_GEOMETRY_CACHE_ENTRY_LIMIT; i++) {
        budget_free(bridge->budget, bridge->webgl_geometry_vertices[i]);
        bridge->webgl_geometry_vertices[i] = NULL;
    }
    webgl_ge_geometry_retired_release(bridge);
    memset(&bridge->webgl_geometry_cache, 0,
           sizeof(bridge->webgl_geometry_cache));
}

static void webgl_ge_geometry_cache_abandon(DomBridge *bridge, size_t slot)
{
    if (bridge == NULL || slot >= SCRIPT_WEBGL_GEOMETRY_CACHE_ENTRY_LIMIT)
        return;
    ScriptWebglGeometryCacheRecord *record =
        &bridge->webgl_geometry_cache.records[slot];
    if (record->valid) {
        bridge->webgl_geometry_cache.retained_bytes -= record->bytes;
        memset(record, 0, sizeof(*record));
    }
    budget_free(bridge->budget, bridge->webgl_geometry_vertices[slot]);
    bridge->webgl_geometry_vertices[slot] = NULL;
}

/* GE vertex for material draws: lit triangles and lines carry a normal. */
typedef struct {
    float u;
    float v;
    uint32_t color;
    float nx;
    float ny;
    float nz;
    float x;
    float y;
    float z;
} WebglGeLitVertex;

/* A lit block has at most REQUIRED + 1 vertices and REQUIRED indices
   (REQUIRED = count plus a LINE_LOOP closing), so the 2 * REQUIRED + 2
   slots webgl_ge_vertex_storage_required reserves always suffice. */
_Static_assert(sizeof(WebglGeLitVertex) + sizeof(uint16_t)
                   <= 2u * sizeof(WebglGeVertex),
               "a lit vertex and its index fit two scratch slots");

static uint32_t webgl_ge_rgb(const float color[3])
{
    return (uint32_t) webgl_color_byte(color[0])
        | (uint32_t) webgl_color_byte(color[1]) << 8
        | (uint32_t) webgl_color_byte(color[2]) << 16
        | UINT32_C(0xff000000);
}

/* A material draw's lit vertices (and, for an indexed draw, its 16-bit
   indices rebased to the lowest vertex used) in one block: the form the GE
   draws and the geometry cache retains. */
typedef struct {
    WebglGeLitVertex *vertices;
    uint16_t *indices;
    size_t vertex_count;
    size_t index_count;
    size_t bytes;
    bool drawable;
} WebglGeLitBlock;

static size_t webgl_ge_lit_block_bytes(size_t vertices, size_t indices)
{
    return vertices * sizeof(WebglGeLitVertex) + indices * sizeof(uint16_t);
}

/* Reads one lit vertex; *finite is false for geometry the draw drops. */
static bool webgl_ge_lit_vertex(const WebglDecodedDraw *draw,
                                const WebglMaterial *material,
                                uint32_t index, WebglGeLitVertex *lit,
                                bool *finite)
{
    float position[4], color[4], texcoord[4], normal[4];
    static const float position_fallback[4] = {0, 0, 0, 1};
    static const float color_fallback[4] = {1, 1, 1, 1};
    static const float texcoord_fallback[4] = {0, 0, 0, 1};
    static const float normal_fallback[4] = {0, 0, 1, 0};
    if (!webgl_attribute_from_view(&draw->position, index, position,
                                   position_fallback)
        || !webgl_attribute_from_view(&draw->color, index, color,
                                      color_fallback)
        || !webgl_attribute_from_view(&draw->texcoord, index, texcoord,
                                      texcoord_fallback)
        || !webgl_attribute_from_view(&material->normal, index, normal,
                                      normal_fallback)) return false;
    bool valid = fabsf(position[3] - 1.0f) <= 0.000001f;
    for (int k = 0; k < 4; k++)
        valid = valid && isfinite(position[k]) && isfinite(color[k])
            && isfinite(texcoord[k]) && isfinite(normal[k]);
    if (valid && (material->flags & WEBGL_MATERIAL_PROGRAM) != 0u
        && !webgl_program_color(material, index, position, texcoord, color,
                                 &valid)) return false;
    *finite = valid;
    if (!valid) return true;
    float u = texcoord[0], v = texcoord[1];
    if ((material->flags & WEBGL_MATERIAL_TEXTURE_TRANSFORM) != 0u) {
        const float *m = material->texture_transform;
        u = m[0] * texcoord[0] + m[1] * texcoord[1] + m[2];
        v = m[3] * texcoord[0] + m[4] * texcoord[1] + m[5];
    }
    *lit = (WebglGeLitVertex) {
        .u = u, .v = v,
        .color = (uint32_t) webgl_color_byte(color[0] * draw->uniform[0])
            | (uint32_t) webgl_color_byte(color[1] * draw->uniform[1]) << 8
            | (uint32_t) webgl_color_byte(color[2] * draw->uniform[2]) << 16
            | (uint32_t) webgl_color_byte(color[3] * draw->uniform[3]) << 24,
        .nx = normal[0], .ny = normal[1], .nz = normal[2],
        .x = position[0], .y = position[1], .z = position[2]
    };
    return true;
}

/* The lit block's shape. An indexed draw whose indices span at most one
   vertex more than it has is drawn indexed from that span's vertices (each
   shared vertex read once); anything else is expanded per sequence, with
   LINE_LOOP's closing vertex repeated. *base is the span's first vertex. */
static bool webgl_ge_lit_layout(const WebglDecodedDraw *draw, int mode,
                                int count, uint32_t *base,
                                size_t *vertex_count, size_t *index_count)
{
    size_t closing = mode == WEBGL_LINE_LOOP && count > 1 ? 1u : 0u;
    *base = 0;
    *vertex_count = (size_t) count + closing;
    *index_count = 0;
    if (!draw->indexed || count <= 0) return true;
    size_t element = draw->index_type == WEBGL_UNSIGNED_BYTE ? 1u : 2u;
    const WebglSource *source = draw->index_source;
    if (draw->index_offset > source->length
        || (size_t) count > (source->length - draw->index_offset) / element)
        return false;
    const uint8_t *bytes = source->bytes + draw->index_offset;
    uint32_t low = UINT32_MAX, high = 0;
    for (int i = 0; i < count; i++) {
        uint32_t value = bytes[(size_t) i * element];
        if (element == 2u) {
            uint16_t wide = 0;
            memcpy(&wide, bytes + (size_t) i * 2u, sizeof(wide));
            value = wide;
        }
        if (value < low) low = value;
        if (value > high) high = value;
    }
    if ((size_t) (high - low) + 1u > (size_t) count + 1u) return true;
    *base = low;
    *vertex_count = (size_t) (high - low) + 1u;
    *index_count = (size_t) count + closing;
    return true;
}

/* Builds the draw's lit block in storage (capacity bytes, 4-byte aligned)
   in the shape webgl_ge_lit_layout gave (BASE, VERTEX_COUNT, INDEX_COUNT).
   A span vertex no index uses may hold any data; when one is not finite
   the block is rebuilt expanded so only drawn vertices decide. A drawn
   vertex that is not finite drops the draw (block->drawable false), as
   ordinary draws do. False is a malformed draw. */
static bool webgl_ge_lit_build(const WebglDecodedDraw *draw,
                               const WebglMaterial *material, int mode,
                               int count, uint32_t base, size_t vertex_count,
                               size_t index_count, void *storage,
                               size_t capacity, WebglGeLitBlock *block)
{
    *block = (WebglGeLitBlock) {0};
    if (count <= 0) return true;
    for (int attempt = 0; attempt < 2; attempt++) {
        size_t bytes = webgl_ge_lit_block_bytes(vertex_count, index_count);
        if (bytes > capacity) return false;
        WebglGeLitVertex *lit = (WebglGeLitVertex *) storage;
        uint16_t *indices = (uint16_t *) (void *) (lit + vertex_count);
        bool finite = true;
        size_t drawn = index_count != 0u ? vertex_count : (size_t) count;
        for (size_t i = 0; i < drawn && finite; i++) {
            uint32_t index = 0;
            if (index_count != 0u) index = base + (uint32_t) i;
            else if (!webgl_draw_vertex_index(draw, (uint32_t) i, &index))
                return false;
            if (!webgl_ge_lit_vertex(draw, material, index, &lit[i],
                                     &finite)) return false;
        }
        /* The span may have been recalled by the index buffer's
           JS-supplied identity rather than scanned from these bytes, so
           every index is checked against it; one outside it expands the
           draw, as a non-finite span vertex does. */
        if (finite && index_count != 0u) {
            for (int i = 0; i < count && finite; i++) {
                uint32_t index = 0;
                if (!webgl_draw_vertex_index(draw, (uint32_t) i, &index))
                    return false;
                finite = script_runtime_webgl_lit_span_index(
                    base, (uint32_t) vertex_count, index, &indices[i]);
            }
        }
        if (!finite && index_count != 0u) {
            vertex_count = (size_t) count
                + (mode == WEBGL_LINE_LOOP && count > 1 ? 1u : 0u);
            index_count = 0;
            continue;
        }
        if (!finite) { block->bytes = bytes; return true; }
        if (index_count != 0u) {
            if (index_count > (size_t) count) indices[count] = indices[0];
        } else if (vertex_count > (size_t) count) {
            lit[count] = lit[0];
        }
        *block = (WebglGeLitBlock) {
            .vertices = lit,
            .indices = index_count != 0u ? indices : NULL,
            .vertex_count = vertex_count, .index_count = index_count,
            .bytes = bytes, .drawable = true
        };
        return true;
    }
    return false;
}

/* The geometry-cache signature of a material draw's lit block: the
   ordinary draw signature, a material tag with the flags that shape lit
   vertices, the texture transform, and the normal view and its source
   identity. False when an input has no stable identity. */
static bool webgl_ge_lit_signature(const uint8_t *command,
                                   const uint8_t *record,
                                   const WebglMaterial *material,
                                   ScriptWebglGeometryCacheSignature *signature)
{
    size_t out = 0;
    if (record == NULL
        || (material->flags & WEBGL_MATERIAL_PROGRAM) != 0u
        || !webgl_ge_stable_signature(command, signature, &out)
        || out + 14u > SCRIPT_WEBGL_GEOMETRY_CACHE_SIGNATURE_WORDS)
        return false;
    signature->words[out++] = UINT32_C(0x80000000)
        | (material->flags & (WEBGL_MATERIAL_LIGHTING
                              | WEBGL_MATERIAL_TEXTURE_TRANSFORM));
    for (size_t at = 0; at < 6u; at++) {
        uint32_t bits = 0;
        if ((material->flags & WEBGL_MATERIAL_TEXTURE_TRANSFORM) != 0u)
            memcpy(&bits, &material->texture_transform[at], sizeof(bits));
        signature->words[out++] = bits;
    }
    for (size_t at = 59u; at < 64u; at++)
        signature->words[out++] = webgl_wire_u32(record, at);
    int32_t id = webgl_wire_i32(record, WEBGL_MATERIAL_NORMAL_IDENTITY_WORD);
    int32_t generation = webgl_wire_i32(
        record, WEBGL_MATERIAL_NORMAL_IDENTITY_WORD + 1u);
    if (material->normal.source != NULL && (id <= 0 || generation <= 0))
        return false;
    signature->words[out++] = (uint32_t) id;
    signature->words[out++] = (uint32_t) generation;
    return true;
}

/* Emit one material draw. Lighting, fog and the alpha test are GE state
   (MODEL = model-view, VIEW = identity, PROJECTION = projection), so
   lit triangles and lines need no per-vertex CPU math beyond the lit
   block, which the caller builds or takes from the geometry cache. Points
   become through-mode sprites projected on the CPU (on the VFPU on the
   PSP) with the host raster's own vertex decode, so their size and
   position match it exactly. The caller has applied texture, blend, depth
   and cull state. */
static bool webgl_ge_material_points(const WebglDecodedDraw *draw,
                                     const WebglMaterial *material,
                                     int count, const WebglTexture *texture,
                                     int height, WebglGeVertex *storage,
                                     size_t slots, size_t *used)
{
    *used = 0;
    if (count <= 0) return true;
    webgl_ge_list_make_room();
    if ((size_t) count * 2u > slots) return false;
    WebglGeVertex *sprites = storage;
    size_t emitted = 0;
    bool coord = (material->flags & WEBGL_MATERIAL_POINT_COORD) != 0u;
    bool flip = (material->flags & WEBGL_MATERIAL_POINT_COORD_FLIP) != 0u;
    const float *m = material->texture_transform;
    bool transform = (material->flags
                      & WEBGL_MATERIAL_TEXTURE_TRANSFORM) != 0u;
    float tw = texture != NULL ? (float) texture->width : 1.0f;
    float th = texture != NULL ? (float) texture->height : 1.0f;
    float corner_u[2], corner_v[2];
    for (int corner = 0; corner < 2; corner++) {
        float s = (float) corner, t = flip ? 1.0f - s : s;
        float u = s, v = t;
        if (transform) {
            u = m[0] * s + m[1] * t + m[2];
            v = m[3] * s + m[4] * t + m[5];
        }
        corner_u[corner] = coord ? u * tw : 0.0f;
        corner_v[corner] = coord ? v * th : 0.0f;
    }
    bool unlit = (material->flags & WEBGL_MATERIAL_LIGHTING) == 0u;
    WebglPointTransform point_transform;
    if (unlit) webgl_point_transform_begin(draw, &point_transform);
    bool decoded = true;
    for (int i = 0; i < count; i++) {
        WebglVertex point;
        if (!webgl_decode_vertex(draw, (uint32_t) i, height,
                                 unlit ? &point_transform : NULL, &point)) {
            decoded = false;
            break;
        }
        if (!point.geometry_valid) continue;
        float color[4] = {point.red, point.green, point.blue, point.alpha};
        if ((material->flags & WEBGL_MATERIAL_FOG) != 0u)
            (void) webgl_material_shade(material, point.specular,
                                        point.fog, color);
        uint32_t packed = (uint32_t) webgl_channel_byte(color[0] + 0.5f)
            | (uint32_t) webgl_channel_byte(color[1] + 0.5f) << 8
            | (uint32_t) webgl_channel_byte(color[2] + 0.5f) << 16
            | (uint32_t) webgl_channel_byte(color[3] + 0.5f) << 24;
        float half = point.point_size * 0.5f;
        float depth = (1.0f - point.z) * 65535.0f;
        /* Without gl_PointCoord both corners carry the point's own
           texcoord (already transformed), so the sprite takes that one
           texel, as the host raster does. */
        float point_u = point.u * tw, point_v = point.v * th;
        for (int corner = 0; corner < 2; corner++) {
            sprites[emitted++] = (WebglGeVertex) {
                .u = coord ? corner_u[corner] : point_u,
                .v = coord ? corner_v[corner] : point_v,
                .color = packed,
                .x = point.x + (corner ? half : -half),
                .y = point.y + (corner ? half : -half),
                .z = depth
            };
        }
    }
    if (unlit) webgl_point_transform_end(&point_transform);
    if (!decoded) return false;
    if (emitted == 0u) return true;
    if ((material->flags & WEBGL_MATERIAL_ALPHA_TEST) != 0u) {
        sceGuEnable(GU_ALPHA_TEST);
        sceGuAlphaFunc(GU_GEQUAL, (int) webgl_color_byte(
            material->alpha_reference), 0xff);
    }
    sceKernelDcacheWritebackRange(sprites, emitted * sizeof(*sprites));
    sceGuDrawArray(GU_SPRITES, GU_TEXTURE_32BITF | GU_COLOR_8888
                   | GU_VERTEX_32BITF | GU_TRANSFORM_2D,
                   (int) emitted, NULL, sprites);
    sceGuDisable(GU_ALPHA_TEST);
    *used = (size_t) count * 2u;
    return true;
}

static void webgl_ge_material_draw(const WebglMaterial *material, int mode,
                                   const WebglGeLitBlock *block)
{
    webgl_ge_list_make_room();
    if (!block->drawable || block->vertex_count == 0u) return;
    if ((material->flags & WEBGL_MATERIAL_LIGHTING) != 0u) {
        sceGuEnable(GU_LIGHTING);
        for (uint32_t light = 0; light < WEBGL_MATERIAL_LIGHTS; light++) {
            if (light >= material->light_count) {
                sceGuDisable(GU_LIGHT0 + (int) light);
                continue;
            }
            const WebglMaterialLight *entry = &material->lights[light];
            ScePspFVector3 vector = {
                entry->vector[0], entry->vector[1], entry->vector[2]
            };
            bool specular = (material->flags & WEBGL_MATERIAL_SPECULAR) != 0u;
            sceGuEnable(GU_LIGHT0 + (int) light);
            sceGuLight((int) light,
                       entry->type == 1 ? GU_DIRECTIONAL : GU_POINTLIGHT,
                       specular ? GU_DIFFUSE_AND_SPECULAR : GU_DIFFUSE,
                       &vector);
            sceGuLightColor((int) light, GU_AMBIENT, 0u);
            sceGuLightColor((int) light, GU_DIFFUSE,
                            webgl_ge_rgb(entry->diffuse));
            sceGuLightColor((int) light, GU_SPECULAR,
                            webgl_ge_rgb(entry->specular));
            sceGuLightAtt((int) light, entry->attenuation[0],
                          entry->attenuation[1], entry->attenuation[2]);
        }
        sceGuAmbient(webgl_ge_rgb(material->ambient));
        sceGuColorMaterial(GU_AMBIENT | GU_DIFFUSE);
        sceGuModelColor(webgl_ge_rgb(material->emissive), UINT32_C(0xffffffff),
                        UINT32_C(0xffffffff), webgl_ge_rgb(material->specular));
        sceGuSpecular(material->shininess);
        sceGuLightMode((material->flags & WEBGL_MATERIAL_SPECULAR) != 0u
                       ? GU_SEPARATE_SPECULAR_COLOR : GU_SINGLE_COLOR);
    }
    if ((material->flags & WEBGL_MATERIAL_FOG) != 0u) {
        sceGuFog(material->fog_near, material->fog_far,
                 webgl_ge_rgb(material->fog_color));
        sceGuEnable(GU_FOG);
    }
    if ((material->flags & WEBGL_MATERIAL_ALPHA_TEST) != 0u) {
        sceGuEnable(GU_ALPHA_TEST);
        sceGuAlphaFunc(GU_GEQUAL, (int) webgl_color_byte(
            material->alpha_reference), 0xff);
    }
    ScePspFMatrix4 model = webgl_ge_identity;
    if ((material->flags & WEBGL_MATERIAL_SPLIT) != 0u)
        memcpy(&model, material->model_view, sizeof(model));
    sceGumMatrixMode(GU_MODEL);
    sceGumLoadMatrix(&model);
    bool indexed = block->index_count != 0u;
    sceGumDrawArray(webgl_ge_primitive(mode),
                    GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_NORMAL_32BITF
                        | GU_VERTEX_32BITF | GU_TRANSFORM_3D
                        | (indexed ? GU_INDEX_16BIT : 0),
                    (int) (indexed ? block->index_count : block->vertex_count),
                    indexed ? (const void *) block->indices : NULL,
                    block->vertices);
    sceGuDisable(GU_LIGHTING);
    sceGuDisable(GU_FOG);
    sceGuDisable(GU_ALPHA_TEST);
}

/* A lit triangle or line draw: its lit block comes from the geometry
   cache while the signature's inputs are unchanged (drawn from the
   retained block when this frame may, else copied to scratch), or is
   built in scratch and retained on its second sighting, the ordinary
   draws' admission rule. *used is the scratch slots consumed. */
static bool webgl_ge_material_lit(
    DomBridge *bridge, int64_t canvas_handle, const uint8_t *command,
    const uint8_t *record, const WebglDecodedDraw *draw,
    const WebglMaterial *material, int mode, int count,
    WebglGeVertex *storage, size_t slots,
    const size_t previous_cache_bytes[SCRIPT_WEBGL_GEOMETRY_CACHE_ENTRY_LIMIT],
    uint32_t *direct_slots, size_t *direct_draws, size_t *used)
{
    *used = 0;
    if (count <= 0) return true;
    size_t capacity = slots * sizeof(WebglGeVertex);
    uint32_t base = 0;
    size_t vertex_count = 0, index_count = 0;
    /* A recurring draw recalls the index span validated when its record
       was admitted instead of scanning every index again. */
    ScriptWebglGeometryCacheSignature signature;
    bool signed_draw = webgl_ge_lit_signature(command, record, material,
                                              &signature);
    uint32_t known_vertices = 0, known_indices = 0;
    bool known = signed_draw && script_runtime_webgl_geometry_cache_lit_layout(
        &bridge->webgl_geometry_cache, bridge->webgl_realm_epoch_high,
        bridge->webgl_realm_epoch_low, canvas_handle, &signature, &base,
        &known_vertices, &known_indices);
    if (known) {
        vertex_count = known_vertices;
        index_count = known_indices;
    } else if (!webgl_ge_lit_layout(draw, mode, count, &base, &vertex_count,
                                    &index_count)) return false;
    size_t predicted = webgl_ge_lit_block_bytes(vertex_count, index_count);
    size_t slot = 0;
    bool cacheable = false, hit = false, reset = false, promote = false;
    if (signed_draw
        && script_runtime_webgl_geometry_cache_admit(
            &bridge->webgl_geometry_cache, bridge->webgl_realm_epoch_high,
            bridge->webgl_realm_epoch_low, canvas_handle, &signature,
            predicted, &slot, &hit, &reset)) {
        cacheable = true;
        if (!known)
            script_runtime_webgl_geometry_cache_set_lit_layout(
                &bridge->webgl_geometry_cache, slot, base,
                (uint32_t) vertex_count, (uint32_t) index_count);
        for (size_t other = 0;
             other < SCRIPT_WEBGL_GEOMETRY_CACHE_ENTRY_LIMIT; other++) {
            if (reset || !bridge->webgl_geometry_cache.records[other].valid)
                webgl_ge_geometry_release_slot(bridge, other, direct_slots);
        }
    }
    uint32_t bit = UINT32_C(1) << slot;
    void *retained = cacheable ? bridge->webgl_geometry_vertices[slot] : NULL;
    WebglGeLitBlock block = {0};
    if (cacheable && hit && retained != NULL) {
        /* Drawing from the retained block defers its free past this list
           (webgl_ge_geometry_release_slot); a slot already drawn direct
           this frame adds no further retirement. */
        bool direct = (*direct_slots & bit) != 0u
            || *direct_draws < SCRIPT_WEBGL_GEOMETRY_DIRECT_DRAW_LIMIT;
        void *source = retained;
        if (direct) {
            if ((*direct_slots & bit) == 0u) {
                *direct_slots |= bit;
                (*direct_draws)++;
            }
#ifdef TILEFINCH_PSP_VALIDATION_LOG
            webgl_direct_draws++;
#endif
        } else {
            if (predicted > capacity) return false;
            memcpy(storage, retained, predicted);
            sceKernelDcacheWritebackRange(storage, predicted);
            source = storage;
            *used = (predicted + sizeof(WebglGeVertex) - 1u)
                / sizeof(WebglGeVertex);
        }
        WebglGeLitVertex *vertices = (WebglGeLitVertex *) source;
        block = (WebglGeLitBlock) {
            .vertices = vertices,
            .indices = index_count != 0u
                ? (uint16_t *) (void *) (vertices + vertex_count) : NULL,
            .vertex_count = vertex_count, .index_count = index_count,
            .bytes = predicted, .drawable = true
        };
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
        webgl_native_metrics.geometry_cache_hit_vertices += (size_t) count;
#endif
    } else {
        if (cacheable) {
            bool reuse_equal_block = !hit && retained != NULL
                && previous_cache_bytes[slot] == predicted
                && (*direct_slots & bit) == 0u;
            promote = hit || reuse_equal_block;
            if (!reuse_equal_block)
                webgl_ge_geometry_release_slot(bridge, slot, direct_slots);
        }
        if (!webgl_ge_lit_build(draw, material, mode, count, base,
                                vertex_count, index_count, storage,
                                capacity, &block)) return false;
        *used = (block.bytes + sizeof(WebglGeVertex) - 1u)
            / sizeof(WebglGeVertex);
        if (block.drawable)
            sceKernelDcacheWritebackRange(storage, block.bytes);
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
        if (cacheable) webgl_native_metrics.geometry_cache_misses++;
#endif
        /* A block built in another shape than the recorded layout (an
           expanded fallback can match its size) is never retained, and its
           record is dropped so the next sighting scans afresh. */
        bool layout_kept = block.bytes == predicted
            && block.index_count == index_count;
        if (cacheable && promote && block.drawable && layout_kept) {
            void *kept = bridge->webgl_geometry_vertices[slot];
            if (kept == NULL) kept = budget_malloc_category(
                bridge->budget, BUDGET_CATEGORY_RENDER, predicted);
            if (kept != NULL) {
                memcpy(kept, storage, predicted);
                sceKernelDcacheWritebackRange(kept, predicted);
                bridge->webgl_geometry_vertices[slot] = kept;
            } else webgl_ge_geometry_cache_abandon(bridge, slot);
        } else if (cacheable && (!block.drawable || !layout_kept)) {
            webgl_ge_geometry_cache_abandon(bridge, slot);
        }
    }
    webgl_ge_material_draw(material, mode, &block);
    return true;
}

#if defined(__PSP__)
/* The GE code for a factor word in one operand (pspgu.h sceGuBlendFunc).
   The colour codes name the other operand's colour: code 0 is the drawing
   buffer's colour as a source factor (DST_COLOR) and the fragment's as a
   destination factor (SRC_COLOR). ZERO, ONE and fixed colours are GU_FIX
   with *FIX set. -1 when the operand cannot weigh by FACTOR. */
static int webgl_ge_blend_factor(int factor, bool source, unsigned int *fix)
{
    *fix = 0;
    if (!webgl_blend_factor_valid(factor, source)) return -1;
    switch (factor) {
    case WEBGL_ZERO: return GU_FIX;
    case WEBGL_ONE: *fix = 0x00ffffffu; return GU_FIX;
    case WEBGL_SRC_ALPHA: return GU_SRC_ALPHA;
    case WEBGL_ONE_MINUS_SRC_ALPHA: return GU_ONE_MINUS_SRC_ALPHA;
    case WEBGL_DST_COLOR: case WEBGL_SRC_COLOR: return GU_OTHER_COLOR;
    case WEBGL_ONE_MINUS_DST_COLOR: case WEBGL_ONE_MINUS_SRC_COLOR:
        return GU_ONE_MINUS_OTHER_COLOR;
    default:
        *fix = (unsigned int) factor & 0x00ffffffu;
        return GU_FIX;
    }
}
#endif

static bool webgl_render_ge(DomBridge *bridge,
                            int64_t canvas_handle,
                            uint8_t *surface,
                            uint16_t *depth,
                            int width, int height,
                            const uint8_t *commands, size_t command_count,
                            const WebglSource *sources, size_t source_count,
                            const WebglTexture *textures, size_t texture_count,
                            bool antialias, bool preserve_drawing_buffer,
                            const uint8_t *materials, size_t material_count,
                            bool *native_authoritative)
{
    if (native_authoritative != NULL) *native_authoritative = false;
    if (bridge == NULL || bridge->budget == NULL) return false;
    /* Any EDRAM color write invalidates a deferred page publication that
       still points at the previous WebGL frame. */
    image_canvas_native_serial_advance();
    Budget *budget = bridge->budget;
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
    uint64_t total_started = (uint64_t) sceKernelGetSystemTimeWide();
#endif
    if (!psp_media_present_ge_context_acquire()
        || !psp_media_present_ge_context_idle()) return false;
    /* A failure here is a failed flush, as for the vertex scratch below:
       the context is lost and the page keeps running. */
    webgl_ge_list = ge_scratch_acquire(
        &webgl_ge_list_scratch, &webgl_ge_list_ops, WEBGL_GE_LIST_BYTES);
    if (webgl_ge_list == NULL) return false;
    webgl_ge_list_owner = bridge;
    webgl_ge_geometry_retired_release(bridge);
    size_t ge_vertex_capacity = 0, validity_capacity = 0;
    size_t edge_index_capacity = 0, instance_capacity = 0;
    if (!webgl_ge_vertex_storage_required(
            commands, command_count, antialias, &ge_vertex_capacity,
            &validity_capacity, &edge_index_capacity,
            &instance_capacity)) return false;
    size_t temporal_vertex_capacity = antialias
        ? (edge_index_capacity < WEBGL_GE_TAA_VERTEX_LIMIT
            ? edge_index_capacity : WEBGL_GE_TAA_VERTEX_LIMIT) : 0u;
    if (temporal_vertex_capacity > SIZE_MAX - ge_vertex_capacity)
        return false;
    size_t scratch_vertex_capacity = ge_vertex_capacity
        + temporal_vertex_capacity;
    size_t scratch_bytes = scratch_vertex_capacity * sizeof(WebglGeVertex)
        + instance_capacity * 20u * sizeof(float)
        + edge_index_capacity * sizeof(uint16_t)
        + instance_capacity * sizeof(uint16_t) + validity_capacity;
    if (scratch_bytes == 0u) scratch_bytes = 1u;
    WebglGeVertex *scratch = budget_malloc_category(
        budget, BUDGET_CATEGORY_RENDER, scratch_bytes);
    if (scratch == NULL) return false;
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
    webgl_native_metrics.scratch_bytes += scratch_bytes;
    if (scratch_bytes > webgl_native_metrics.maximum_scratch_bytes)
        webgl_native_metrics.maximum_scratch_bytes = scratch_bytes;
#endif
    WebglGeVertex *temporal_vertices = scratch + ge_vertex_capacity;
    float *instance_matrices = (float *) (
        scratch + scratch_vertex_capacity);
    /* One distinct tint per colored slice, and each instance's slice. */
    float *slice_tints = instance_matrices + instance_capacity * 16u;
    uint16_t *edge_indices = (uint16_t *) (
        slice_tints + instance_capacity * 4u);
    uint16_t *instance_slices = edge_indices + edge_index_capacity;
    uint8_t *vertex_validity = (uint8_t *) (
        instance_slices + instance_capacity);
    void *edram = sceGeEdramGetAddr();
    if (edram == NULL) { budget_free(budget, scratch); return false; }
    uint8_t *color_target = (uint8_t *) edram + WEBGL_GE_COLOR_OFFSET;
    size_t color_cache_bytes = ((size_t) (height - 1)
        * PSP_DISPLAY_STRIDE + (size_t) width) * sizeof(uint32_t);
    size_t depth_cache_bytes = ((size_t) (height - 1)
        * PSP_DISPLAY_STRIDE + (size_t) width) * sizeof(uint16_t);
    unsigned initial_clear = webgl_ge_initial_full_clear_mask(
        commands, command_count);
    uint32_t display_content_epoch = psp_display_edram_content_epoch();
    bool same_surface = webgl_ge_surface_owner.valid
        && webgl_ge_surface_owner.display_epoch == display_content_epoch
        && webgl_ge_surface_owner.realm_epoch_high
               == bridge->webgl_realm_epoch_high
        && webgl_ge_surface_owner.realm_epoch_low
               == bridge->webgl_realm_epoch_low
        && webgl_ge_surface_owner.canvas_handle == canvas_handle
        && webgl_ge_surface_owner.width == width
        && webgl_ge_surface_owner.height == height;
    if (webgl_ge_surface_owner.valid && !same_surface) {
        if (webgl_ge_surface_owner.display_epoch == display_content_epoch
            && webgl_ge_surface_owner.realm_epoch_high
                   == bridge->webgl_realm_epoch_high
            && webgl_ge_surface_owner.realm_epoch_low
                   == bridge->webgl_realm_epoch_low) {
            lxb_dom_node_t *prior = webgl_resolve_canvas(
                bridge, webgl_ge_surface_owner.canvas_handle);
            if (prior != NULL) (void) images_materialize_canvas_native_surface(
                bridge->images, prior);
        }
        memset(&webgl_ge_surface_owner, 0,
               sizeof(webgl_ge_surface_owner));
    }
    if ((initial_clear & WEBGL_COLOR_BUFFER_BIT) == 0u && !same_surface) {
        for (int y = 0; y < height; y++) memcpy(
            color_target + (size_t) y * PSP_DISPLAY_STRIDE * 4u,
            surface + (size_t) y * (size_t) width * 4u,
            (size_t) width * 4u);
        sceKernelDcacheWritebackRange(
            color_target, color_cache_bytes);
    }
    if (depth != NULL
        && (initial_clear & WEBGL_DEPTH_BUFFER_BIT) == 0u
        && !same_surface) {
        uint8_t *depth_target = (uint8_t *) edram + WEBGL_GE_DEPTH_OFFSET;
        for (int y = 0; y < height; y++) memcpy(
            depth_target + (size_t) y * PSP_DISPLAY_STRIDE * sizeof(uint16_t),
            depth + (size_t) y * (size_t) width,
            (size_t) width * sizeof(uint16_t));
        sceKernelDcacheWritebackRange(
            depth_target, depth_cache_bytes);
    }
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
    uint64_t seeded = (uint64_t) sceKernelGetSystemTimeWide();
#endif
    bool cache_owner_reset = false;
    if (webgl_ge_display_content_epoch != display_content_epoch) {
        webgl_ge_display_content_epoch = display_content_epoch;
        webgl_ge_texture_owner.valid = false;
    }
    if (!script_runtime_webgl_cache_admit(
            &webgl_ge_texture_owner,
            bridge->webgl_realm_epoch_high,
            bridge->webgl_realm_epoch_low,
            canvas_handle, &cache_owner_reset)) {
        budget_free(budget, scratch); return false;
    }
    if (cache_owner_reset) {
        memset(&webgl_ge_texture_cache, 0, sizeof(webgl_ge_texture_cache));
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
        webgl_native_metrics.texture_cache_owner_resets++;
#endif
    }
    void *texture_addresses[WEBGL_TEXTURE_LIMIT] = {0};
    unsigned texture_strides[WEBGL_TEXTURE_LIMIT] = {0};
    unsigned texture_heights[WEBGL_TEXTURE_LIMIT] = {0};
    size_t texture_capacity =
        PSP_DISPLAY_EDRAM_BYTES - WEBGL_GE_TEXTURE_OFFSET;
    ScriptWebglTextureKey texture_keys[WEBGL_TEXTURE_LIMIT];
    size_t texture_slots[WEBGL_TEXTURE_LIMIT];
    bool texture_uploads[WEBGL_TEXTURE_LIMIT];
    for (size_t i = 0; i < texture_count; i++) {
        texture_keys[i] = (ScriptWebglTextureKey) {
            .identifier = textures[i].identifier,
            .generation = textures[i].generation,
            .width = textures[i].width,
            .height = textures[i].height,
            .bytes = (size_t) webgl_ge_texture_stride(
                         (unsigned) textures[i].width)
                * webgl_power_of_two((unsigned) textures[i].height) * 4u
        };
    }
    /* Textures a frame keeps using stay resident; only new ones are
       uploaded, into gaps left by the least recently used (NB-07). */
    bool texture_repacked = false;
    if (!script_runtime_webgl_texture_cache_place(
            &webgl_ge_texture_cache, texture_capacity, texture_keys,
            texture_count, texture_slots, texture_uploads,
            &texture_repacked)) {
        budget_free(budget, scratch); return false;
    }
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
    if (texture_repacked) webgl_native_metrics.texture_cache_capacity_resets++;
#else
    (void) texture_repacked;
#endif
    webgl_ge_texture_owner.cached_entries = 0;
    webgl_ge_texture_owner.cached_bytes = 0;
    for (size_t entry = 0; entry < WEBGL_TEXTURE_LIMIT; entry++) {
        if (!webgl_ge_texture_cache.entries[entry].valid) continue;
        webgl_ge_texture_owner.cached_entries++;
        webgl_ge_texture_owner.cached_bytes +=
            webgl_ge_texture_cache.entries[entry].key.bytes;
    }
    for (size_t i = 0; i < texture_count; i++) {
        unsigned stride = webgl_ge_texture_stride((unsigned) textures[i].width);
        unsigned padded_height = webgl_power_of_two((unsigned) textures[i].height);
        const ScriptWebglTextureCacheEntry *entry =
            &webgl_ge_texture_cache.entries[texture_slots[i]];
        uint8_t *destination = (uint8_t *) edram
            + WEBGL_GE_TEXTURE_OFFSET + entry->offset;
        if (texture_uploads[i]) {
            size_t bytes = entry->key.bytes;
            /* Padding repeats the edge texel and the last row, so clamped
               sampling at a non-power-of-two edge matches the texture
               instead of fading into zero-filled padding. */
            size_t width = (size_t) textures[i].width;
            for (int y = 0; y < textures[i].height; y++) {
                uint8_t *row = destination + (size_t) y * stride * 4u;
                memcpy(row, sources[textures[i].source].bytes
                                + (size_t) y * width * 4u, width * 4u);
                for (size_t x = width; x < stride; x++)
                    memcpy(row + x * 4u, row + (width - 1u) * 4u, 4u);
            }
            for (unsigned y = (unsigned) textures[i].height;
                 y < padded_height; y++) {
                memcpy(destination + (size_t) y * stride * 4u,
                       destination
                           + (size_t) (textures[i].height - 1) * stride * 4u,
                       (size_t) stride * 4u);
            }
            sceKernelDcacheWritebackRange(destination, bytes);
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
            webgl_native_metrics.texture_upload_bytes += bytes;
#endif
        }
        texture_addresses[i] = destination;
        texture_strides[i] = stride;
        texture_heights[i] = padded_height;
    }
    sceGuStart(GU_DIRECT, (void *) ((uintptr_t) webgl_ge_list
                                    | WEBGL_GE_UNCACHED));
    /* sceGuDrawBuffer, not sceGuDrawBufferList: PSPSDK's sceGuClear builds
       its fill from the format sceGuDrawBuffer records. Left at the default
       5551, a clear writes stencil << 31 and the alpha byte reads back 0x80
       instead of the 0xff an alpha:false context requires (found on a
       PSP-3000 with readPixels). The depth buffer is set explicitly next. */
    sceGuDrawBuffer(GU_PSM_8888,
                    (void *) (uintptr_t) WEBGL_GE_COLOR_OFFSET,
                    PSP_DISPLAY_STRIDE);
    sceGuDepthBuffer((void *) (uintptr_t) WEBGL_GE_DEPTH_OFFSET,
                     PSP_DISPLAY_STRIDE);
    sceGuOffset(2048 - width / 2, 2048 - height / 2);
    sceGuViewport(2048, 2048, width, height);
    sceGuScissor(0, 0, width, height); sceGuEnable(GU_SCISSOR_TEST);
    sceGuDisable(GU_LIGHTING); sceGuDisable(GU_ALPHA_TEST);
    sceGuDisable(GU_CULL_FACE); sceGuDisable(GU_DEPTH_TEST);
    sceGuDisable(GU_BLEND); sceGuDisable(GU_TEXTURE_2D);
    sceGuShadeModel(GU_SMOOTH);
    /* The bounded context advertises alpha:false. On a 8888 GE target the
       alpha byte is also the stencil plane. Seed it to opaque on clears, then
       mask alpha writes from ordinary draws. This makes the resolved surface
       directly copyable while preserving its required 0xff alpha byte. */
    sceGuClearStencil(0xffu);
    sceGuPixelMask(UINT32_C(0xff000000));
    size_t vertex_cursor = 0, edge_index_cursor = 0;
    /* Cache slots this list draws from directly (see below). */
    uint32_t direct_slots = 0;
    size_t direct_draws = 0;
    size_t antialias_draws_used = 0;
    size_t temporal_vertex_cursor = 0, temporal_draws_used = 0;
    float temporal_frame_matrix[16] = {0};
    bool temporal_frame_matrix_valid = false;
    bool temporal_history_available = antialias && same_surface
        && webgl_ge_surface_owner.temporal_matrix_valid
        && (initial_clear & WEBGL_COLOR_BUFFER_BIT) != 0u;
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
    size_t frame_antialias_draws = 0;
    size_t frame_antialias_edge_indices = 0;
    uint64_t frame_decode_us = 0, frame_cache_us = 0;
    uint64_t frame_vertex_us = 0, frame_state_us = 0;
    uint64_t frame_instance_matrix_us = 0, frame_instance_color_us = 0;
    uint64_t frame_emit_us = 0, frame_antialias_us = 0;
    uint64_t frame_writeback_us = 0, frame_finalize_us = 0;
    size_t frame_commands = 0, frame_draw_calls = 0;
    size_t frame_matrix_loads = 0, frame_matrix_loads_avoided = 0;
    size_t frame_state_changes = 0, frame_state_changes_avoided = 0;
#endif
    bool projection_valid = false, view_identity_loaded = false;
    bool viewport_valid = false;
    float loaded_projection[16] = {0};
    int loaded_viewport_x = 0, loaded_viewport_y = 0;
    int loaded_viewport_width = 0, loaded_viewport_height = 0;
    for (size_t ci = 0; ci < command_count; ci++) {
        webgl_ge_list_make_room();
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
        uint64_t decode_started = (uint64_t) sceKernelGetSystemTimeWide();
        frame_commands++;
#endif
        const uint8_t *command = commands
            + ci * WEBGL_COMMAND_WORDS * sizeof(uint32_t);
        int kind = 0;
        if (!webgl_integer_in_range(webgl_wire_i32(command, 0u), 0, 1, &kind)) {
            sceGuFinish(); sceGuSync(0, 0); budget_free(budget, scratch);
            return false;
        }
        int scissor_enabled = 0;
        if (!webgl_integer_in_range(webgl_wire_i32(command, 39u), 0, 1,
                                  &scissor_enabled)) {
            sceGuFinish(); sceGuSync(0, 0); budget_free(budget, scratch);
            return false;
        }
        if (scissor_enabled) {
            int left = 0, bottom = 0, scissor_width = 0, scissor_height = 0;
            if (!webgl_integer_in_range(webgl_wire_i32(command, 40u), INT_MIN,
                                      INT_MAX, &left)
                || !webgl_integer_in_range(webgl_wire_i32(command, 41u), INT_MIN,
                                         INT_MAX, &bottom)
                || !webgl_integer_in_range(webgl_wire_i32(command, 42u), 0,
                                         INT_MAX, &scissor_width)
                || !webgl_integer_in_range(webgl_wire_i32(command, 43u), 0,
                                         INT_MAX, &scissor_height)) {
                sceGuFinish(); sceGuSync(0, 0); budget_free(budget, scratch);
                return false;
            }
            int64_t right = (int64_t) left + scissor_width;
            int64_t top = (int64_t) height - bottom - scissor_height;
            int64_t lower = (int64_t) height - bottom;
            if (left < 0) left = 0;
            if (left > width) left = width;
            if (right < 0) right = 0;
            if (right > width) right = width;
            if (top < 0) top = 0;
            if (top > height) top = height;
            if (lower < 0) lower = 0;
            if (lower > height) lower = height;
            int64_t clipped_width = right - left;
            int64_t clipped_height = lower - top;
            if (clipped_width <= 0 || clipped_height <= 0) continue;
            sceGuScissor(left, (int) top, (int) clipped_width,
                         (int) clipped_height);
        } else sceGuScissor(0, 0, width, height);
        if (kind == 0) {
            int mask = 0;
            if (!webgl_integer_in_range(webgl_wire_i32(command, 1u), 0,
                                      INT_MAX, &mask)) continue;
            uint32_t color = 0;
            for (unsigned component = 0; component < 4; component++) {
                float value = webgl_wire_float(command, 2u + component);
                if (!isfinite(value)) value = 0;
                color |= (uint32_t) webgl_color_byte(value)
                      << (component * 8u);
            }
            float raw_depth = webgl_wire_float(command, 6u);
            if (!isfinite(raw_depth)) raw_depth = 1.0;
            if (raw_depth < 0.0) raw_depth = 0.0;
            if (raw_depth > 1.0) raw_depth = 1.0;
            sceGuClearColor(color);
            sceGuClearDepth((unsigned) ((1.0f - raw_depth) * 65535.0f + 0.5f));
            unsigned bits = 0;
            if (mask & WEBGL_COLOR_BUFFER_BIT) {
                /* Temporarily admit alpha/stencil for this clear. Geometry
                   resumes with alpha masked immediately afterward. */
                sceGuPixelMask(0u);
                sceGuClearStencil(0xffu);
                bits |= GU_COLOR_BUFFER_BIT | GU_STENCIL_BUFFER_BIT;
            }
            if (mask & WEBGL_DEPTH_BUFFER_BIT) bits |= GU_DEPTH_BUFFER_BIT;
            if (bits != 0) sceGuClear(bits);
            if (mask & WEBGL_COLOR_BUFFER_BIT)
                sceGuPixelMask(UINT32_C(0xff000000));
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
            frame_decode_us += (uint64_t) sceKernelGetSystemTimeWide()
                - decode_started;
#endif
            continue;
        }
        int mode = 0, count = 0, texture_index = 0;
        if (!webgl_integer_in_range(webgl_wire_i32(command, 1u), 0, 6, &mode)
            || !webgl_integer_in_range(webgl_wire_i32(command, 3u), 0,
                                     WEBGL_VERTEX_LIMIT, &count)
            || !webgl_integer_in_range(webgl_wire_i32(command, 26u), -1,
                                     (int) texture_count - 1,
                                     &texture_index)) continue;
        size_t command_vertices = (size_t) count
            + (mode == WEBGL_LINE_LOOP && count > 1 ? 1u : 0u);
        WebglDecodedDraw draw;
        WebglMaterial material;
        bool material_present = false;
        if (!webgl_decode_draw(command, sources, source_count,
                               width, height, &draw)
            || !webgl_material_decode(command, ci, materials, material_count,
                                      sources, source_count, &material,
                                      &material_present)
            || (material_present && draw.instance_count != 1u)) {
            sceGuFinish(); sceGuSync(0, 0); budget_free(budget, scratch);
            return false;
        }
        if (material_present
            && !webgl_program_bounded(&material, count, 1u)) continue;
        if (material_present) draw.material = &material;
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
        frame_decode_us += (uint64_t) sceKernelGetSystemTimeWide()
            - decode_started;
        uint64_t cache_started = (uint64_t) sceKernelGetSystemTimeWide();
#endif
        size_t vertex_copies = draw.instance_color.source != NULL
            ? draw.instance_count : 1u;
        if (command_vertices != 0u
            && vertex_copies > SIZE_MAX / command_vertices) {
            sceGuFinish(); sceGuSync(0, 0); budget_free(budget, scratch);
            return false;
        }
        size_t stored_vertices = command_vertices * vertex_copies;
        if (vertex_cursor > ge_vertex_capacity
            || stored_vertices > ge_vertex_capacity - vertex_cursor) {
            sceGuFinish(); sceGuSync(0, 0); budget_free(budget, scratch);
            return false;
        }
        WebglGeVertex *draw_vertices = scratch + vertex_cursor;
        bool geometry_valid = true;
        bool fast = webgl_ge_fast_layout(&draw);
        bool cacheable = false, cache_hit = false, cache_promote = false;
        bool cache_reset = false;
        size_t cache_slot = 0;
        size_t previous_cache_bytes[
            SCRIPT_WEBGL_GEOMETRY_CACHE_ENTRY_LIMIT] = {0};
        for (size_t slot = 0;
             slot < SCRIPT_WEBGL_GEOMETRY_CACHE_ENTRY_LIMIT; slot++) {
            if (bridge->webgl_geometry_vertices[slot] != NULL)
                previous_cache_bytes[slot] =
                    bridge->webgl_geometry_cache.records[slot].bytes;
        }
        ScriptWebglGeometryCacheSignature cache_signature;
        size_t cache_bytes = (size_t) count * sizeof(*draw_vertices);
        if (fast && count > 0 && !material_present
            && webgl_ge_stable_signature(command, &cache_signature, NULL)
            && script_runtime_webgl_geometry_cache_admit(
                &bridge->webgl_geometry_cache,
                bridge->webgl_realm_epoch_high,
                bridge->webgl_realm_epoch_low,
                canvas_handle, &cache_signature, cache_bytes,
                &cache_slot, &cache_hit, &cache_reset)) {
            cacheable = true;
            for (size_t slot = 0;
                 slot < SCRIPT_WEBGL_GEOMETRY_CACHE_ENTRY_LIMIT; slot++) {
                if (cache_reset
                    || !bridge->webgl_geometry_cache.records[slot].valid)
                    webgl_ge_geometry_release_slot(bridge, slot,
                                                   &direct_slots);
            }
            if (cache_hit
                && bridge->webgl_geometry_vertices[cache_slot] != NULL) {
                /* A hit that is drawn as stored (no per-instance colors and
                   no closing LINE_LOOP vertex) needs no scratch copy: the GE
                   reads the retained block, which stays allocated until this
                   list completes even if a later command evicts it. */
                bool direct = draw.instance_color.source == NULL
                    && mode != WEBGL_LINE_LOOP
                    && direct_draws < SCRIPT_WEBGL_GEOMETRY_DIRECT_DRAW_LIMIT;
#ifdef TILEFINCH_PSP_VALIDATION_LOG
                if (webgl_direct_geometry_disabled) direct = false;
#endif
                if (direct) {
                    draw_vertices = bridge->webgl_geometry_vertices[cache_slot];
                    direct_slots |= UINT32_C(1) << cache_slot;
                    direct_draws++;
#ifdef TILEFINCH_PSP_VALIDATION_LOG
                    webgl_direct_draws++;
#endif
                } else {
                    memcpy(draw_vertices,
                           bridge->webgl_geometry_vertices[cache_slot],
                           cache_bytes);
                }
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
                webgl_native_metrics.geometry_cache_hit_vertices
                    += (size_t) count;
#endif
            } else {
                /* Admission may replace a valid LRU record in-place. Reuse
                   its allocation only when the translated byte size is
                   identical and this list has not drawn from it. Dynamic
                   HUD generations otherwise paid a free and equal-sized
                   allocation before every possible hit. */
                bool reuse_equal_block = !cache_hit
                    && bridge->webgl_geometry_vertices[cache_slot] != NULL
                    && previous_cache_bytes[cache_slot] == cache_bytes
                    && (direct_slots & (UINT32_C(1) << cache_slot)) == 0u;
                cache_promote = cache_hit || reuse_equal_block;
                cache_hit = false;
                if (!reuse_equal_block)
                    webgl_ge_geometry_release_slot(bridge, cache_slot,
                                                   &direct_slots);
            }
        }
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
        frame_cache_us += (uint64_t) sceKernelGetSystemTimeWide()
            - cache_started;
        uint64_t base_vertex_started =
            (uint64_t) sceKernelGetSystemTimeWide();
#endif
        if (!cache_hit && !material_present) {
            for (int i = 0; i < count; i++) {
                bool valid = false;
                if (!webgl_ge_vertex(
                        &draw, (uint32_t) i, fast,
                        &draw_vertices[i], &valid)) {
                    sceGuFinish(); sceGuSync(0, 0);
                    budget_free(budget, scratch);
                    return false;
                }
                vertex_validity[i] = valid ? 1u : 0u;
                if (!valid) geometry_valid = false;
            }
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
            if (fast) webgl_native_metrics.fast_vertices += (size_t) count;
            if (cacheable) webgl_native_metrics.geometry_cache_misses++;
#endif
            if (cacheable && cache_promote && geometry_valid) {
                void *retained =
                    bridge->webgl_geometry_vertices[cache_slot];
                if (retained == NULL) retained = budget_malloc_category(
                    budget, BUDGET_CATEGORY_RENDER, cache_bytes);
                if (retained != NULL) {
                    memcpy(retained, draw_vertices, cache_bytes);
                    bridge->webgl_geometry_vertices[cache_slot] = retained;
                } else webgl_ge_geometry_cache_abandon(bridge, cache_slot);
            } else if (cacheable && !geometry_valid) {
                webgl_ge_geometry_cache_abandon(bridge, cache_slot);
            }
        }
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
        frame_vertex_us += (uint64_t) sceKernelGetSystemTimeWide()
            - base_vertex_started;
        uint64_t state_started = (uint64_t) sceKernelGetSystemTimeWide();
#endif
        /* The GE clips homogeneous 3D primitives. Geometry Tilefinch refuses
           (non-finite input, non-unit authored w, or a near/far-plane
           crossing outside this bounded profile) is page geometry, never a
           lost-context condition. Preserve unaffected independent primitives
           without growing the bounded vertex buffer. */
        if (!geometry_valid) {
            int primitive_width = mode == WEBGL_POINTS ? 1
                : mode == WEBGL_LINES ? 2
                : mode == WEBGL_TRIANGLES ? 3 : 0;
            if (primitive_width == 0) continue;
            int retained = 0;
            for (int first = 0; first + primitive_width <= count;
                 first += primitive_width) {
                bool valid = true;
                for (int at = 0; at < primitive_width; at++)
                    valid = valid && vertex_validity[first + at] != 0u;
                if (!valid) continue;
                for (int at = 0; at < primitive_width; at++)
                    draw_vertices[retained++] = draw_vertices[first + at];
            }
            count = retained;
            if (count == 0) continue;
        }
        int64_t viewport_center_x = (int64_t) (2048 - width / 2)
            + draw.viewport_x + draw.viewport_width / 2;
        int64_t viewport_center_y = (int64_t) (2048 - height / 2)
            + height - draw.viewport_y - draw.viewport_height / 2;
        if (draw.viewport_width <= 0 || draw.viewport_height <= 0
            || viewport_center_x < 0 || viewport_center_x > 4095
            || viewport_center_y < 0 || viewport_center_y > 4095) {
            vertex_cursor += (size_t) count;
            continue;
        }
        /* A material draw with an eye-space split loads PROJECTION = P and
           (below) MODEL = MV, so GE lighting and fog see eye space. */
        const float *projection_source = material_present
            && (material.flags & WEBGL_MATERIAL_SPLIT) != 0u
            ? material.projection : draw.matrix;
        ScePspFMatrix4 projection;
        memcpy(&projection, projection_source, sizeof(projection));
        if (!projection_valid
            || memcmp(loaded_projection, projection_source,
                      sizeof(loaded_projection)) != 0) {
            sceGumMatrixMode(GU_PROJECTION);
            sceGumLoadMatrix(&projection);
            memcpy(loaded_projection, projection_source,
                   sizeof(loaded_projection));
            projection_valid = true;
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
            frame_matrix_loads++;
#endif
        } else {
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
            frame_matrix_loads_avoided++;
#endif
        }
        if (!view_identity_loaded) {
            sceGumMatrixMode(GU_VIEW);
            sceGumLoadMatrix(&webgl_ge_identity);
            view_identity_loaded = true;
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
            frame_matrix_loads++;
#endif
        } else {
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
            frame_matrix_loads_avoided++;
#endif
        }
        if (!viewport_valid
            || loaded_viewport_x != (int) viewport_center_x
            || loaded_viewport_y != (int) viewport_center_y
            || loaded_viewport_width != draw.viewport_width
            || loaded_viewport_height != draw.viewport_height) {
            sceGuViewport((int) viewport_center_x, (int) viewport_center_y,
                          draw.viewport_width, draw.viewport_height);
            loaded_viewport_x = (int) viewport_center_x;
            loaded_viewport_y = (int) viewport_center_y;
            loaded_viewport_width = draw.viewport_width;
            loaded_viewport_height = draw.viewport_height;
            viewport_valid = true;
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
            frame_state_changes++;
#endif
        } else {
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
            frame_state_changes_avoided++;
#endif
        }
        if (texture_index >= 0) {
            const WebglTexture *texture = &textures[texture_index];
            sceGuEnable(GU_TEXTURE_2D);
            sceGuTexMode(GU_PSM_8888, 0, 0, GU_FALSE);
            sceGuTexImage(0, texture_strides[texture_index],
                          texture_heights[texture_index],
                          texture_strides[texture_index],
                          texture_addresses[texture_index]);
            /* GU_TRANSFORM_3D texture coordinates are normalized to the
               padded power-of-two buffer, so WebGL's [0, 1] over the real
               texture is scaled by width / stride. Pre-multiplying u and v
               by the texel size (texel units belong to 2D through mode)
               clamped every sample to the last texel on a PSP-3000. */
            sceGuTexScale(
                (float) texture->width
                    / (float) texture_strides[texture_index],
                (float) texture->height
                    / (float) texture_heights[texture_index]);
            sceGuTexOffset(0.0f, 0.0f);
            sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGBA);
            sceGuTexFilter(texture->minimum_filter == 0x2600
                               ? GU_NEAREST : GU_LINEAR,
                           texture->magnification_filter == 0x2600
                               ? GU_NEAREST : GU_LINEAR);
            sceGuTexWrap(texture->repeat_s ? GU_REPEAT : GU_CLAMP,
                         texture->repeat_t ? GU_REPEAT : GU_CLAMP);
        } else sceGuDisable(GU_TEXTURE_2D);
        int blend_word = 0;
        if (!webgl_integer_in_range(webgl_wire_i32(command, 27u),
                                    WEBGL_BLEND_OFF,
                                    WEBGL_BLEND_REVERSE_SUBTRACT,
                                    &blend_word)) {
            sceGuFinish(); sceGuSync(0, 0); budget_free(budget, scratch);
            return false;
        }
        int source_factor = WEBGL_ONE, destination_factor = WEBGL_ZERO;
        if (blend_word == WEBGL_BLEND_MIN || blend_word == WEBGL_BLEND_MAX) {
            /* GU_MIN/GU_MAX compare the colours themselves (pspgu.h: "Cs < Cd
               ? Cs : Cd"), as WebGL's MIN_EXT/MAX_EXT ignore the factors.
               Fixed ONE factors keep the result exact even on a GE that
               weighted the operands first. */
            sceGuEnable(GU_BLEND);
            sceGuBlendFunc(blend_word == WEBGL_BLEND_MIN ? GU_MIN : GU_MAX,
                           GU_FIX, GU_FIX, UINT32_C(0x00ffffff),
                           UINT32_C(0x00ffffff));
        } else if (blend_word != WEBGL_BLEND_OFF) {
            unsigned int source_fix = 0, destination_fix = 0;
            int source_ge = -1, destination_ge = -1;
            if (webgl_integer_in_range(webgl_wire_i32(command, 31u), 0,
                                       INT_MAX, &source_factor)
                && webgl_integer_in_range(webgl_wire_i32(command, 32u), 0,
                                          INT_MAX, &destination_factor)) {
                source_ge = webgl_ge_blend_factor(source_factor, true,
                                                  &source_fix);
                destination_ge = webgl_ge_blend_factor(
                    destination_factor, false, &destination_fix);
            }
            if (source_ge < 0 || destination_ge < 0) {
                sceGuFinish(); sceGuSync(0, 0); budget_free(budget, scratch);
                return false;
            }
            /* GU_SUBTRACT is Cs*Bs - Cd*Bd and GU_REVERSE_SUBTRACT
               Cd*Bd - Cs*Bs (pspgu.h), as FUNC_SUBTRACT and
               FUNC_REVERSE_SUBTRACT; the GE clamps the result at zero as
               WebGL's unorm buffer does. */
            sceGuEnable(GU_BLEND);
            sceGuBlendFunc(
                blend_word == WEBGL_BLEND_SUBTRACT ? GU_SUBTRACT
                    : blend_word == WEBGL_BLEND_REVERSE_SUBTRACT
                        ? GU_REVERSE_SUBTRACT : GU_ADD,
                source_ge, destination_ge, source_fix, destination_fix);
        } else sceGuDisable(GU_BLEND);
        if (webgl_wire_i32(command, 28u) != 0) {
            int depth_function = 0;
            if (!webgl_integer_in_range(webgl_wire_i32(command, 30u),
                                      0x0200, 0x0207, &depth_function)) {
                sceGuFinish(); sceGuSync(0, 0); budget_free(budget, scratch);
                return false;
            }
            static const int ge_depth_functions[8] = {
                GU_NEVER, GU_GREATER, GU_EQUAL, GU_GEQUAL,
                GU_LESS, GU_NOTEQUAL, GU_LEQUAL, GU_ALWAYS
            };
            sceGuEnable(GU_DEPTH_TEST);
            sceGuDepthFunc(ge_depth_functions[depth_function - 0x0200]);
            sceGuDepthRange(65535, 0); sceGuDepthMask(GU_FALSE);
        } else { sceGuDisable(GU_DEPTH_TEST); sceGuDepthMask(GU_TRUE); }
        int cull = 0, cull_face = 0, front_face = 0;
        if (!webgl_integer_in_range(webgl_wire_i32(command, 29u), 0, 1, &cull)
            || !webgl_integer_in_range(webgl_wire_i32(command, 33u), 0,
                                     INT_MAX, &cull_face)
            || !webgl_integer_in_range(webgl_wire_i32(command, 34u), 0,
                                     INT_MAX, &front_face)) {
            sceGuFinish(); sceGuSync(0, 0); budget_free(budget, scratch);
            return false;
        }
        if (cull && cull_face == 0x0408) {
            vertex_cursor += (size_t) count;
            continue;
        }
        if (cull) {
            bool keep_clockwise = front_face == 0x0901;
            if (cull_face == 0x0404) keep_clockwise = !keep_clockwise;
            /* keep_clockwise is in WebGL's y-up clip space. sceGuViewport
               scales y by a negative factor, so on the GE's y-down screen
               every triangle's winding is reversed: keep the opposite
               screen order. (Mapped directly, a PSP-3000 kept back faces
               and drew cubes inside out.) */
            sceGuFrontFace(keep_clockwise ? GU_CCW : GU_CW);
            sceGuEnable(GU_CULL_FACE);
        } else sceGuDisable(GU_CULL_FACE);
        if (material_present) {
            size_t used = 0;
            size_t slots = ge_vertex_capacity - vertex_cursor;
            if (mode == WEBGL_POINTS) {
                if (!webgl_ge_material_points(&draw, &material, count,
                        texture_index >= 0 ? &textures[texture_index] : NULL,
                        height, draw_vertices, slots, &used)) {
                    sceGuFinish(); sceGuSync(0, 0);
                    budget_free(budget, scratch);
                    return false;
                }
            } else if (!webgl_ge_material_lit(
                           bridge, canvas_handle, command,
                           materials + ci * WEBGL_MATERIAL_WORDS
                               * sizeof(uint32_t),
                           &draw, &material, mode, count, draw_vertices,
                           slots, previous_cache_bytes, &direct_slots,
                           &direct_draws, &used)) {
                sceGuFinish(); sceGuSync(0, 0); budget_free(budget, scratch);
                return false;
            }
            vertex_cursor += used;
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
            frame_draw_calls++;
#endif
            continue;
        }
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
        frame_state_us += (uint64_t) sceKernelGetSystemTimeWide()
            - state_started;
        uint64_t instance_vertex_started =
            (uint64_t) sceKernelGetSystemTimeWide();
#endif
        size_t ge_count = (size_t) count;
        if (mode == WEBGL_LINE_LOOP && count > 1) {
            draw_vertices[count] = draw_vertices[0];
            ge_count++;
        }
        /* Decode each immutable instance transform once. It is consumed by
           the primary draw and may be consumed again by the bounded AA pass;
           re-reading attributes and rebuilding 16 floats in both loops was
           the dominant command-emission spike in particle-heavy scenes. */
        if (draw.instance_count > instance_capacity) {
            sceGuFinish(); sceGuSync(0, 0); budget_free(budget, scratch);
            return false;
        }
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
        uint64_t instance_matrix_started =
            (uint64_t) sceKernelGetSystemTimeWide();
#endif
        for (uint32_t instance = 0; instance < draw.instance_count;
             instance++) {
            if (!webgl_instance_matrix(
                    &draw, instance,
                    instance_matrices + (size_t) instance * 16u)) {
                sceGuFinish(); sceGuSync(0, 0); budget_free(budget, scratch);
                return false;
            }
        }
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
        frame_instance_matrix_us +=
            (uint64_t) sceKernelGetSystemTimeWide() - instance_matrix_started;
        uint64_t instance_color_started =
            (uint64_t) sceKernelGetSystemTimeWide();
#endif
        /* The GE cannot bind a second per-instance color stream. Keep the
           retained base mesh, then make one tiny colored vertex slice per
           distinct instance tint; instances with the same tint share it.
           The JS/native work ceiling bounds the total to 4096 vertices and
           the slices are written from back to front so the first slice
           remains the untinted source until every other slice exists. */
        uint32_t colored_slices = 1u;
        if (draw.instance_color.source != NULL) {
            uint32_t distinct = 0;
            uint32_t search_limit = WEBGL_GE_TINT_SEARCH;
#ifdef TILEFINCH_PSP_VALIDATION_LOG
            if (webgl_tint_share_disabled) search_limit = 0;
#endif
            for (uint32_t instance = 0; instance < draw.instance_count;
                 instance++) {
                float tint[4];
                if (!webgl_instance_color(&draw, instance, tint)) {
                    sceGuFinish(); sceGuSync(0, 0);
                    budget_free(budget, scratch); return false;
                }
                uint32_t slice = distinct;
                uint32_t searched = distinct < search_limit
                    ? distinct : search_limit;
                for (uint32_t at = 0; at < searched; at++) {
                    if (memcmp(slice_tints + (size_t) at * 4u, tint,
                               sizeof(tint)) == 0) {
                        slice = at;
                        break;
                    }
                }
                if (slice == distinct) {
                    memcpy(slice_tints + (size_t) distinct * 4u, tint,
                           sizeof(tint));
                    distinct++;
                }
                instance_slices[instance] = (uint16_t) slice;
            }
            for (uint32_t slice = distinct; slice-- > 0u;) {
                const float *tint = slice_tints + (size_t) slice * 4u;
                WebglGeVertex *slice_vertices =
                    draw_vertices + (size_t) slice * ge_count;
                if (slice != 0u) memcpy(slice_vertices, draw_vertices,
                    ge_count * sizeof(*slice_vertices));
                webgl_ge_tint_colors(slice_vertices, ge_count, tint);
            }
            colored_slices = distinct;
#ifdef TILEFINCH_PSP_VALIDATION_LOG
            webgl_tint_instances += draw.instance_count;
            webgl_tint_slices += distinct;
#endif
        }
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
        frame_instance_color_us +=
            (uint64_t) sceKernelGetSystemTimeWide() - instance_color_started;
#endif
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
        frame_vertex_us += (uint64_t) sceKernelGetSystemTimeWide()
            - instance_vertex_started;
#endif
        /* GU_DIRECT may let the GE consume a draw before sceGuFinish().
           Publish this command's complete, bounded vertex range before its
           first draw is emitted. Deferring one aggregate writeback until the
           end of list construction leaves a hardware race in which the GE
           can fetch stale scratch vertices and stretch a triangle across the
           framebuffer. One range covers every per-instance color copy. */
        size_t published_vertex_copies = colored_slices;
        if (ge_count != 0u && published_vertex_copies != 0u) {
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
            uint64_t writeback_started =
                (uint64_t) sceKernelGetSystemTimeWide();
#endif
            sceKernelDcacheWritebackRange(
                draw_vertices,
                ge_count * published_vertex_copies * sizeof(*draw_vertices));
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
            frame_writeback_us += (uint64_t) sceKernelGetSystemTimeWide()
                - writeback_started;
#endif
        }
        bool smooth_authored_lines = antialias
            && mode >= WEBGL_LINES && mode <= WEBGL_LINE_STRIP;
        if (smooth_authored_lines) sceGuEnable(GU_LINE_SMOOTH);
        else sceGuDisable(GU_LINE_SMOOTH);
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
        uint64_t primary_emit_started =
            (uint64_t) sceKernelGetSystemTimeWide();
#endif
        for (uint32_t instance = 0; instance < draw.instance_count;
             instance++) {
            webgl_ge_list_make_room();
            ScePspFMatrix4 instance_matrix;
            memcpy(&instance_matrix,
                   instance_matrices + (size_t) instance * 16u,
                   sizeof(instance_matrix));
            sceGumMatrixMode(GU_MODEL);
            sceGumLoadMatrix(&instance_matrix);
            WebglGeVertex *instance_vertices = draw_vertices
                + (draw.instance_color.source != NULL
                    ? (size_t) instance_slices[instance] * ge_count : 0u);
            sceGumDrawArray(webgl_ge_primitive(mode),
                GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_VERTEX_32BITF
                    | GU_TRANSFORM_3D,
                (int) ge_count, NULL, instance_vertices);
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
            frame_matrix_loads++;
            frame_draw_calls++;
#endif
        }
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
        frame_emit_us += (uint64_t) sceKernelGetSystemTimeWide()
            - primary_emit_started;
#endif
        /* The PSP GE has no multisample framebuffer, but it can apply
           hardware coverage to line fragments.  Re-submit triangle edges as
           uint16 indices into the already transformed vertex array.  This
           keeps AA transient (two bytes per edge endpoint), and culling skips
           it because line primitives cannot reproduce a culled face test.
           Only blending off or FUNC_ADD gets a fringe, as on the host
           (webgl_blend_has_fringe). */
        if (antialias && !cull && mode >= WEBGL_TRIANGLES
            && webgl_blend_has_fringe(blend_word, source_factor,
                                      destination_factor)
            && edge_index_cursor < edge_index_capacity) {
            float compact_extent[3];
            bool compact_extent_valid =
                draw.instance_transform.source != NULL
                && webgl_ge_compact_mesh_extent(
                    draw_vertices, ge_count, compact_extent);
            size_t edge_count = webgl_ge_triangle_edge_indices(
                mode, count, draw_vertices,
                edge_indices + edge_index_cursor,
                edge_index_capacity - edge_index_cursor);
            if (edge_count != 0u) {
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
                uint64_t aa_started =
                    (uint64_t) sceKernelGetSystemTimeWide();
#endif
                /* GU_DIRECT can begin consuming an emitted draw before list
                   construction finishes, so its index stream follows the
                   same publish-before-submit rule as vertex streams. */
                sceKernelDcacheWritebackRange(
                    edge_indices + edge_index_cursor,
                    edge_count * sizeof(*edge_indices));
                if (!temporal_frame_matrix_valid) {
                    memcpy(temporal_frame_matrix, draw.matrix,
                           sizeof(temporal_frame_matrix));
                    temporal_frame_matrix_valid = true;
                }
                bool temporal_moved = false;
                bool temporal_command = temporal_history_available
                    && script_runtime_webgl_temporal_geometry_admit(
                        draw.instance_matrix.source != NULL,
                        draw.instance_transform.source != NULL)
                    && webgl_temporal_matrix_same(
                        temporal_frame_matrix, draw.matrix)
                    && script_runtime_webgl_temporal_matrix_admit(
                        webgl_ge_surface_owner.temporal_matrix,
                        temporal_frame_matrix, &temporal_moved)
                    && temporal_moved;
                sceGuEnable(GU_LINE_SMOOTH);
                sceGuEnable(GU_BLEND);
                sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA,
                               GU_ONE_MINUS_SRC_ALPHA, 0, 0);
                if (webgl_wire_i32(command, 28u) != 0) {
                    sceGuEnable(GU_DEPTH_TEST);
                    sceGuDepthFunc(GU_LEQUAL);
                    sceGuDepthMask(GU_TRUE);
                }
                uint32_t antialias_instances = 0;
                uint32_t temporal_instances = 0;
                for (uint32_t instance = 0;
                     instance < draw.instance_count; instance++) {
                    if (antialias_draws_used >= WEBGL_GE_AA_DRAW_LIMIT)
                        break;
                    float projected_radius_squared = -1.0f;
                    bool needs_antialias =
                        webgl_ge_compact_instance_needs_antialias(
                            &draw,
                            instance_matrices + (size_t) instance * 16u,
                            compact_extent_valid ? compact_extent : NULL,
                            &projected_radius_squared);
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
                    if (projected_radius_squared >= 0.0f) {
                        webgl_native_metrics.antialias_compact_instances++;
                        if (projected_radius_squared < 4.0f)
                            webgl_native_metrics.antialias_radius_lt2++;
                        if (projected_radius_squared < 9.0f)
                            webgl_native_metrics.antialias_radius_lt3++;
                        if (projected_radius_squared < 16.0f)
                            webgl_native_metrics.antialias_radius_lt4++;
                    }
#endif
                    if (!needs_antialias) continue;
                    webgl_ge_list_make_room();
                    ScePspFMatrix4 instance_matrix;
                    memcpy(&instance_matrix,
                           instance_matrices + (size_t) instance * 16u,
                           sizeof(instance_matrix));
                    WebglGeVertex *instance_vertices = draw_vertices
                        + (draw.instance_color.source != NULL
                            ? (size_t) instance_slices[instance] * ge_count
                            : 0u);
                    const uint16_t *edges = edge_indices
                        + edge_index_cursor;
                    if (temporal_command
                        && temporal_draws_used < WEBGL_GE_TAA_DRAW_LIMIT
                        && temporal_vertex_cursor
                               <= temporal_vertex_capacity
                        && edge_count <= temporal_vertex_capacity
                               - temporal_vertex_cursor) {
                        WebglGeVertex *history = temporal_vertices
                            + temporal_vertex_cursor;
                        for (size_t edge = 0; edge < edge_count; edge++) {
                            history[edge] = instance_vertices[edges[edge]];
                            uint32_t color = history[edge].color;
                            uint32_t alpha = (color >> 24) & 0xffu;
                            alpha = (alpha + 3u) / 4u;
                            history[edge].color = (color & UINT32_C(0x00ffffff))
                                | (alpha << 24);
                        }
                        ScePspFMatrix4 prior_projection;
                        memcpy(&prior_projection,
                               webgl_ge_surface_owner.temporal_matrix,
                               sizeof(prior_projection));
                        sceGumMatrixMode(GU_PROJECTION);
                        sceGumLoadMatrix(&prior_projection);
                        sceGumMatrixMode(GU_MODEL);
                        sceGumLoadMatrix(&instance_matrix);
                        sceKernelDcacheWritebackRange(
                            history, edge_count * sizeof(*history));
                        sceGumDrawArray(
                            GU_LINES,
                            GU_TEXTURE_32BITF | GU_COLOR_8888
                                | GU_VERTEX_32BITF | GU_TRANSFORM_3D,
                            (int) edge_count, NULL, history);
                        sceGumMatrixMode(GU_PROJECTION);
                        sceGumLoadMatrix(&projection);
                        temporal_vertex_cursor += edge_count;
                        temporal_draws_used++;
                        temporal_instances++;
                    }
                    sceGumMatrixMode(GU_MODEL);
                    sceGumLoadMatrix(&instance_matrix);
                    sceGumDrawArray(
                        GU_LINES,
                        GU_INDEX_16BIT | GU_TEXTURE_32BITF
                            | GU_COLOR_8888 | GU_VERTEX_32BITF
                            | GU_TRANSFORM_3D,
                        (int) edge_count,
                        edge_indices + edge_index_cursor,
                        instance_vertices);
                    antialias_instances++;
                    antialias_draws_used++;
                }
                edge_index_cursor += edge_count;
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
                webgl_native_metrics.antialias_draws += antialias_instances;
                webgl_native_metrics.antialias_edge_indices +=
                    edge_count * antialias_instances;
                webgl_native_metrics.antialias_draws += temporal_instances;
                webgl_native_metrics.antialias_edge_indices +=
                    edge_count * temporal_instances;
                frame_antialias_draws +=
                    antialias_instances + temporal_instances;
                frame_antialias_edge_indices +=
                    edge_count * (antialias_instances + temporal_instances);
                frame_matrix_loads += antialias_instances
                    + temporal_instances;
                frame_draw_calls += antialias_instances
                    + temporal_instances;
                frame_antialias_us +=
                    (uint64_t) sceKernelGetSystemTimeWide() - aa_started;
#endif
                (void) antialias_instances;
                (void) temporal_instances;
            }
        }
        sceGuDisable(GU_LINE_SMOOTH);
        vertex_cursor += ge_count * colored_slices;
    }
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
    uint64_t finalize_started =
        (uint64_t) sceKernelGetSystemTimeWide();
#endif
    int display_list_bytes = sceGuFinish();
#if !defined(TILEFINCH_PSP_VALIDATION_LOG)
    (void) display_list_bytes;
#endif
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
    uint64_t emitted = (uint64_t) sceKernelGetSystemTimeWide();
    frame_finalize_us += emitted - finalize_started;
#endif
    sceGuSync(0, 0);
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
    uint64_t synchronized = (uint64_t) sceKernelGetSystemTimeWide();
#endif
    uint8_t *color = (uint8_t *) edram + WEBGL_GE_COLOR_OFFSET;
    sceKernelDcacheInvalidateRange(color, color_cache_bytes);
    if (preserve_drawing_buffer) {
        /* Alpha/stencil was seeded to 0xff and protected from geometry
           writes. Preserve exact RGBA semantics only when the page requests
           them; the default drawing-only path is consumed directly from the
           authoritative EDRAM surface by the canvas frame renderer. */
        for (int y = 0; y < height; y++) memcpy(
            surface + (size_t) y * (size_t) width * 4u,
            color + (size_t) y * PSP_DISPLAY_STRIDE * 4u,
            (size_t) width * 4u);
    } else if (native_authoritative != NULL) {
        *native_authoritative = true;
    }
    /* A non-preserved default framebuffer whose command stream fully clears
       depth has no page-visible depth contents to retain. The GE surface is
       authoritative until this frame is composited, and the next frame will
       clear it again, so copying the complete 16-bit depth plane back to CPU
       memory only adds bandwidth to every animation frame. Preserve the copy
       for partial/no-clear command streams and preserveDrawingBuffer, where a
       later flush may legitimately depend on the retained values. */
    if (depth != NULL
        && script_runtime_webgl_depth_readback_required(
               preserve_drawing_buffer, initial_clear)) {
        uint8_t *depth_target = (uint8_t *) edram + WEBGL_GE_DEPTH_OFFSET;
        sceKernelDcacheInvalidateRange(depth_target, depth_cache_bytes);
        for (int y = 0; y < height; y++) memcpy(
            depth + (size_t) y * (size_t) width,
            depth_target + (size_t) y * PSP_DISPLAY_STRIDE * sizeof(uint16_t),
            (size_t) width * sizeof(uint16_t));
    }
    js_rt_bridge_keep_node_handle(bridge, canvas_handle);
    webgl_ge_surface_owner = (WebglGeSurfaceOwner) {
        .realm_epoch_high = bridge->webgl_realm_epoch_high,
        .realm_epoch_low = bridge->webgl_realm_epoch_low,
        .canvas_handle = canvas_handle,
        .width = width,
        .height = height,
        .display_epoch = display_content_epoch,
        .temporal_matrix_valid = antialias
            && temporal_frame_matrix_valid
            && (initial_clear & WEBGL_COLOR_BUFFER_BIT) != 0u,
        .valid = true
    };
    if (webgl_ge_surface_owner.temporal_matrix_valid) memcpy(
        webgl_ge_surface_owner.temporal_matrix,
        temporal_frame_matrix, sizeof(temporal_frame_matrix));
    budget_free(budget, scratch);
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
    uint64_t completed = (uint64_t) sceKernelGetSystemTimeWide();
    uint64_t total_us = completed - total_started;
    uint64_t seed_us = seeded - total_started;
    uint64_t command_us = emitted - seeded;
    uint64_t sync_us = synchronized - emitted;
    uint64_t readback_us = completed - synchronized;
    webgl_native_metrics.frames++;
    webgl_native_metrics.vertices += vertex_cursor;
    webgl_native_metrics.seed_us += seed_us;
    webgl_native_metrics.command_us += command_us;
    webgl_native_metrics.command_decode_us += frame_decode_us;
    webgl_native_metrics.command_cache_us += frame_cache_us;
    webgl_native_metrics.command_vertex_us += frame_vertex_us;
    webgl_native_metrics.command_instance_matrix_us +=
        frame_instance_matrix_us;
    webgl_native_metrics.command_instance_color_us +=
        frame_instance_color_us;
    webgl_native_metrics.command_state_us += frame_state_us;
    webgl_native_metrics.command_emit_us += frame_emit_us;
    webgl_native_metrics.command_antialias_us += frame_antialias_us;
    webgl_native_metrics.command_writeback_us += frame_writeback_us;
    webgl_native_metrics.command_finalize_us += frame_finalize_us;
    webgl_native_metrics.sync_us += sync_us;
    webgl_native_metrics.readback_us += readback_us;
    webgl_native_metrics.total_us += total_us;
    bridge->webgl_native_total_us += total_us;
    bridge->webgl_native_frames++;
    webgl_native_metrics.commands += frame_commands;
    webgl_native_metrics.draw_calls += frame_draw_calls;
    webgl_native_metrics.matrix_loads += frame_matrix_loads;
    webgl_native_metrics.matrix_loads_avoided += frame_matrix_loads_avoided;
    webgl_native_metrics.state_changes += frame_state_changes;
    webgl_native_metrics.state_changes_avoided += frame_state_changes_avoided;
    if (display_list_bytes > 0) {
        webgl_native_metrics.display_list_bytes +=
            (size_t) display_list_bytes;
        if ((size_t) display_list_bytes
                > webgl_native_metrics.maximum_display_list_bytes)
            webgl_native_metrics.maximum_display_list_bytes =
                (size_t) display_list_bytes;
    }
    if (total_us > webgl_native_metrics.maximum_total_us) {
        webgl_native_metrics.maximum_total_us = total_us;
        webgl_native_metrics.maximum_total_seed_us = seed_us;
        webgl_native_metrics.maximum_total_command_us = command_us;
        webgl_native_metrics.maximum_total_sync_us = sync_us;
        webgl_native_metrics.maximum_total_readback_us = readback_us;
        webgl_native_metrics.maximum_total_vertices = vertex_cursor;
        webgl_native_metrics.maximum_total_antialias_draws =
            frame_antialias_draws;
        webgl_native_metrics.maximum_total_antialias_edge_indices =
            frame_antialias_edge_indices;
    }
    if (webgl_native_total_sample_count < WEBGL_NATIVE_TIMING_SAMPLE_LIMIT) {
        webgl_native_total_samples[webgl_native_total_sample_count++] =
            total_us > UINT32_MAX ? UINT32_MAX : (uint32_t) total_us;
    }
#endif
    return true;
}
#endif

bool script_runtime_webgl_native_counters(ScriptWebglNativeMetrics *metrics)
{
    if (metrics == NULL) return false;
#if defined(__PSP__) && defined(TILEFINCH_PSP_VALIDATION_LOG)
    *metrics = webgl_native_metrics;
    return true;
#else
    memset(metrics, 0, sizeof(*metrics));
    return false;
#endif
}

bool script_runtime_webgl_native_metrics(ScriptWebglNativeMetrics *metrics)
{
    if (metrics == NULL) return false;
#if defined(__PSP__) && defined(TILEFINCH_PSP_VALIDATION_LOG)
    *metrics = webgl_native_metrics;
    metrics->sampled_frames = webgl_native_total_sample_count;
    if (webgl_native_total_sample_count != 0) {
        memcpy(webgl_native_sorted_samples, webgl_native_total_samples,
               webgl_native_total_sample_count
                   * sizeof(webgl_native_sorted_samples[0]));
        for (size_t at = 1; at < webgl_native_total_sample_count; at++) {
            uint32_t value = webgl_native_sorted_samples[at];
            size_t before = at;
            while (before != 0
                   && webgl_native_sorted_samples[before - 1u] > value) {
                webgl_native_sorted_samples[before] =
                    webgl_native_sorted_samples[before - 1u];
                before--;
            }
            webgl_native_sorted_samples[before] = value;
        }
        size_t median = (webgl_native_total_sample_count - 1u) / 2u;
        size_t p95 = (webgl_native_total_sample_count * 95u + 99u) / 100u;
        if (p95 != 0) p95--;
        metrics->median_total_us = webgl_native_sorted_samples[median];
        metrics->p95_total_us = webgl_native_sorted_samples[p95];
    }
    return metrics->frames != 0;
#else
    memset(metrics, 0, sizeof(*metrics));
    return false;
#endif
}

void script_runtime_webgl_native_metrics_reset(void)
{
#if defined(__PSP__) && defined(TILEFINCH_PSP_VALIDATION_LOG)
    memset(&webgl_native_metrics, 0, sizeof(webgl_native_metrics));
    memset(webgl_native_total_samples, 0,
           sizeof(webgl_native_total_samples));
    webgl_native_total_sample_count = 0;
#endif
}

void js_webgl_realm_epoch_release(DomBridge *bridge)
{
    if (bridge == NULL) return;
#if defined(__PSP__)
    webgl_ge_geometry_cache_clear(bridge);
    if (webgl_ge_list_owner == bridge
        && ge_scratch_release(&webgl_ge_list_scratch, &webgl_ge_list_ops)) {
        webgl_ge_list = NULL;
        webgl_ge_list_owner = NULL;
    }
    if (webgl_ge_surface_owner.valid
        && webgl_ge_surface_owner.realm_epoch_high
               == bridge->webgl_realm_epoch_high
        && webgl_ge_surface_owner.realm_epoch_low
               == bridge->webgl_realm_epoch_low) {
        memset(&webgl_ge_surface_owner, 0,
               sizeof(webgl_ge_surface_owner));
    }
    if (webgl_ge_texture_owner.valid
        && webgl_ge_texture_owner.realm_epoch_high
               == bridge->webgl_realm_epoch_high
        && webgl_ge_texture_owner.realm_epoch_low
               == bridge->webgl_realm_epoch_low) {
        memset(&webgl_ge_texture_owner, 0,
               sizeof(webgl_ge_texture_owner));
        memset(&webgl_ge_texture_cache, 0,
               sizeof(webgl_ge_texture_cache));
    }
#endif
    bridge->webgl_realm_epoch_high = 0u;
    bridge->webgl_realm_epoch_low = 0u;
}

JSValue js_webgl_release_surface(JSContext *context,
                                 JSValueConst this_value,
                                 int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || bridge->images == NULL || argc < 1)
        return JS_NewBool(context, false);
    int64_t handle = 0;
    if (JS_ToInt64(context, &handle, argv[0]) < 0) return JS_EXCEPTION;
    lxb_dom_node_t *node = webgl_resolve_canvas(bridge, handle);
    if (node == NULL) return JS_NewBool(context, false);
    bool released = js_webgl_realm_epoch_advance(bridge)
        && images_release_canvas(bridge->images, bridge->budget, node);
    if (released && bridge_node_is_connected(node))
        js_rt_bridge_note_canvas_mutation(bridge, node, true);
    return JS_NewBool(context, released);
}

/* Ends a frame whose last flush came before the end of its task (a forced
   flush with nothing drawn after it): the drawing buffer is complete. */
JSValue js_webgl_publish_frame(JSContext *context, JSValueConst this_value,
                               int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || bridge->images == NULL || argc < 1)
        return JS_NewBool(context, false);
    int64_t handle = 0;
    if (JS_ToInt64(context, &handle, argv[0]) < 0) return JS_EXCEPTION;
    lxb_dom_node_t *node = webgl_resolve_canvas(bridge, handle);
    if (node == NULL) return JS_NewBool(context, false);
    bool published = images_canvas_frame_publish(bridge->images, node);
    if (published && bridge_node_is_connected(node))
        js_rt_bridge_note_canvas_mutation(bridge, node, true);
    return JS_NewBool(context, published);
}

static lxb_dom_node_t *webgl_resolve_canvas(DomBridge *bridge, int64_t handle)
{
    size_t slot = 0;
    if (bridge == NULL
        || !js_rt_bridge_node_slot_for_handle(bridge, handle, &slot)) return NULL;
    return bridge->nodes[slot];
}

JSValue js_webgl_index_maximum(JSContext *context, JSValueConst this_value,
                               int argc, JSValueConst *argv)
{
    (void) this_value;
    if (argc < 4) return JS_NewInt32(context, -1);
    int32_t type = 0, offset = 0, count = 0;
    if (JS_ToInt32(context, &type, argv[1]) < 0
        || JS_ToInt32(context, &offset, argv[2]) < 0
        || JS_ToInt32(context, &count, argv[3]) < 0) return JS_EXCEPTION;
    /* A draw over WEBGL_VERTEX_LIMIT is split into parts in webgl.js, but
       its whole index range is admitted once; the buffer bounds it. */
    if (offset < 0 || count < 0
        || (type != WEBGL_UNSIGNED_BYTE && type != WEBGL_UNSIGNED_SHORT))
        return JS_NewInt32(context, -1);
    const uint8_t *bytes = NULL;
    size_t byte_count = 0;
    JSValue buffer = JS_UNDEFINED;
    WebglJsReadResult read = webgl_typed_values(
        context, argv[0], 1u, &bytes, &byte_count, &buffer);
    if (read == WEBGL_JS_READ_EXCEPTION) return JS_EXCEPTION;
    if (read != WEBGL_JS_READ_OK) return JS_NewInt32(context, -1);
    size_t element_bytes = type == WEBGL_UNSIGNED_BYTE ? 1u : 2u;
    size_t start = (size_t) offset;
    size_t needed = (size_t) count * element_bytes;
    if (start > byte_count || needed > byte_count - start) {
        JS_FreeValue(context, buffer);
        return JS_NewInt32(context, -1);
    }
    uint32_t maximum = 0;
    const uint8_t *values = bytes + start;
    if (element_bytes == 1u) {
        for (int32_t at = 0; at < count; at++)
            if (values[at] > maximum) maximum = values[at];
    } else {
        for (int32_t at = 0; at < count; at++) {
            uint16_t value = 0;
            memcpy(&value, values + (size_t) at * 2u, sizeof(value));
            if (value > maximum) maximum = value;
        }
    }
    JS_FreeValue(context, buffer);
    return JS_NewInt32(context, (int32_t) maximum);
}

/* Convert one packed RGBA upload. For ImageBitmap, the caller passes its
   private writable copy as both views and keeps bitmap rounding. The
   ordinary upload truncates in a separate snapshot. */
JSValue js_webgl_premultiply_upload(JSContext *context, JSValueConst this_value,
                                   int argc, JSValueConst *argv)
{
    (void)this_value;
    if (argc < 2) return JS_FALSE;
    bool bitmap = argc >= 3 && JS_IsBool(argv[2]) && JS_ToBool(context, argv[2]);
    const uint8_t *input = NULL, *output = NULL;
    size_t input_length = 0, bytes = 0;
    JSValue input_buffer = JS_UNDEFINED, output_buffer = JS_UNDEFINED;
    WebglJsReadResult read = webgl_typed_values(
        context, argv[1], 1u, &output, &bytes, &output_buffer);
    if (read != WEBGL_JS_READ_OK)
        return read == WEBGL_JS_READ_EXCEPTION ? JS_EXCEPTION : JS_FALSE;
    if (bytes == 0u || (bytes & 3u) != 0u || bytes > 4u * 1024u * 1024u) {
        JS_FreeValue(context, output_buffer);
        return JS_FALSE;
    }
    read = webgl_typed_values(
        context, argv[0], 1u, &input, &input_length, &input_buffer);
    bool valid = read == WEBGL_JS_READ_OK && input_length >= bytes;
    /* Only allow identical, in-place bitmap views, never partial overlap. */
    if (valid) {
        uintptr_t from = (uintptr_t)input, to = (uintptr_t)output;
        valid = from == to ? bitmap && bytes == input_length
            : from < to ? to - from >= bytes : from - to >= bytes;
    }
    if (valid) {
        uint8_t *dest = (uint8_t *)output;
        unsigned bias = bitmap ? 127u : 0u;
        for (size_t i = 0; i < bytes; i += 4u) {
            unsigned alpha = input[i + 3u];
            if (input == output && alpha == 255u) continue;
            dest[i] = (uint8_t)tilefinch_div255_u16(input[i] * alpha + bias);
            dest[i + 1u] = (uint8_t)tilefinch_div255_u16(input[i + 1u] * alpha + bias);
            dest[i + 2u] = (uint8_t)tilefinch_div255_u16(input[i + 2u] * alpha + bias);
            dest[i + 3u] = (uint8_t)alpha;
        }
    }
    if (read == WEBGL_JS_READ_OK) JS_FreeValue(context, input_buffer);
    JS_FreeValue(context, output_buffer);
    return read == WEBGL_JS_READ_EXCEPTION ? JS_EXCEPTION : JS_NewBool(context, valid);
}

JSValue js_webgl_finite_float32(JSContext *context,
                                JSValueConst this_value,
                                int argc, JSValueConst *argv)
{
    (void) this_value;
    if (argc < 2) return JS_FALSE;
    int32_t count = 0;
    if (JS_ToInt32(context, &count, argv[1]) < 0) return JS_EXCEPTION;
    if (count < 1 || count > 16) return JS_FALSE;
    const uint8_t *bytes = NULL;
    size_t value_count = 0;
    JSValue buffer = JS_UNDEFINED;
    WebglJsReadResult read = webgl_typed_values(
        context, argv[0], sizeof(float), &bytes, &value_count, &buffer);
    if (read == WEBGL_JS_READ_EXCEPTION) return JS_EXCEPTION;
    if (read != WEBGL_JS_READ_OK) return JS_FALSE;
    if (value_count != (size_t) count) {
        JS_FreeValue(context, buffer);
        return JS_FALSE;
    }
    bool valid = true;
    for (int32_t at = 0; at < count; at++) {
        float value = 0.0f;
        memcpy(&value, bytes + (size_t) at * sizeof(value), sizeof(value));
        if (!isfinite(value)) { valid = false; break; }
    }
    JS_FreeValue(context, buffer);
    return JS_NewBool(context, valid);
}

static void webgl_matrix4_multiply(float output[16],
                                   const float left[16],
                                   const float right[16])
{
    for (size_t column = 0; column < 4u; column++) {
        size_t at = column * 4u;
        float r0 = right[at];
        float r1 = right[at + 1u];
        float r2 = right[at + 2u];
        float r3 = right[at + 3u];
        output[at] = left[0] * r0 + left[4] * r1
            + left[8] * r2 + left[12] * r3;
        output[at + 1u] = left[1] * r0 + left[5] * r1
            + left[9] * r2 + left[13] * r3;
        output[at + 2u] = left[2] * r0 + left[6] * r1
            + left[10] * r2 + left[14] * r3;
        output[at + 3u] = left[3] * r0 + left[7] * r1
            + left[11] * r2 + left[15] * r3;
    }
}

JSValue js_webgl_combine_matrix4(JSContext *context,
                                 JSValueConst this_value,
                                 int argc, JSValueConst *argv)
{
    (void) this_value;
    if (argc < 3) return JS_FALSE;
    int32_t count = 0;
    if (JS_ToInt32(context, &count, argv[2]) < 0) return JS_EXCEPTION;
    if (count < 0 || count > 4) return JS_FALSE;
    const uint8_t *output_bytes = NULL, *input_bytes = NULL;
    size_t output_count = 0, input_count = 0;
    JSValue output_buffer = JS_UNDEFINED, input_buffer = JS_UNDEFINED;
    WebglJsReadResult output_read = webgl_typed_values(
        context, argv[0], sizeof(float), &output_bytes, &output_count,
        &output_buffer);
    if (output_read == WEBGL_JS_READ_EXCEPTION) return JS_EXCEPTION;
    if (output_read != WEBGL_JS_READ_OK || output_count != 16u) {
        JS_FreeValue(context, output_buffer);
        return JS_FALSE;
    }
    WebglJsReadResult input_read = webgl_typed_values(
        context, argv[1], sizeof(float), &input_bytes, &input_count,
        &input_buffer);
    if (input_read == WEBGL_JS_READ_EXCEPTION) {
        JS_FreeValue(context, output_buffer);
        return JS_EXCEPTION;
    }
    if (input_read != WEBGL_JS_READ_OK
        || input_count < (size_t) count * 16u) {
        JS_FreeValue(context, input_buffer);
        JS_FreeValue(context, output_buffer);
        return JS_FALSE;
    }
    float current[16] = {0};
    float alternate[16];
    current[0] = current[5] = current[10] = current[15] = 1.0f;
    bool valid = true;
    for (int32_t matrix = 0; matrix < count && valid; matrix++) {
        float right[16];
        memcpy(right, input_bytes + (size_t) matrix * sizeof(right),
               sizeof(right));
        for (size_t component = 0; component < 16u; component++) {
            if (!isfinite(right[component])) { valid = false; break; }
        }
        if (!valid) break;
        webgl_matrix4_multiply(alternate, current, right);
        for (size_t component = 0; component < 16u; component++) {
            if (!isfinite(alternate[component])) { valid = false; break; }
        }
        if (valid) memcpy(current, alternate, sizeof(current));
    }
    if (valid) memcpy((uint8_t *) (uintptr_t) output_bytes,
                      current, sizeof(current));
    JS_FreeValue(context, input_buffer);
    JS_FreeValue(context, output_buffer);
    return JS_NewBool(context, valid);
}

#if defined(__PSP__) && defined(TILEFINCH_PSP_VALIDATION_LOG)
static JSValue webgl_render_cpu_body(JSContext *context, JSValueConst this_value,
#else
JSValue js_webgl_render(JSContext *context, JSValueConst this_value,
#endif
                        int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || bridge->budget == NULL || argc < 6)
        return JS_NewInt32(context, 0);
    if (bridge->images == NULL) return JS_NewInt32(context, 2);
    int64_t handle = 0;
    int32_t width = 0, height = 0;
    if (JS_ToInt64(context, &handle, argv[0]) < 0
        || JS_ToInt32(context, &width, argv[1]) < 0
        || JS_ToInt32(context, &height, argv[2]) < 0) return JS_EXCEPTION;
    if (width <= 0 || height <= 0 || width > 480 || height > 272
        || (size_t) width * (size_t) height > WEBGL_PIXEL_LIMIT)
        return JS_NewInt32(context, 0);
    bool antialias = argc >= 7 && JS_ToBool(context, argv[6]) > 0;
    bool preserve_drawing_buffer = argc >= 8
        && JS_ToBool(context, argv[7]) > 0;
    /* More of this frame follows in the same task (webgl.js _flush). */
    bool frame_open = argc >= 10 && JS_ToBool(context, argv[9]) > 0;
    bool reset_drawing_buffer = argc >= 12 && JS_ToBool(context, argv[11]) > 0;
    int32_t alpha_mode = 0;
    if (argc >= 13 && JS_ToInt32(context, &alpha_mode, argv[12]) < 0)
        return JS_EXCEPTION;
    /* The source list is the last author-visible read: every raw buffer
       pointer below is resolved after it and used without calling back into
       JavaScript, so a getter cannot detach a buffer still in use. */
    JSValue source_entries[WEBGL_SOURCE_LIMIT];
    size_t source_entry_count = 0;
    WebglJsReadResult entries_read = webgl_source_entries_collect(
        context, argv[4], source_entries, &source_entry_count);
    if (entries_read != WEBGL_JS_READ_OK) {
        return entries_read == WEBGL_JS_READ_EXCEPTION
            ? JS_EXCEPTION : JS_NewInt32(context, 0);
    }
    const uint8_t *command_values = NULL, *texture_values = NULL;
    size_t command_value_count = 0, texture_value_count = 0;
    JSValue command_buffer = JS_UNDEFINED, texture_buffer = JS_UNDEFINED;
    WebglJsReadResult command_read = webgl_typed_values(
        context, argv[3], sizeof(uint32_t), &command_values,
        &command_value_count, &command_buffer);
    if (command_read != WEBGL_JS_READ_OK) {
        webgl_source_entries_release(
            context, source_entries, source_entry_count);
        return command_read == WEBGL_JS_READ_EXCEPTION
            ? JS_EXCEPTION : JS_NewInt32(context, 0);
    }
    size_t command_count = 0;
    if (!webgl_wire_header(
            command_values, command_value_count, WEBGL_COMMAND_WIRE_MAGIC,
            WEBGL_COMMAND_WORDS, WEBGL_COMMAND_LIMIT, &command_count)) {
        webgl_source_entries_release(
            context, source_entries, source_entry_count);
        JS_FreeValue(context, command_buffer); return JS_NewInt32(context, 0);
    }
    command_values += WEBGL_WIRE_HEADER_WORDS * sizeof(uint32_t);
    /* Optional material records: a typed array or null/undefined. */
    const uint8_t *material_values = NULL;
    size_t material_value_count = 0, material_count = 0;
    JSValue material_buffer = JS_UNDEFINED;
    if (argc >= 9 && !JS_IsNull(argv[8]) && !JS_IsUndefined(argv[8])) {
        WebglJsReadResult material_read = webgl_typed_values(
            context, argv[8], sizeof(uint32_t), &material_values,
            &material_value_count, &material_buffer);
        if (material_read != WEBGL_JS_READ_OK
            || !webgl_wire_header(material_values, material_value_count,
                                  WEBGL_MATERIAL_WIRE_MAGIC,
                                  WEBGL_MATERIAL_WORDS, WEBGL_COMMAND_LIMIT,
                                  &material_count)
            || material_count != command_count) {
            JS_FreeValue(context, material_buffer);
            webgl_source_entries_release(
                context, source_entries, source_entry_count);
            JS_FreeValue(context, command_buffer);
            return material_read == WEBGL_JS_READ_EXCEPTION
                ? JS_EXCEPTION : JS_NewInt32(context, 0);
        }
        material_values += WEBGL_WIRE_HEADER_WORDS * sizeof(uint32_t);
    }
    WebglSource sources[WEBGL_SOURCE_LIMIT] = {{0}};
    size_t source_count = 0;
    WebglJsReadResult source_read = webgl_sources_resolve(
        context, source_entries, source_entry_count, sources, &source_count);
    webgl_source_entries_release(context, source_entries, source_entry_count);
    if (source_read != WEBGL_JS_READ_OK) {
        webgl_sources_release(context, sources, source_count);
        JS_FreeValue(context, material_buffer);
        JS_FreeValue(context, command_buffer);
        return source_read == WEBGL_JS_READ_EXCEPTION
            ? JS_EXCEPTION : JS_NewInt32(context, 0);
    }
    WebglJsReadResult texture_read = webgl_typed_values(
        context, argv[5], sizeof(uint32_t), &texture_values,
        &texture_value_count, &texture_buffer);
    if (texture_read != WEBGL_JS_READ_OK) {
        webgl_sources_release(context, sources, source_count);
        JS_FreeValue(context, material_buffer);
        JS_FreeValue(context, command_buffer);
        return texture_read == WEBGL_JS_READ_EXCEPTION
            ? JS_EXCEPTION : JS_NewInt32(context, 0);
    }
    size_t texture_count = 0;
    if (!webgl_wire_header(
            texture_values, texture_value_count, WEBGL_TEXTURE_WIRE_MAGIC,
            WEBGL_TEXTURE_WORDS, WEBGL_TEXTURE_LIMIT, &texture_count)) {
        JS_FreeValue(context, texture_buffer);
        webgl_sources_release(context, sources, source_count);
        JS_FreeValue(context, material_buffer);
        JS_FreeValue(context, command_buffer);
        return JS_NewInt32(context, 0);
    }
    texture_values += WEBGL_WIRE_HEADER_WORDS * sizeof(uint32_t);
    const uint8_t *stencil_packets = NULL;
    size_t stencil_word_count = 0;
    JSValue stencil_buffer = JS_UNDEFINED;
    if (argc >= 11 && !JS_IsNull(argv[10]) && !JS_IsUndefined(argv[10])) {
        WebglJsReadResult stencil_read = webgl_typed_values(
            context, argv[10], sizeof(uint32_t), &stencil_packets,
            &stencil_word_count, &stencil_buffer);
        if (stencil_read != WEBGL_JS_READ_OK
            || (stencil_word_count != command_count * WEBGL_STENCIL_WORDS
                && stencil_word_count != WEBGL_COMMAND_LIMIT * WEBGL_STENCIL_WORDS)) {
            JS_FreeValue(context, stencil_buffer);
            JS_FreeValue(context, texture_buffer);
            JS_FreeValue(context, material_buffer);
            webgl_sources_release(context, sources, source_count);
            JS_FreeValue(context, command_buffer);
            return stencil_read == WEBGL_JS_READ_EXCEPTION
                ? JS_EXCEPTION : JS_NewInt32(context, 0);
        }
    }
    if (stencil_packets == NULL || (alpha_mode != 1 && alpha_mode != 2))
        alpha_mode = 0;
    WebglTexture textures[WEBGL_TEXTURE_LIMIT];
    bool valid = webgl_textures_read(
        texture_values, texture_count * WEBGL_TEXTURE_WORDS,
        sources, source_count,
        textures, &texture_count, stencil_packets != NULL);
    /* Resolve only after every potentially coercive JavaScript operation. */
    lxb_dom_node_t *node = valid ? webgl_resolve_canvas(bridge, handle) : NULL;
    uint8_t *surface = NULL;
    ImageCanvasCommitResult prepared = node == NULL
        ? IMAGE_CANVAS_COMMIT_REFUSED
        : images_prepare_canvas_surface_bounded(
              bridge->images, bridge->budget, node, width, height, &surface,
              CANVAS_2D_DEFAULT_SURFACE_BYTES,
              bridge->canvas_2d.maximum_publication_bytes);
    bool rendered = prepared != IMAGE_CANVAS_COMMIT_REFUSED && surface != NULL;
    bool needs_depth = false;
    size_t maximum_draw_vertices = 0u;
#if defined(__PSP__)
    bool software = stencil_packets != NULL;
#else
    bool software = true;
#endif
    for (size_t i = 0; rendered && i < command_count; i++) {
        const uint8_t *command = command_values
            + i * WEBGL_COMMAND_WORDS * sizeof(uint32_t);
        int kind = 0, mask = 0;
        bool draw = webgl_wire_i32(command, 28u) == 1;
        bool clear = webgl_integer_in_range(webgl_wire_i32(command, 0u),
                                          0, 1, &kind)
            && kind == 0
            && webgl_integer_in_range(webgl_wire_i32(command, 1u),
                                    0, INT_MAX, &mask)
            && (mask & WEBGL_DEPTH_BUFFER_BIT) != 0;
        if (draw || clear) needs_depth = true;
        if (software && webgl_wire_i32(command, 0u) == 1) {
            int32_t count = webgl_wire_i32(command, 3u);
            if (count < 0 || (uint32_t) count > WEBGL_VERTEX_LIMIT) {
                rendered = false;
                break;
            }
            if ((size_t) count > maximum_draw_vertices)
                maximum_draw_vertices = (size_t) count;
        }
    }
    uint16_t *depth = NULL;
    uint8_t *stencil = NULL;
    bool previously_painted = rendered && stencil_packets != NULL
        && images_canvas_webgl_begin(bridge->images, node,
                                     !preserve_drawing_buffer);
    bool discard_stencil_frame = stencil_packets != NULL
        && (reset_drawing_buffer || previously_painted
            || prepared == IMAGE_CANVAS_COMMIT_CREATED
            || prepared == IMAGE_CANVAS_COMMIT_RESIZED);
    if (rendered && (needs_depth || stencil_packets != NULL))
        rendered = images_prepare_canvas_attachments(
            bridge->images, bridge->budget, node, width, height,
            needs_depth ? &depth : NULL,
            stencil_packets != NULL ? &stencil : NULL, discard_stencil_frame);
    /* Before the drawing buffer takes part of a frame: painters keep
       showing the last complete one until the frame's last flush. */
    if (rendered && frame_open)
        images_canvas_frame_hold(bridge->images, bridge->budget, node);
    if (rendered) {
#if defined(__PSP__)
        if (stencil == NULL) {
            bool native_authoritative = false;
            rendered = webgl_render_ge(
                bridge, handle, surface, depth, width, height, command_values,
                command_count, sources, source_count,
                textures, texture_count, antialias, preserve_drawing_buffer,
                material_values, material_count, &native_authoritative);
            if (rendered && native_authoritative) {
                void *edram = sceGeEdramGetAddr();
                rendered = edram != NULL && images_set_canvas_native_surface(
                    bridge->images, node,
                    (const uint8_t *) edram + WEBGL_GE_COLOR_OFFSET,
                    PSP_DISPLAY_STRIDE * 4u,
                    psp_display_edram_content_epoch());
            }
        } else
#endif
        {
            /* Stencil and published alpha are independent. The GE's single
               shared byte cannot satisfy both with the existing presentation
               path. Opt-in stencil contexts use the bounded software lane. */
            if (discard_stencil_frame) {
                size_t pixels = (size_t) width * (size_t) height;
                memset(surface, 0, pixels * 4u);
                if (alpha_mode == 0)
                    for (size_t i = 3u; i < pixels * 4u; i += 4u) surface[i] = 255u;
            }
            rendered = webgl_render_software(
                bridge->budget, surface, depth, width, height, command_values,
                command_count, sources, source_count,
                textures, texture_count, antialias && stencil == NULL,
                material_values, material_count, stencil, stencil_packets,
                alpha_mode != 0, maximum_draw_vertices);
        }
    }
    JS_FreeValue(context, stencil_buffer);
    JS_FreeValue(context, texture_buffer);
    JS_FreeValue(context, material_buffer);
    webgl_sources_release(context, sources, source_count);
    JS_FreeValue(context, command_buffer);
    if (!rendered) return JS_NewInt32(context, 0);
    if (!frame_open) (void) images_canvas_frame_publish(bridge->images, node);
    (void) images_set_webgl_canvas_alpha(bridge->images, node,
                                         alpha_mode == 0, alpha_mode == 2);
    if (bridge_node_is_connected(node)) js_rt_bridge_note_canvas_mutation(
        bridge, node, prepared == IMAGE_CANVAS_COMMIT_UPDATED);
    return JS_NewInt32(context, 1);
}

#if defined(__PSP__) && defined(TILEFINCH_PSP_VALIDATION_LOG)
JSValue js_webgl_render(JSContext *context, JSValueConst this_value,
                        int argc, JSValueConst *argv)
{
    DomBridge *bridge = JS_GetContextOpaque(context);
    ScriptRuntime *runtime = bridge == NULL ? NULL : bridge->host;
    js_rt_validation_cpu_enter(runtime, SCRIPT_RUNTIME_CPU_WEBGL);
    JSValue result = webgl_render_cpu_body(context, this_value, argc, argv);
    js_rt_validation_cpu_leave(runtime, SCRIPT_RUNTIME_CPU_WEBGL);
    return result;
}
#endif

JSValue js_webgl_snapshot(JSContext *context, JSValueConst this_value,
                          int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || bridge->images == NULL || argc < 1) return JS_NULL;
    int64_t handle = 0;
    if (JS_ToInt64(context, &handle, argv[0]) < 0) return JS_EXCEPTION;
    lxb_dom_node_t *node = webgl_resolve_canvas(bridge, handle);
#if defined(__PSP__)
    if (node != NULL) (void) images_materialize_canvas_native_surface(
        bridge->images, node);
#endif
    /* A canvas that drew pixels which are not origin-clean is never read
       back to script, whatever its context kind. */
    const ImageResource *image = node == NULL
            || js_rt_bridge_canvas_tainted(bridge, node) ? NULL
        : images_find_node(bridge->images, node);
    if (!image_resource_available(image) || !image->is_canvas
        || image->pixels == NULL || image->width <= 0 || image->height <= 0)
        return JS_NULL;
    /* Read the record before any JavaScript-visible object exists, and
       define rather than set: an Object.prototype setter would otherwise
       run page code that can grow the image table under `image`. */
    int width = image->width, height = image->height;
    size_t length = (size_t) width * (size_t) height * 4u;
    bool discarded = image->canvas_webgl_discard == IMAGE_WEBGL_BUFFER_DISCARDED;
    bool opaque = image->canvas_opaque, premultiplied = image->canvas_premultiplied;
    /* Passing NULL creates a zero-filled buffer. Leave the compositor's
       last completed image intact, just as readPixels() does. */
    JSValue pixels = JS_NewArrayBufferCopy(context,
        discarded ? NULL : image->pixels, length);
    if (JS_IsException(pixels)) return pixels;
    /* Canvas 2D consumers use straight RGBA; WebGL readPixels separately
       reads the untouched drawing buffer. */
    if ((discarded && opaque) || (!discarded && premultiplied)) {
        size_t copied = 0;
        uint8_t *destination = JS_GetArrayBuffer(context, &copied, pixels);
        for (size_t at = 0; destination && at < copied; at += 4u) {
            if (discarded) { destination[at + 3u] = 255u; continue; }
            unsigned alpha = destination[at + 3u];
            if (alpha == 255u) continue;
            for (size_t c = 0; c < 3u; c++)
                destination[at + c] = tilefinch_unpremultiply_u8(destination[at + c], alpha);
        }
    }
    JSValue result = JS_NewObject(context);
    if (JS_IsException(result)) {
        JS_FreeValue(context, pixels);
        return result;
    }
    if (JS_DefinePropertyValueStr(context, result, "width",
                                  JS_NewInt32(context, width),
                                  JS_PROP_C_W_E) < 0
        || JS_DefinePropertyValueStr(context, result, "height",
                                     JS_NewInt32(context, height),
                                     JS_PROP_C_W_E) < 0) {
        JS_FreeValue(context, pixels);
        JS_FreeValue(context, result);
        return JS_EXCEPTION;
    }
    if (JS_DefinePropertyValueStr(context, result, "pixels", pixels,
                                  JS_PROP_C_W_E) < 0) {
        JS_FreeValue(context, result);
        return JS_EXCEPTION;
    }
    return result;
}

JSValue js_webgl_read_pixels(JSContext *context, JSValueConst this_value,
                             int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || bridge->images == NULL || argc < 6) return JS_FALSE;
    int64_t handle = 0;
    int32_t x = 0, y = 0, width = 0, height = 0, alignment = 4;
    if (JS_ToInt64(context, &handle, argv[0]) < 0
        || JS_ToInt32(context, &x, argv[1]) < 0
        || JS_ToInt32(context, &y, argv[2]) < 0
        || JS_ToInt32(context, &width, argv[3]) < 0
        || JS_ToInt32(context, &height, argv[4]) < 0
        || (argc >= 7 && JS_ToInt32(context, &alignment, argv[6]) < 0))
        return JS_EXCEPTION;
    if (width < 0 || height < 0
        || width > (int32_t) WEBGL_PIXEL_LIMIT
        || height > (int32_t) WEBGL_PIXEL_LIMIT
        || (alignment != 1 && alignment != 2
            && alignment != 4 && alignment != 8)
        || (height != 0
            && (size_t) width > SIZE_MAX / (size_t) height)
        || (size_t) width * (size_t) height > WEBGL_PIXEL_LIMIT)
        return JS_FALSE;
    size_t offset = 0, length = 0, element_size = 0;
    JSValue buffer = JS_GetTypedArrayBuffer(
        context, argv[5], &offset, &length, &element_size);
    if (JS_IsException(buffer)) return buffer;
    size_t storage_length = 0;
    uint8_t *storage = JS_GetArrayBuffer(context, &storage_length, buffer);
    size_t row_bytes = (size_t) width * 4u;
    size_t row_stride = row_bytes;
    size_t remainder = row_bytes % (size_t) alignment;
    if (remainder != 0u) row_stride += (size_t) alignment - remainder;
    size_t required = height == 0 ? 0u
        : (size_t) (height - 1) * row_stride + row_bytes;
    bool valid = storage != NULL && element_size == 1u
        && offset <= storage_length && length <= storage_length - offset
        && required <= length;
    lxb_dom_node_t *node = valid ? webgl_resolve_canvas(bridge, handle) : NULL;
#if defined(__PSP__)
    if (node != NULL) (void) images_materialize_canvas_native_surface(
        bridge->images, node);
#endif
    const ImageResource *image = node == NULL
            || js_rt_bridge_canvas_tainted(bridge, node) ? NULL
        : images_find_node(bridge->images, node);
    if (!image_resource_available(image) || !image->is_canvas
        || image->pixels == NULL || image->width <= 0 || image->height <= 0)
        valid = false;
    if (valid) {
        /* WebGL readPixels has a bottom-left origin. Pixels outside the
           framebuffer leave the corresponding destination bytes untouched;
           rows inside the intersection are deliberately reversed here. */
        for (int row = 0; row < height; row++) {
            int64_t framebuffer_y = (int64_t) y + row;
            if (framebuffer_y < 0 || framebuffer_y >= image->height) continue;
            int64_t left = x < 0 ? 0 : x;
            int64_t requested_right = (int64_t) x + width;
            int64_t right = requested_right > image->width
                ? image->width : requested_right;
            if (right <= left) continue;
            size_t destination_x = (size_t) (left - x);
            size_t source_y = (size_t) (image->height - 1 - framebuffer_y);
            size_t copy_pixels = (size_t) (right - left);
            uint8_t *destination = storage + offset
                + (size_t) row * row_stride + destination_x * 4u;
            if (image->canvas_webgl_discard == IMAGE_WEBGL_BUFFER_DISCARDED) {
                memset(destination, 0, copy_pixels * 4u);
                if (image->canvas_opaque)
                    for (size_t i = 3u; i < copy_pixels * 4u; i += 4u)
                        destination[i] = 255u;
            } else memcpy(destination,
                image->pixels + (source_y * (size_t) image->width
                                 + (size_t) left) * 4u, copy_pixels * 4u);
        }
    }
    JS_FreeValue(context, buffer);
    return JS_NewBool(context, valid);
}

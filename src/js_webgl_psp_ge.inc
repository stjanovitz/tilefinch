#define WEBGL_GE_LIST_BYTES (64u * 1024u)
/* Scratch slots one flush may reserve: every vertex, LINE_LOOP closing
   and material doubling, plus a material draw's two spare slots. */
#define WEBGL_GE_SCRATCH_SLOT_LIMIT \
    (2u * (WEBGL_VERTEX_LIMIT + 2u * WEBGL_COMMAND_LIMIT))
#define WEBGL_GE_COLOR_OFFSET ((size_t) 0x0cc000)
#define WEBGL_GE_DEPTH_OFFSET ((size_t) 0x154000)
#define WEBGL_GE_TEXTURE_OFFSET ((size_t) 0x198000)
#define WEBGL_GE_UNCACHED UINT32_C(0x40000000)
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
#define WEBGL_GE_SYNC_TIMEOUT_US UINT64_C(50000)
static bool webgl_ge_stalled;

static bool webgl_ge_sync_bounded(void)
{
    uint64_t deadline = (uint64_t) sceKernelGetSystemTimeWide()
                        + WEBGL_GE_SYNC_TIMEOUT_US;
    while (sceGuSync(GU_SYNC_FINISH, GU_SYNC_NOWAIT) != 0) {
        if ((uint64_t) sceKernelGetSystemTimeWide() >= deadline) {
            webgl_ge_stalled = true;
            return false;
        }
        sceKernelDelayThread(500);
    }
    return true;
}

static void webgl_ge_list_make_room(void)
{
    if (webgl_ge_stalled) return;
    int used = sceGuCheckList();
    if (used >= 0 && (size_t) used <= WEBGL_GE_LIST_BYTES
        && WEBGL_GE_LIST_BYTES - (size_t) used >= WEBGL_GE_LIST_STEP_BYTES)
        return;
    sceGuFinish();
    if (!webgl_ge_sync_bounded()) return;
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
        TF_PROBE_ADD(webgl_direct_retired, 1);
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
            TF_PROBE_ADD(webgl_direct_draws, 1);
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
        TF_PROBE_ADD(webgl_native_metrics.geometry_cache_hit_vertices, (size_t) count);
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
                                capacity, &block)) {
            if (cacheable) webgl_ge_geometry_cache_abandon(bridge, slot);
            return false;
        }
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
    if (webgl_ge_stalled) { budget_free(budget, scratch); return false; }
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
        /* Invalidate every other realm's retained EDRAM surface reference
           before overwriting the shared EDRAM color buffer so cross-origin
           realms can never read this frame via readPixels()/toDataURL(). */
        psp_display_advance_edram_content_epoch();
        display_content_epoch = psp_display_edram_content_epoch();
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
        TF_PROBE_ADD(webgl_native_metrics.texture_cache_owner_resets, 1);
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
            TF_PROBE_ADD(webgl_native_metrics.texture_upload_bytes, bytes);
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
            sceGuFinish(); (void) webgl_ge_sync_bounded(); budget_free(budget, scratch);
            return false;
        }
        int scissor_enabled = 0;
        if (!webgl_integer_in_range(webgl_wire_i32(command, 39u), 0, 1,
                                  &scissor_enabled)) {
            sceGuFinish(); (void) webgl_ge_sync_bounded(); budget_free(budget, scratch);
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
                sceGuFinish(); (void) webgl_ge_sync_bounded(); budget_free(budget, scratch);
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
            sceGuFinish(); (void) webgl_ge_sync_bounded(); budget_free(budget, scratch);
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
            sceGuFinish(); (void) webgl_ge_sync_bounded(); budget_free(budget, scratch);
            return false;
        }
        size_t stored_vertices = command_vertices * vertex_copies;
        if (vertex_cursor > ge_vertex_capacity
            || stored_vertices > ge_vertex_capacity - vertex_cursor) {
            sceGuFinish(); (void) webgl_ge_sync_bounded(); budget_free(budget, scratch);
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
                    TF_PROBE_ADD(webgl_direct_draws, 1);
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
                    if (cacheable)
                        webgl_ge_geometry_cache_abandon(bridge, cache_slot);
                    sceGuFinish(); (void) webgl_ge_sync_bounded();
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
            TF_PROBE_ADD(frame_matrix_loads, 1);
        } else {
            TF_PROBE_ADD(frame_matrix_loads_avoided, 1);
        }
        if (!view_identity_loaded) {
            sceGumMatrixMode(GU_VIEW);
            sceGumLoadMatrix(&webgl_ge_identity);
            view_identity_loaded = true;
            TF_PROBE_ADD(frame_matrix_loads, 1);
        } else {
            TF_PROBE_ADD(frame_matrix_loads_avoided, 1);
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
            TF_PROBE_ADD(frame_state_changes, 1);
        } else {
            TF_PROBE_ADD(frame_state_changes_avoided, 1);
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
            sceGuFinish(); (void) webgl_ge_sync_bounded(); budget_free(budget, scratch);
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
                sceGuFinish(); (void) webgl_ge_sync_bounded(); budget_free(budget, scratch);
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
                sceGuFinish(); (void) webgl_ge_sync_bounded(); budget_free(budget, scratch);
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
            sceGuFinish(); (void) webgl_ge_sync_bounded(); budget_free(budget, scratch);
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
                    sceGuFinish(); (void) webgl_ge_sync_bounded();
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
                sceGuFinish(); (void) webgl_ge_sync_bounded(); budget_free(budget, scratch);
                return false;
            }
            vertex_cursor += used;
            TF_PROBE_ADD(frame_draw_calls, 1);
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
            sceGuFinish(); (void) webgl_ge_sync_bounded(); budget_free(budget, scratch);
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
                sceGuFinish(); (void) webgl_ge_sync_bounded(); budget_free(budget, scratch);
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
                    sceGuFinish(); (void) webgl_ge_sync_bounded();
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
            TF_PROBE_ADD(webgl_tint_instances, draw.instance_count);
            TF_PROBE_ADD(webgl_tint_slices, distinct);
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
            TF_PROBE_ADD(frame_matrix_loads, 1);
            TF_PROBE_ADD(frame_draw_calls, 1);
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
    if (!webgl_ge_sync_bounded()) {
        memset(&webgl_ge_surface_owner, 0, sizeof(webgl_ge_surface_owner));
        psp_display_advance_edram_content_epoch();
        budget_free(budget, scratch);
        return false;
    }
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

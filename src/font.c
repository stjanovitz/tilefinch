#include "tilefinch/font.h"
#include "tilefinch/glyph_component.h"
#include "tilefinch/platform.h"
#include "tilefinch_test_faults.h"

#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define budget_malloc(b, s) budget_malloc_category((b), BUDGET_CATEGORY_RESOURCE, (s))
#define budget_calloc(b, n, s) budget_calloc_category((b), BUDGET_CATEGORY_RESOURCE, (n), (s))
#define budget_realloc(b, p, s) budget_realloc_category((b), BUDGET_CATEGORY_RESOURCE, (p), (s))
#define budget_alloc_array(b, n, s) budget_alloc_array_category((b), BUDGET_CATEGORY_RESOURCE, (n), (s))
#define budget_realloc_array(b, p, n, s) budget_realloc_array_category((b), BUDGET_CATEGORY_RESOURCE, (p), (n), (s))

#define STBTT_malloc(size, user) budget_malloc((Budget *) (user), (size))
#define STBTT_free(pointer, user) budget_free((Budget *) (user), (pointer))
#define STB_TRUETYPE_IMPLEMENTATION
#include <stb_truetype.h>

#ifdef TILEFINCH_HAVE_FREETYPE
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H
#include FT_MODULE_H
#include FT_SYSTEM_H
#include FT_MULTIPLE_MASTERS_H
#include FT_TRUETYPE_TABLES_H
#include <zlib.h>
#ifdef TILEFINCH_HAVE_BOUNDED_WOFF2
#include <brotli/decode.h>
#endif
#endif

#define WOFF_HEADER_BYTES 44u
#define SFNT_TRUETYPE_SIGNATURE UINT32_C(0x00010000)
#define WOFF_SIGNATURE UINT32_C(0x774f4646)
#define WOFF2_SIGNATURE UINT32_C(0x774f4632)

/* Big-endian sfnt fields, for font.c and the font_*.inc parts it includes. */
static unsigned read_be16(const unsigned char *data)
{
    return (unsigned) data[0] << 8 | data[1];
}

static uint32_t read_be32(const unsigned char *data)
{
    return (uint32_t) data[0] << 24 | (uint32_t) data[1] << 16
        | (uint32_t) data[2] << 8 | data[3];
}

static void write_be16(unsigned char *data, unsigned value)
{
    data[0] = (unsigned char) (value >> 8);
    data[1] = (unsigned char) value;
}

static void write_be32(unsigned char *data, uint32_t value)
{
    data[0] = (unsigned char) (value >> 24);
    data[1] = (unsigned char) (value >> 16);
    data[2] = (unsigned char) (value >> 8);
    data[3] = (unsigned char) value;
}
#ifdef TILEFINCH_HAVE_FREETYPE
static bool font_sfnt_has_usable_gpos(unsigned char *bytes, size_t length);
#endif

/* Internal reconstructed streams need only tables consumed by this unhinted
   outline backend. Preserve unknown tables; discard only APIs disabled in
   ftoption-tilefinch.h, and GSUB (the renderer does not use an OT shaper).
   Sort physical spans before compacting so tag order cannot overwrite input. */
int tilefinch_font_compact_sfnt(unsigned char *bytes, unsigned long *length)
{
    if (bytes == NULL || length == NULL || *length < 12) return -1;
    unsigned count = read_be16(bytes + 4);
    if (count == 0 || count > 256 || count > (*length - 12u) / 16u) return -1;
    struct { unsigned char entry[16]; bool keep; } tables[256];
    unsigned order[256], kept = 0;
    bool retain_gpos = true;
#ifdef TILEFINCH_HAVE_FREETYPE
    retain_gpos = font_sfnt_has_usable_gpos(bytes, (size_t)*length);
#endif
    size_t destination = 12u + 16u * count;
    for (unsigned i = 0; i < count; i++) {
        memcpy(tables[i].entry, bytes + 12u + i * 16u, 16);
        uint32_t tag = read_be32(tables[i].entry);
        tables[i].keep = tag != UINT32_C(0x47535542) /* GSUB */
            && (tag != UINT32_C(0x47504f53) || retain_gpos)
            && tag != UINT32_C(0x6e616d65) /* name */
            && tag != UINT32_C(0x6670676d) /* fpgm */
            && tag != UINT32_C(0x70726570) /* prep */
            && tag != UINT32_C(0x63767420) /* cvt */
            && tag != UINT32_C(0x44534947); /* DSIG */
        kept += tables[i].keep;
        order[i] = i;
        for (unsigned j = i; j > 0 && read_be32(tables[order[j]].entry + 8)
                 < read_be32(tables[order[j-1]].entry + 8); j--) {
            unsigned swap = order[j]; order[j] = order[j-1]; order[j-1] = swap;
        }
    }
    if (kept == 0) return -1;
    size_t previous_end = destination;
    for (unsigned i = 0; i < count; i++) {
        unsigned at = order[i]; unsigned char *entry = tables[at].entry;
        size_t offset = read_be32(entry + 8), size = read_be32(entry + 12);
        if (size == 0) continue;
        if (offset < previous_end || offset > *length || size > *length - offset) return -1;
        previous_end = offset + size;
        if (!tables[at].keep) continue;
        if (destination > offset || destination > *length
            || size > *length - destination) return -1;
        if (!tilefinch_platform_cooperate("font-sfnt", size)) return -1;
        memmove(bytes + destination, bytes + offset, size);
        write_be32(entry + 8, (uint32_t) destination);
        destination += size;
        while ((destination & 3u) && destination < *length) bytes[destination++] = 0;
    }
    unsigned out = 0;
    for (unsigned i = 0; i < count; i++) if (tables[i].keep)
        memcpy(bytes + 12u + 16u * out++, tables[i].entry, 16);
    write_be16(bytes + 4, kept);
    unsigned power = 1, selector = 0;
    while (power <= kept / 2u) { power *= 2u; selector++; }
    unsigned values[] = {power * 16u, selector, kept * 16u - power * 16u};
    for (unsigned i = 0; i < 3; i++) write_be16(bytes + 6 + i * 2, values[i]);
    *length = (unsigned long)destination;
    return 0;
}

#include "generated/font_fallback_bitmaps.inc"

static uint64_t face_generation;

uint64_t font_generation(void) { return face_generation; }

static uint64_t font_next_generation(void)
{
    if (++face_generation == 0) ++face_generation;
    return face_generation;
}

static bool face_adopt_trusted(FontFace *face, Budget *budget,
                               unsigned char *data, size_t data_length)
{
    if (face == NULL || budget == NULL || data == NULL || data_length == 0) {
        return false;
    }
    stbtt_fontinfo *info = budget_calloc(budget, 1, sizeof(*info));
    if (info == NULL) return false;
    int offset = stbtt_GetFontOffsetForIndex(data, 0);
    if (offset < 0 || !stbtt_InitFont(info, data, offset)) {
        budget_free(budget, info);
        return false;
    }
    info->userdata = budget;
    *face = (FontFace) {
        .budget = budget,
        .data = data,
        .data_length = data_length,
        .implementation = info,
        .backend = FONT_FACE_BACKEND_STB_TRUSTED,
        .loaded = true,
        .serial = font_next_generation()
    };
    return true;
}

struct FontFaceLoad {
    Budget *budget;
    FILE *file;
    unsigned char *data;
    size_t length;
    size_t offset;
};

FontFaceLoad *font_face_load_begin(
    Budget *budget, const char *path, size_t maximum_bytes)
{
    if (budget == NULL || path == NULL || path[0] == '\0'
        || maximum_bytes == 0) return NULL;
    FILE *file = fopen(path, "rb");
    if (file == NULL) return NULL;
#ifdef __PSP__
    /* Progressive loads read multi-kilobyte slices directly into load->data;
       bypass newlib's 1 KiB stdio buffer to avoid redundant Memory Stick reads. */
    (void) setvbuf(file, NULL, _IONBF, 0);
#endif
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return NULL;
    }
    long end = ftell(file);
    if (end <= 0 || (size_t) end > maximum_bytes
        || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return NULL;
    }
    FontFaceLoad *load = budget_calloc(budget, 1, sizeof(*load));
    unsigned char *data = budget_malloc(budget, (size_t) end);
    if (load == NULL || data == NULL) {
        budget_free(budget, data);
        budget_free(budget, load);
        fclose(file);
        return NULL;
    }
    load->budget = budget;
    load->file = file;
    load->data = data;
    load->length = (size_t) end;
    return load;
}

FontFaceLoadStatus font_face_load_pump(
    FontFaceLoad *load, size_t maximum_bytes, FontFace *face)
{
    if (load == NULL || load->budget == NULL || load->file == NULL
        || load->data == NULL || load->offset >= load->length
        || maximum_bytes == 0 || face == NULL || face->loaded) {
        return FONT_FACE_LOAD_FAILED;
    }
    size_t amount = load->length - load->offset;
    if (amount > maximum_bytes) amount = maximum_bytes;
    size_t received = fread(load->data + load->offset, 1, amount, load->file);
    if (received != amount || ferror(load->file) != 0) {
        return FONT_FACE_LOAD_FAILED;
    }
    load->offset += received;
    if (load->offset < load->length) return FONT_FACE_LOAD_PENDING;
    if (fclose(load->file) != 0) {
        load->file = NULL;
        return FONT_FACE_LOAD_FAILED;
    }
    load->file = NULL;
    if (!face_adopt_trusted(
            face, load->budget, load->data, load->length)) {
        return FONT_FACE_LOAD_FAILED;
    }
    load->data = NULL;
    return FONT_FACE_LOAD_COMPLETE;
}

void font_face_load_destroy(FontFaceLoad *load)
{
    if (load == NULL) return;
    Budget *budget = load->budget;
    if (load->file != NULL) fclose(load->file);
    budget_free(budget, load->data);
    budget_free(budget, load);
}

static bool face_load(FontFace *face, Budget *budget, const char *path,
                      size_t remaining)
{
    memset(face, 0, sizeof(*face));
    if (path == NULL || path[0] == '\0') return false;
    unsigned char *data = NULL;
    size_t data_length = 0;
    if (!tilefinch_platform_read_asset(budget, path, remaining, &data,
                                    &data_length)) return false;
    if (face_adopt_trusted(face, budget, data, data_length)) return true;
    budget_free(budget, data);
    return false;
}

#ifdef TILEFINCH_HAVE_FREETYPE
/* Decoder state for WOFF2 (Brotli) and packed outlines (zlib) is charged
   to the face's FreeType allocator, passed as the decoders' opaque. Both
   decoder APIs free through a (opaque, pointer) callback. */
static void *font_ft_allocate(void *opaque, size_t size)
{
    FT_Memory memory = opaque;
    return size > (size_t) LONG_MAX ? NULL
        : memory->alloc(memory, (long) size);
}

static void font_ft_release(void *opaque, void *allocation)
{
    FT_Memory memory = opaque;
    if (allocation != NULL) memory->free(memory, allocation);
}

#ifdef TILEFINCH_HAVE_BOUNDED_WOFF2
static void *woff2_allocate(void *opaque, size_t size)
{
    return size == 0 ? NULL : font_ft_allocate(opaque, size);
}

int tilefinch_font_woff2_cooperate(FT_ULong work)
{
    return tilefinch_platform_cooperate("font-woff2", (size_t) work);
}

/* Called only by the pinned FreeType patch. Both compressed input and
   produced output are sliced; malformed streams cannot spin without work.
   All decoder state is charged to the same capped face allocator. */
int tilefinch_font_woff2_decompress(FT_Memory memory, FT_Byte *output,
    FT_ULong output_length, const FT_Byte *input, FT_ULong input_length)
{
    BrotliDecoderState *decoder = BrotliDecoderCreateInstance(
        woff2_allocate, font_ft_release, memory);
    if (decoder == NULL) return -1;
    const uint8_t *next_input = input;
    uint8_t *next_output = output;
    size_t input_left = (size_t) input_length;
    size_t output_left = (size_t) output_length;
    int status = -1;
    for (unsigned turn = 0; turn < 4096u; turn++) {
        if (!tilefinch_font_woff2_cooperate(
                (FT_ULong) ((size_t) output_length - output_left))) break;
        size_t available_input = input_left < 16384u ? input_left : 16384u;
        size_t available_output = output_left < 16384u ? output_left : 16384u;
        size_t supplied_input = available_input, supplied_output = available_output;
        BrotliDecoderResult result = BrotliDecoderDecompressStream(decoder,
            &available_input, &next_input, &available_output, &next_output, NULL);
        size_t consumed = supplied_input - available_input;
        size_t produced = supplied_output - available_output;
        input_left -= consumed;
        output_left -= produced;
        if (result == BROTLI_DECODER_RESULT_SUCCESS) {
            if (input_left == 0 && output_left == 0) status = 0;
            break;
        }
        if (result == BROTLI_DECODER_RESULT_ERROR
            || (consumed == 0 && produced == 0)
            || (result == BROTLI_DECODER_RESULT_NEEDS_MORE_INPUT && input_left == 0)
            || (result == BROTLI_DECODER_RESULT_NEEDS_MORE_OUTPUT && output_left == 0))
            break;
    }
    BrotliDecoderDestroyInstance(decoder);
    return status;
}
#endif
#include "font_packed_stream.inc"
#include "font_gpos.inc"
static bool font_sfnt_has_usable_gpos(unsigned char *bytes, size_t length)
{
    /* FreeType's basic GPOS mode is disabled. Retain the complete table
       whenever our existing bounded kern reader can consume any plan;
       otherwise it is dead data, not an opportunity to apply partial kern. */
    FT_StreamRec stream = {0}; stream.base = bytes; stream.size = (FT_ULong)length;
    FT_FaceRec face = {0}; face.stream = &stream;
    FontGpos plans = {0}; gpos_initialize(&plans, &face);
    return plans.plans[0].count || plans.plans[1].count
        || plans.plans[2].count || plans.plans[3].count;
}
#define FONT_VARIATION_AXES 4u
#define FONT_VARIATION_INSTANCES 16u
#define FONT_VARIATION_ADVANCE_SLOTS 4u
/* ASCII advances measured for one (weight, optical size, pixel size)
   selection of the shared face, parked while another instance is active.
   A zero pixel size marks a free slot. */
typedef struct {
    int pixel_height_fixed;
    FT_Fixed optical;
    unsigned weight;
} FontVariationSelection;
typedef struct {
    FontVariationSelection selection;
    int advances[128];
    uint32_t valid[4];
} FontVariationAdvances;
typedef struct {
    FontFace instances[FONT_VARIATION_INSTANCES];
    FT_Fixed coordinates[FONT_VARIATION_AXES];
    FT_Fixed minimum, maximum;
    FT_Fixed optical_minimum, optical_maximum, optical_active;
    unsigned axes, weight_axis, count, active_weight;
    unsigned optical_axis;
    /* The selection the face's live ASCII advance cache belongs to (zero
       size: none), and the parked caches of recently used selections.
       Four parked caches cover a live selection plus four alternates. */
    FontVariationSelection live;
    FontVariationAdvances parked[FONT_VARIATION_ADVANCE_SLOTS];
    unsigned parked_next;
} FontVariations;
typedef struct {
    Budget *budget;
    size_t current_bytes;
    size_t maximum_bytes;
    size_t opening_bytes;
    struct FT_MemoryRec_ memory;
    FT_Library library;
    FT_Face face;
    /* The size the face is currently set to, so a run of loads at one
       pixel height (a chrome cache fill, a text run) pays FT_Set_Char_Size
       once rather than per glyph. Zero until first set. */
    int selected_pixel_height_fixed;
    /* Exact advances from the ordinary outline loader, at the selected size.
       Avoid loading outlines repeatedly just to measure ASCII prose. */
    int ascii_advances[128];
    uint32_t ascii_advance_valid[4];
    /* Unicode cmap selection is immutable for this face. UINT16_MAX cannot
       be a glyph index: accepted faces have at most 65535 glyphs. */
    uint16_t ascii_glyphs[128];
    unsigned references;
    bool has_pair_kerning;
    bool opening;
    FontPackedStream *packed;
    FontVariations *variations;
    FontGpos gpos;
} FreeTypeWebFace;

static FT_UInt freetype_char_index(FreeTypeWebFace *state, unsigned codepoint)
{
    if (codepoint < 128 && state->ascii_glyphs[codepoint] != UINT16_MAX)
        return state->ascii_glyphs[codepoint];
#ifdef TILEFINCH_TEST_FAULTS
    tilefinch_test_faults()->web_font_charmap_lookups++;
#endif
    FT_UInt glyph = FT_Get_Char_Index(state->face, codepoint);
    if (codepoint < 128) state->ascii_glyphs[codepoint] = (uint16_t) glyph;
    return glyph;
}

static int freetype_pair_kerning(FreeTypeWebFace *state,
    unsigned left, unsigned right, unsigned left_codepoint, unsigned right_codepoint)
{
    if (left == 0 || right == 0) return 0;
    int adjustment = 0;
    if (gpos_kerning(&state->gpos, left, right, left_codepoint, right_codepoint,
                     state->face->size->metrics.x_scale, &adjustment)) return adjustment;
    FT_Vector delta = {0};
    return FT_HAS_KERNING(state->face)
        && FT_Get_Kerning(state->face, left, right, FT_KERNING_UNFITTED, &delta) == 0
        ? (int) delta.x : 0;
}

static void *freetype_allocate(FT_Memory memory, long size)
{
    FreeTypeWebFace *state = memory == NULL ? NULL : memory->user;
    size_t limit = state == NULL ? 0 : state->opening
        ? state->opening_bytes : state->maximum_bytes;
    limit = limit > sizeof(*state) ? limit - sizeof(*state) : 0;
    if (state == NULL || size <= 0 || (size_t) size > limit
        || state->current_bytes > limit - (size_t) size) {
        return NULL;
    }
    void *allocation = budget_malloc(state->budget, (size_t) size);
    if (allocation != NULL) state->current_bytes += (size_t) size;
    return allocation;
}

static void freetype_release(FT_Memory memory, void *block)
{
    FreeTypeWebFace *state = memory == NULL ? NULL : memory->user;
    if (state == NULL || block == NULL) return;
    size_t size = budget_usable_size(block);
    if (size <= state->current_bytes) state->current_bytes -= size;
    else state->current_bytes = 0;
    budget_free(state->budget, block);
}

static void *freetype_reallocate(FT_Memory memory, long current_size,
                                 long requested_size, void *block)
{
    (void) current_size;
    FreeTypeWebFace *state = memory == NULL ? NULL : memory->user;
    if (state == NULL || requested_size <= 0) {
        if (state != NULL && block != NULL) freetype_release(memory, block);
        return NULL;
    }
    size_t previous = block == NULL ? 0 : budget_usable_size(block);
    size_t requested = (size_t) requested_size;
    size_t retained = previous <= state->current_bytes
                      ? state->current_bytes - previous : 0;
    size_t limit = state->opening ? state->opening_bytes : state->maximum_bytes;
    limit = limit > sizeof(*state) ? limit - sizeof(*state) : 0;
    if (requested > limit || retained > limit - requested) return NULL;
    void *replacement = budget_realloc(state->budget, block, requested);
    if (replacement != NULL) state->current_bytes = retained + requested;
    return replacement;
}

static void freetype_web_destroy(FreeTypeWebFace *state)
{
    if (state == NULL) return;
    Budget *budget = state->budget;
    if (state->face != NULL) FT_Done_Face(state->face);
    font_packed_destroy(state->packed);
    if (state->variations != NULL) freetype_release(&state->memory, state->variations);
    if (state->library != NULL) FT_Done_Library(state->library);
    budget_free(budget, state);
}

/* Whether what the opened face retains, and the working memory its glyphs
   need, fit its ceiling. A variable face builds each instance and its moved
   outlines in that memory, after a table of every glyph's variation offset:
   without room for them each glyph would be blank. `released` is what the
   face is about to give back. */
#define FONT_VARIABLE_GLYPH_BYTES (16u * 1024u)
/* What describing the axes adds before that. */
#define FONT_VARIABLE_SETUP_BYTES (8u * 1024u)
static bool freetype_face_fits(const FreeTypeWebFace *state, size_t maximum,
                               size_t released)
{
    size_t needed = sizeof(*state);
    if (FT_HAS_MULTIPLE_MASTERS(state->face)) {
        needed += FONT_VARIABLE_GLYPH_BYTES
            + (size_t) state->face->num_glyphs * sizeof(FT_ULong);
        if (state->variations == NULL) needed += FONT_VARIABLE_SETUP_BYTES;
    }
    return released <= state->current_bytes && needed <= maximum
        && state->current_bytes - released <= maximum - needed;
}

static bool freetype_prepare_variations(FreeTypeWebFace *state)
{
    if (!FT_HAS_MULTIPLE_MASTERS(state->face)) return true;
    /* Inspect fixed-size fvar counts before asking FreeType to allocate its
       axis/named-instance description. No named-instance UI is exposed. */
    FT_Byte header[16]; FT_ULong length = sizeof(header);
    if (FT_Load_Sfnt_Table(state->face, FT_MAKE_TAG('f','v','a','r'), 0, header, &length)
        || length != sizeof(header)) return false;
    unsigned axes = read_be16(header + 8);
    unsigned named = read_be16(header + 12);
    if (axes == 0 || axes > FONT_VARIATION_AXES || named > 32u) return false;
    FT_MM_Var *description = NULL;
    if (FT_Get_MM_Var(state->face, &description) || description == NULL) return false;
    bool valid = description->num_axis == axes;
    FontVariations *v = valid ? freetype_allocate(&state->memory, sizeof(*v)) : NULL;
    if (v != NULL) {
        memset(v, 0, sizeof(*v)); v->axes = axes; v->weight_axis = axes; v->optical_axis = axes;
        for (unsigned i = 0; i < axes; i++) {
            v->coordinates[i] = description->axis[i].def;
            if (description->axis[i].tag == FT_MAKE_TAG('w','g','h','t')) {
                v->weight_axis = i;
                v->minimum = description->axis[i].minimum;
                v->maximum = description->axis[i].maximum;
            }
            if (description->axis[i].tag == FT_MAKE_TAG('o','p','s','z')) {
                v->optical_axis = i;
                v->optical_minimum = description->axis[i].minimum;
                v->optical_maximum = description->axis[i].maximum;
                v->optical_active = description->axis[i].def;
            }
        }
    }
    FT_Done_MM_Var(state->library, description);
    if (v == NULL) return false;
    if (v->weight_axis == axes) { freetype_release(&state->memory, v); return true; }
    state->variations = v;
    return true;
}

static bool face_adopt_web(FontFace *output, Budget *budget,
                           unsigned char *data, size_t data_length,
                           size_t maximum_backend_bytes)
{
    FreeTypeWebFace *state = budget_calloc(budget, 1, sizeof(*state));
    if (state == NULL) return false;
    state->budget = budget;
    state->references = 1;
    memset(state->ascii_glyphs, 0xff, sizeof(state->ascii_glyphs));
    state->maximum_bytes = maximum_backend_bytes;
    state->opening_bytes = font_face_load_workspace_limit(maximum_backend_bytes);
    /* Only an otherwise-oversized reconstructed face needs the additional
       packing workspace. Ordinary fonts retain their existing admission and
       staging costs. The shared page Budget can still refuse any step. */
    if (data_length >= 20u
        && (read_be32(data) == WOFF_SIGNATURE || read_be32(data) == WOFF2_SIGNATURE)
        && read_be32(data + 16) > maximum_backend_bytes
        && state->opening_bytes < 2u * 1024u * 1024u) {
        state->opening_bytes = state->opening_bytes > 1024u * 1024u
            ? 2u * 1024u * 1024u : state->opening_bytes * 2u;
    }
    state->opening = true;
    state->memory.user = state;
    state->memory.alloc = freetype_allocate;
    state->memory.free = freetype_release;
    state->memory.realloc = freetype_reallocate;
    if (FT_New_Library(&state->memory, &state->library) != 0) {
        freetype_web_destroy(state);
        return false;
    }
    FT_Add_Default_Modules(state->library);
    FT_Error open_error = FT_New_Memory_Face(state->library, data, (FT_Long) data_length, 0,
                           &state->face);
    if (open_error != 0
        || !FT_IS_SCALABLE(state->face) || !FT_HAS_HORIZONTAL(state->face)
        || state->face->num_glyphs <= 0 || state->face->num_glyphs > 65535
        || state->face->units_per_EM < 16
        || state->face->units_per_EM > 16384
        || FT_Select_Charmap(state->face, FT_ENCODING_UNICODE) != 0) {
        freetype_web_destroy(state);
        return false;
    }
    /* A reconstructed font can exceed the retained ceiling even when its
       compressed response is small. Pack only that otherwise-refused case;
       ordinary faces keep their zero-copy memory stream. Reopening releases
       all FreeType views of the old stream before it can be freed. */
    if (!freetype_face_fits(state, maximum_backend_bytes, 0)) {
        FT_Stream source = state->face->stream;
        state->packed = font_packed_create(&state->memory, source, true);
        /* Kerning is the next thing to give up, before the face itself. */
        if (state->packed != NULL
            && !freetype_face_fits(state, maximum_backend_bytes, source->size)) {
            font_packed_destroy(state->packed);
            state->packed = font_packed_create(&state->memory, source, false);
        }
        if (state->packed != NULL) {
            FT_Done_Face(state->face);
            state->face = NULL;
            FT_Open_Args args = {.flags = FT_OPEN_STREAM,
                                .stream = &state->packed->stream};
            if (FT_Open_Face(state->library, &args, 0, &state->face) != 0
                || FT_Select_Charmap(state->face, FT_ENCODING_UNICODE) != 0) {
                freetype_web_destroy(state);
                return false;
            }
        }
    }
    if (!freetype_prepare_variations(state)) {
        freetype_web_destroy(state);
        return false;
    }
    state->opening = false;
    if (!freetype_face_fits(state, maximum_backend_bytes, 0)) {
        freetype_web_destroy(state);
        return false;
    }
    gpos_initialize(&state->gpos, state->face);
    state->has_pair_kerning = FT_HAS_KERNING(state->face)
        || state->gpos.plans[0].count != 0 || state->gpos.plans[1].count != 0
        || state->gpos.plans[2].count != 0 || state->gpos.plans[3].count != 0;
    *output = (FontFace) {
        .budget = budget,
        .data = data,
        .data_length = data_length,
        .implementation = state,
        .backend = FONT_FACE_BACKEND_FREETYPE_WEB,
        .loaded = true,
        .serial = font_next_generation()
    };
    return true;
}
#endif

size_t font_face_load_workspace_limit(size_t retained_limit)
{
    const size_t ceiling = 1024u * 1024u;
    if (retained_limit >= ceiling) return retained_limit;
    return retained_limit > ceiling / 4u ? ceiling : retained_limit * 4u;
}

bool font_face_load_encoded(FontFace *face, Budget *budget,
                            const unsigned char *data, size_t length,
                            size_t maximum_backend_bytes)
{
    if (face == NULL || budget == NULL || data == NULL || length < 4
        || length > (size_t) LONG_MAX
        || maximum_backend_bytes == 0 || face->loaded
        || face->data != NULL || face->implementation != NULL) return false;
    uint32_t signature = read_be32(data);
    if (signature == WOFF_SIGNATURE) {
        if (length < WOFF_HEADER_BYTES
            || read_be32(data + 4) != SFNT_TRUETYPE_SIGNATURE
            || read_be32(data + 8) != length
            || read_be32(data + 16) > font_face_load_workspace_limit(maximum_backend_bytes)) return false;
#ifdef TILEFINCH_HAVE_BOUNDED_WOFF2
    } else if (signature == WOFF2_SIGNATURE) {
        if (length < 48u || read_be32(data + 4) != SFNT_TRUETYPE_SIGNATURE
            || read_be32(data + 8) != length || data[14] != 0 || data[15] != 0
            || read_be16(data + 12) == 0
            || read_be16(data + 12) > 256u
            || read_be32(data + 16) < 12u
            || read_be32(data + 16) > font_face_load_workspace_limit(maximum_backend_bytes)
            || read_be32(data + 20) == 0
            || read_be32(data + 20) > length - 48u) return false;
#endif
    } else if (signature != SFNT_TRUETYPE_SIGNATURE
               || length > maximum_backend_bytes) {
        return false;
    }
#ifdef TILEFINCH_HAVE_FREETYPE
    unsigned char *encoded = budget_malloc(budget, length);
    if (encoded == NULL) return false;
    memcpy(encoded, data, length);
    if (face_adopt_web(face, budget, encoded, length,
                       maximum_backend_bytes)) return true;
    budget_free(budget, encoded);
#endif
    return false;
}

#ifndef __PSP__
size_t font_face_backend_bytes(const FontFace *face)
{
    if (face == NULL || face->budget == NULL || !face->loaded
        || face->implementation == NULL) return 0;
    size_t bytes = budget_usable_size(face->implementation);
#ifdef TILEFINCH_HAVE_FREETYPE
    if (face->backend == FONT_FACE_BACKEND_FREETYPE_WEB)
        bytes += ((const FreeTypeWebFace *) face->implementation)->current_bytes;
#endif
    return bytes;
}

size_t font_face_cached_ascii_advances(const FontFace *face)
{
    size_t count = 0;
#ifdef TILEFINCH_HAVE_FREETYPE
    if (face != NULL && face->loaded
        && face->backend == FONT_FACE_BACKEND_FREETYPE_WEB
        && face->implementation != NULL) {
        const FreeTypeWebFace *state = face->implementation;
        for (unsigned at = 0; at < 128; at++)
            count += (state->ascii_advance_valid[at >> 5] >> (at & 31u)) & 1u;
    }
#else
    (void) face;
#endif
    return count;
}
#endif

bool font_face_share_encoded(FontFace *destination, const FontFace *source,
    Budget *budget, const unsigned char *data, size_t length,
    size_t maximum_backend_bytes)
{
#ifdef TILEFINCH_HAVE_FREETYPE
    if (destination == NULL || source == NULL || budget == NULL || data == NULL
        || destination->loaded || destination->data != NULL
        || destination->implementation != NULL || !source->loaded
        || source->budget != budget || source->backend != FONT_FACE_BACKEND_FREETYPE_WEB
        || source->implementation == NULL || source->data == NULL
        || source->data_length != length) return false;
    FreeTypeWebFace *state = source->implementation;
    if (state->maximum_bytes != maximum_backend_bytes || state->references == 0
        || state->references >= TILEFINCH_WEB_FONT_FAMILY_LIMIT * TILEFINCH_WEB_FONT_WEIGHT_LIMIT
        || (source->data != data && memcmp(source->data, data, length) != 0)) return false;
    state->references++;
    *destination = *source;
    destination->serial = font_next_generation();
    return true;
#else
    (void) destination; (void) source; (void) budget; (void) data;
    (void) length; (void) maximum_backend_bytes;
    return false;
#endif
}

bool font_set_load(FontSet *fonts, Budget *budget,
                   const char *sans_path, const char *serif_path,
                   const char *sans_italic_path, const char *sans_bold_path,
                   const char *serif_bold_path,
                   const char *metric_sans_path,
                   const char *metric_sans_bold_path,
                   size_t max_total_bytes)
{
    if (fonts == NULL || budget == NULL || max_total_bytes == 0) return false;
    memset(fonts, 0, sizeof(*fonts));
    const FontSetFaceMask entries[] = {
        FONT_SET_FACE_SANS,
        FONT_SET_FACE_SERIF,
        FONT_SET_FACE_SANS_ITALIC,
        FONT_SET_FACE_SANS_BOLD,
        FONT_SET_FACE_SERIF_BOLD,
        FONT_SET_FACE_METRIC_SANS,
        FONT_SET_FACE_METRIC_SANS_BOLD
    };
    bool any = false;
    for (size_t at = 0; at < sizeof(entries) / sizeof(entries[0]); at++) {
        /* Preserve the historical all-font contract: a missing optional face
           does not discard the usable faces that precede or follow it. */
        if (font_set_load_selected(
                fonts, budget, sans_path, serif_path, sans_italic_path,
                sans_bold_path, serif_bold_path, metric_sans_path,
                metric_sans_bold_path, max_total_bytes, entries[at])) {
            any = true;
        }
    }
    return any;
}

size_t font_set_loaded_bytes(const FontSet *fonts)
{
    if (fonts == NULL) return 0;
    return fonts->sans.data_length + fonts->sans_bold.data_length
        + fonts->sans_italic.data_length + fonts->serif.data_length
        + fonts->serif_bold.data_length + fonts->metric_sans.data_length
        + fonts->metric_sans_bold.data_length;
}

static const FontSet *published_font_set;

static bool font_set_load_one(FontFace *face, Budget *budget,
                              const char *path, size_t maximum_total_bytes,
                              size_t loaded_bytes)
{
    if (face == NULL || budget == NULL) return false;
    if (face->loaded) return true;
    if (loaded_bytes >= maximum_total_bytes) return false;
    return face_load(face, budget, path, maximum_total_bytes - loaded_bytes);
}

bool font_set_load_selected(
    FontSet *fonts, Budget *budget, const char *sans_path,
    const char *serif_path, const char *sans_italic_path,
    const char *sans_bold_path, const char *serif_bold_path,
    const char *metric_sans_path, const char *metric_sans_bold_path,
    size_t max_total_bytes, FontSetFaceMask selected)
{
    if (fonts == NULL || budget == NULL || max_total_bytes == 0
        || (selected & ~FONT_SET_FACE_ALL) != 0) return false;
    struct FontLoadEntry {
        FontSetFaceMask bit;
        FontFace *face;
        const char *path;
    } entries[] = {
        { FONT_SET_FACE_SANS, &fonts->sans, sans_path },
        { FONT_SET_FACE_SERIF, &fonts->serif, serif_path },
        { FONT_SET_FACE_SANS_ITALIC, &fonts->sans_italic,
          sans_italic_path },
        { FONT_SET_FACE_SANS_BOLD, &fonts->sans_bold, sans_bold_path },
        { FONT_SET_FACE_SERIF_BOLD, &fonts->serif_bold,
          serif_bold_path },
        { FONT_SET_FACE_METRIC_SANS, &fonts->metric_sans,
          metric_sans_path },
        { FONT_SET_FACE_METRIC_SANS_BOLD, &fonts->metric_sans_bold,
          metric_sans_bold_path }
    };
    bool any = false;
    for (size_t at = 0; at < sizeof(entries) / sizeof(entries[0]); at++) {
        if ((selected & entries[at].bit) == 0) continue;
        if (!font_set_load_one(
                entries[at].face, budget, entries[at].path,
                max_total_bytes, font_set_loaded_bytes(fonts))) {
            return false;
        }
        any = true;
    }
    font_set_mark_bold_faces(fonts);
    return any || selected == 0;
}

void font_face_destroy(FontFace *face)
{
    if (face == NULL) return;
    if (face->loaded) (void) font_next_generation();
    if (face->budget != NULL) {
        if (face->backend == FONT_FACE_BACKEND_FREETYPE_WEB) {
#ifdef TILEFINCH_HAVE_FREETYPE
            FreeTypeWebFace *state = face->implementation;
            if (state != NULL && state->references > 1) {
                state->references--;
                memset(face, 0, sizeof(*face));
                return;
            }
            freetype_web_destroy((FreeTypeWebFace *) face->implementation);
#endif
        } else {
            budget_free(face->budget, face->implementation);
        }
        budget_free(face->budget, face->data);
    }
    memset(face, 0, sizeof(*face));
}


void font_set_publish(const FontSet *fonts)
{
    published_font_set = fonts;
}

void font_set_withdraw(const FontSet *fonts)
{
    if (published_font_set == fonts) published_font_set = NULL;
}

const FontSet *font_set_published(void)
{
    return published_font_set;
}

void font_set_destroy(FontSet *fonts)
{
    if (fonts == NULL) return;
    font_set_withdraw(fonts);
    font_face_destroy(&fonts->metric_sans_bold);
    font_face_destroy(&fonts->metric_sans);
    font_face_destroy(&fonts->serif_bold);
    font_face_destroy(&fonts->sans_bold);
    font_face_destroy(&fonts->sans_italic);
    font_face_destroy(&fonts->serif);
    font_face_destroy(&fonts->sans);
}

void web_font_set_destroy(WebFontSet *fonts)
{
    if (fonts == NULL) return;
    for (size_t i = 0; i < TILEFINCH_WEB_FONT_FAMILY_LIMIT; i++) {
        for (size_t face = 0; face < TILEFINCH_WEB_FONT_WEIGHT_LIMIT; face++)
            font_face_destroy(&fonts->families[i].faces[face]);
    }
    memset(fonts, 0, sizeof(*fonts));
}

bool font_family_web(unsigned slot, FontFamily fallback, FontFamily *family)
{
    if (family == NULL || slot >= TILEFINCH_WEB_FONT_FAMILY_LIMIT
        || fallback > FONT_METRIC_SERIF) return false;
    *family = (FontFamily) (TILEFINCH_WEB_FONT_BASE
               + slot * TILEFINCH_WEB_FONT_FAMILY_STRIDE + (unsigned) fallback);
    return true;
}

bool font_family_is_web(FontFamily family)
{
    unsigned value = (unsigned) family;
    return value >= TILEFINCH_WEB_FONT_BASE
        && value < TILEFINCH_WEB_FONT_BASE
                   + TILEFINCH_WEB_FONT_FAMILY_LIMIT
                     * TILEFINCH_WEB_FONT_FAMILY_STRIDE;
}

unsigned font_family_web_slot(FontFamily family)
{
    return font_family_is_web(family)
        ? ((unsigned) family - TILEFINCH_WEB_FONT_BASE)
            / TILEFINCH_WEB_FONT_FAMILY_STRIDE
        : TILEFINCH_WEB_FONT_FAMILY_LIMIT;
}

FontFamily font_family_web_fallback(FontFamily family)
{
    return font_family_is_web(family)
        ? (FontFamily) (((unsigned) family - TILEFINCH_WEB_FONT_BASE)
                         % TILEFINCH_WEB_FONT_FAMILY_STRIDE)
        : family;
}

FontFamily font_context_metric_family(
    const WebFontSet *web_fonts, FontFamily family, const FontFace *face)
{
    if (!font_family_is_web(family)) return family;
    unsigned slot = font_family_web_slot(family);
    if (web_fonts != NULL && slot < TILEFINCH_WEB_FONT_FAMILY_LIMIT) {
        const WebFontFamilyFaces *faces = &web_fonts->families[slot];
        /* Variable-weight instances are copies of the loaded slot face that
           share its backend, so they measure and paint with its metrics. */
        for (size_t at = 0; at < TILEFINCH_WEB_FONT_WEIGHT_LIMIT; at++) {
            const FontFace *loaded = &faces->faces[at];
            if (face == loaded
                || (face != NULL && loaded->loaded
                    && loaded->implementation != NULL
                    && face->implementation == loaded->implementation))
                return FONT_SANS;
        }
    }
    return font_family_web_fallback(family);
}

/* CSS Fonts 4: the 400..500 interval searches upwards through 500, then
   downwards, then above 500. Other weights search toward their outer edge
   before reversing direction. Scores preserve that ordering exactly. */
static unsigned font_weight_rank(unsigned requested, unsigned candidate)
{
    if (requested >= 400 && requested <= 500) {
        if (candidate >= requested && candidate <= 500)
            return candidate - requested;
        return candidate < requested ? 1000u + requested - candidate
            : 2000u + candidate - requested;
    }
    if (requested < 400)
        return candidate <= requested ? requested - candidate
            : 1000u + candidate - requested;
    return candidate >= requested ? candidate - requested
        : 1000u + requested - candidate;
}

unsigned font_weight_distance(unsigned weight, unsigned low, unsigned high)
{
    if (high < low) high = low;
    return font_weight_rank(weight, weight < low ? low
                                        : weight > high ? high : weight);
}

static unsigned font_family_matched_weight(const WebFontFamilyFaces *faces,
    size_t slot, unsigned requested)
{
    unsigned low = faces->weights[slot];
    if (low == 0) low = slot == 1 ? 700u : 400u;
    unsigned high = faces->weight_max[slot];
    if (high < low) high = low;
    return requested < low ? low : requested > high ? high : requested;
}

const FontFace *font_face_at_weight(const FontFace *face, unsigned weight)
{
    if (face == NULL || weight < 1 || weight > 1000) return face;
#ifdef TILEFINCH_HAVE_FREETYPE
    FreeTypeWebFace *state = face->backend == FONT_FACE_BACKEND_FREETYPE_WEB
        ? face->implementation : NULL;
    FontVariations *v = state == NULL ? NULL : state->variations;
    if (v != NULL) {
        unsigned nearest = 0, distance = UINT_MAX;
        for (unsigned i = 0; i < v->count; i++) {
            unsigned candidate = v->instances[i].authored_weight;
            if (candidate == weight) return &v->instances[i];
            unsigned d = candidate < weight ? weight-candidate : candidate-weight;
            if (d < distance) { distance = d; nearest = i; }
        }
        if (v->count == FONT_VARIATION_INSTANCES) return &v->instances[nearest];
        FontFace *instance = &v->instances[v->count++];
        *instance = *face;
        instance->authored_weight = (uint16_t)weight;
        instance->serial = font_next_generation();
        return instance;
    }
#else
    (void)weight;
#endif
    return face;
}

uint64_t web_font_set_shown_faces(const WebFontSet *fonts)
{
    uint64_t shown = 0;
    for (unsigned at = 0; fonts != NULL
         && at < TILEFINCH_WEB_FONT_FAMILY_LIMIT * TILEFINCH_WEB_FONT_WEIGHT_LIMIT; at++) {
        const WebFontFamilyFaces *family =
            &fonts->families[at / TILEFINCH_WEB_FONT_WEIGHT_LIMIT];
        unsigned slot = at % TILEFINCH_WEB_FONT_WEIGHT_LIMIT;
        if (family->faces[slot].loaded && (family->held >> slot & 1u) == 0)
            shown |= UINT64_C(1) << at;
    }
    return shown;
}

void web_font_set_show_faces(WebFontSet *fonts, uint64_t shown)
{
    if (fonts == NULL) return;
    uint64_t before = web_font_set_shown_faces(fonts);
    for (unsigned family = 0; family < TILEFINCH_WEB_FONT_FAMILY_LIMIT; family++) {
        WebFontFamilyFaces *faces = &fonts->families[family];
        faces->held = 0;
        for (unsigned slot = 0; slot < TILEFINCH_WEB_FONT_WEIGHT_LIMIT; slot++) {
            unsigned at = family * TILEFINCH_WEB_FONT_WEIGHT_LIMIT + slot;
            if (faces->faces[slot].loaded && (shown >> at & 1u) == 0)
                faces->held |= (uint8_t) (1u << slot);
        }
    }
    /* Text resolves to other faces now, as when one is loaded or retired. */
    if (web_font_set_shown_faces(fonts) != before) (void) font_next_generation();
}

bool web_font_set_holds_faces(const WebFontSet *fonts)
{
    for (unsigned family = 0; fonts != NULL
         && family < TILEFINCH_WEB_FONT_FAMILY_LIMIT; family++)
        if (fonts->families[family].held != 0) return true;
    return false;
}

size_t font_family_face_slot_at_weight(const WebFontFamilyFaces *faces,
    unsigned weight, bool loaded_only)
{
    if (faces == NULL) return SIZE_MAX;
    size_t selected = SIZE_MAX;
    unsigned rank = UINT_MAX;
    for (size_t at = 0; at < TILEFINCH_WEB_FONT_WEIGHT_LIMIT; at++) {
        if (loaded_only
            ? !faces->faces[at].loaded || (faces->held >> at & 1u) != 0
            : faces->weights[at] == 0 && !faces->faces[at].loaded) continue;
        unsigned declared = font_family_matched_weight(faces, at, weight);
        unsigned score = font_weight_rank(weight, declared);
        if (score < rank) { rank = score; selected = at; }
        if (rank == 0) break;
    }
    return selected;
}

uint8_t font_family_face_usage_mask(const WebFontFamilyFaces *faces, unsigned weight)
{
    size_t selected = font_family_face_slot_at_weight(faces, weight, false);
    size_t fallback = weight == 400 ? selected
        : font_family_face_slot_at_weight(faces, 400, false);
    uint8_t mask = selected == SIZE_MAX ? 0 : (uint8_t)(1u << selected);
    if (fallback != SIZE_MAX) mask |= (uint8_t)(1u << fallback);
    return mask;
}

const FontFace *font_context_face_at_weight(
    const FontSet *fonts, const WebFontSet *web_fonts, FontFamily family,
    bool italic, bool bold, unsigned weight)
{
    if (font_family_is_web(family)) {
        unsigned slot = font_family_web_slot(family);
        if (web_fonts != NULL && slot < TILEFINCH_WEB_FONT_FAMILY_LIMIT) {
            const WebFontFamilyFaces *faces = &web_fonts->families[slot];
            size_t selected = font_family_face_slot_at_weight(faces, weight, true);
            if (selected != SIZE_MAX) return font_face_at_weight(&faces->faces[selected],
                font_family_matched_weight(faces, selected, weight));
        }
        family = font_family_web_fallback(family);
    }
    return font_set_face_variant(fonts, family, italic, bold);
}

const FontFace *font_context_face(
    const FontSet *fonts, const WebFontSet *web_fonts, FontFamily family)
{
    return font_context_face_at_weight(fonts, web_fonts, family, false,
                                       false, 400u);
}

static bool font_context_face_is_bold(
    const FontSet *fonts, const WebFontSet *web_fonts,
    const FontFace *face)
{
    if (face == NULL) return false;
    if (face->authored_weight != 0) return face->authored_weight >= 600;
    if (web_fonts != NULL) {
        for (size_t i = 0; i < TILEFINCH_WEB_FONT_FAMILY_LIMIT; i++) {
            if (face == &web_fonts->families[i].bold) return true;
        }
    }
    return font_set_face_is_bold(fonts, face);
}

bool font_face_needs_synthetic_bold(const FontSet *fonts,
    const WebFontSet *web_fonts, const FontFace *face, unsigned weight)
{
    return weight >= TILEFINCH_FONT_BOLD_FACE_WEIGHT
        && (face == NULL || face->authored_weight == 0
            || face->authored_weight < weight)
        && !font_context_face_is_bold(fonts, web_fonts, face);
}

const FontFace *font_set_face(const FontSet *fonts, FontFamily family)
{
    if (fonts == NULL) return NULL;
    if ((family == FONT_METRIC_SANS || family == FONT_SYSTEM_SANS)
        && fonts->metric_sans.loaded) {
        return &fonts->metric_sans;
    }
    if ((family == FONT_SERIF || family == FONT_METRIC_SERIF)
        && fonts->serif.loaded) return &fonts->serif;
    if (fonts->sans.loaded) return &fonts->sans;
    return fonts->serif.loaded ? &fonts->serif : NULL;
}

const FontFace *font_set_face_style(const FontSet *fonts, FontFamily family,
                                    bool italic)
{
    return font_set_face_variant(fonts, family, italic, false);
}

const FontFace *font_set_face_variant(const FontSet *fonts, FontFamily family,
                                      bool italic, bool bold)
{
    if (fonts != NULL && bold) {
        if ((family == FONT_METRIC_SANS || family == FONT_SYSTEM_SANS)
            && fonts->metric_sans_bold.loaded) {
            return &fonts->metric_sans_bold;
        }
        bool serif = family == FONT_SERIF || family == FONT_METRIC_SERIF;
        if (serif && fonts->serif_bold.loaded) return &fonts->serif_bold;
        if (!italic && !serif && fonts->sans_bold.loaded) {
            return &fonts->sans_bold;
        }
    }
    if (fonts != NULL
        && (family == FONT_SANS || family == FONT_HUMANIST_SANS) && italic
        && fonts->sans_italic.loaded) return &fonts->sans_italic;
    return font_set_face(fonts, family);
}

void font_set_mark_bold_faces(FontSet *fonts)
{
    if (fonts == NULL) return;
    fonts->sans_bold.application_bold = fonts->sans_bold.loaded;
    fonts->serif_bold.application_bold = fonts->serif_bold.loaded;
    fonts->metric_sans_bold.application_bold = fonts->metric_sans_bold.loaded;
}

bool font_set_face_is_bold(const FontSet *fonts, const FontFace *face)
{
    return fonts != NULL && face != NULL
           && (face == &fonts->sans_bold || face == &fonts->serif_bold
               || face == &fonts->metric_sans_bold);
}

size_t font_utf8_next(const char *text, size_t remaining,
                      unsigned *codepoint)
{
    if (text == NULL || remaining == 0 || codepoint == NULL) return 0;
    const unsigned char *bytes = (const unsigned char *) text;
    unsigned value = bytes[0];
    size_t count = 1;
    if ((bytes[0] & 0xe0u) == 0xc0u) { value = bytes[0] & 0x1fu; count = 2; }
    else if ((bytes[0] & 0xf0u) == 0xe0u) { value = bytes[0] & 0x0fu; count = 3; }
    else if ((bytes[0] & 0xf8u) == 0xf0u) { value = bytes[0] & 0x07u; count = 4; }
    if (count > remaining) { *codepoint = 0xfffdu; return 1; }
    for (size_t i = 1; i < count; i++) {
        if ((bytes[i] & 0xc0u) != 0x80u) {
            *codepoint = 0xfffdu;
            return 1;
        }
        value = (value << 6) | (bytes[i] & 0x3fu);
    }
    if ((count == 1 && bytes[0] >= 0x80u)
        || (count == 2 && value < 0x80u) || (count == 3 && value < 0x800u)
        || (count == 4 && value < 0x10000u) || value > 0x10ffffu
        || (value >= 0xd800u && value <= 0xdfffu)) {
        *codepoint = 0xfffdu;
        return 1;
    }
    *codepoint = value;
    return count;
}

static const stbtt_fontinfo *font_info(const FontFace *face)
{
    return face != NULL && face->loaded
           && face->backend == FONT_FACE_BACKEND_STB_TRUSTED
           ? (const stbtt_fontinfo *) face->implementation : NULL;
}

#ifdef TILEFINCH_HAVE_FREETYPE
/* A variable face's instances share one ASCII advance cache. Once a new
   (weight, optical size, pixel size) selection is in place, swap in the
   advances parked for it and park the outgoing selection's, rather than
   reloading every outline whenever prose alternates instances. Returns
   false for a static face, whose cache the caller simply clears. */
static bool freetype_select_advances(FreeTypeWebFace *state)
{
    FontVariations *v = state->variations;
    if (v == NULL) return false;
    FontVariationSelection *live = &v->live;
    int size = state->selected_pixel_height_fixed;
    FT_Fixed optical = v->optical_active;
    unsigned weight = v->active_weight;
    if (live->pixel_height_fixed == size && live->optical == optical
        && live->weight == weight) return true;
    bool outgoing = live->pixel_height_fixed != 0
        && (state->ascii_advance_valid[0] | state->ascii_advance_valid[1]
            | state->ascii_advance_valid[2] | state->ascii_advance_valid[3]) != 0;
    FontVariationAdvances *slot = NULL;
    for (unsigned i = 0; i < FONT_VARIATION_ADVANCE_SLOTS && slot == NULL; i++) {
        FontVariationSelection *candidate = &v->parked[i].selection;
        if (candidate->pixel_height_fixed == size && candidate->optical == optical
            && candidate->weight == weight) slot = &v->parked[i];
    }
    if (slot != NULL) {
        for (unsigned i = 0; i < 128; i++) {
            int advance = slot->advances[i];
            slot->advances[i] = state->ascii_advances[i];
            state->ascii_advances[i] = advance;
        }
        for (unsigned i = 0; i < 4; i++) {
            uint32_t valid = slot->valid[i];
            slot->valid[i] = state->ascii_advance_valid[i];
            state->ascii_advance_valid[i] = valid;
        }
        slot->selection = *live;
        if (!outgoing) slot->selection.pixel_height_fixed = 0;
    } else {
        if (outgoing) {
            for (unsigned i = 0; i < FONT_VARIATION_ADVANCE_SLOTS && slot == NULL; i++)
                if (v->parked[i].selection.pixel_height_fixed == 0)
                    slot = &v->parked[i];
            if (slot == NULL)
                slot = &v->parked[v->parked_next++ % FONT_VARIATION_ADVANCE_SLOTS];
            slot->selection = *live;
            memcpy(slot->advances, state->ascii_advances, sizeof(slot->advances));
            memcpy(slot->valid, state->ascii_advance_valid, sizeof(slot->valid));
        }
        memset(state->ascii_advance_valid, 0, sizeof(state->ascii_advance_valid));
    }
    live->pixel_height_fixed = size;
    live->optical = optical;
    live->weight = weight;
    return true;
}

static FreeTypeWebFace *freetype_info(const FontFace *face)
{
    FreeTypeWebFace *state = face != NULL && face->loaded
           && face->backend == FONT_FACE_BACKEND_FREETYPE_WEB
           ? (FreeTypeWebFace *) face->implementation : NULL;
    FontVariations *v = state == NULL ? NULL : state->variations;
    if (v != NULL && face->authored_weight != 0
        && v->active_weight != face->authored_weight) {
        int64_t coordinate = (int64_t)face->authored_weight * 65536;
        if (coordinate < v->minimum) coordinate = v->minimum;
        if (coordinate > v->maximum) coordinate = v->maximum;
        v->coordinates[v->weight_axis] = (FT_Fixed)coordinate;
        if (!tilefinch_platform_cooperate("font-variation", face->authored_weight)
            || FT_Set_Var_Design_Coordinates(state->face, v->axes, v->coordinates)) {
            v->active_weight = 0;
            return NULL;
        }
        v->active_weight = face->authored_weight;
        gpos_select_instance(&state->gpos, state->face, v->axes,
                             v->active_weight, true);
        if (v->optical_axis < v->axes) v->optical_active = v->coordinates[v->optical_axis];
        /* The next size selection reconciles the ASCII advance cache. */
        state->selected_pixel_height_fixed = 0;
    }
    return state;
}

static bool freetype_set_pixel_height_fixed(FreeTypeWebFace *state,
                                            int pixel_height_fixed)
{
    if (state == NULL || state->face == NULL || pixel_height_fixed <= 0) {
        return false;
    }
    FontVariations *v = state->variations;
    if (v != NULL && v->optical_axis < v->axes) {
        /* CSS's default optical sizing follows the used text size. Other
           unexposed axes remain at the font's declared defaults. */
        FT_Fixed optical = (FT_Fixed)pixel_height_fixed * 1024L;
        if (optical < v->optical_minimum) optical = v->optical_minimum;
        if (optical > v->optical_maximum) optical = v->optical_maximum;
        if (optical != v->optical_active) {
            v->coordinates[v->optical_axis] = optical;
            if (!tilefinch_platform_cooperate("font-variation", (size_t)pixel_height_fixed)
                || FT_Set_Var_Design_Coordinates(state->face, v->axes, v->coordinates)) {
                v->active_weight = 0;
                v->optical_active = LONG_MIN;
                return false;
            }
            v->optical_active = optical;
            gpos_select_instance(&state->gpos, state->face, v->axes,
                                 v->active_weight, false);
            state->selected_pixel_height_fixed = 0;
        }
    }
    if (state->selected_pixel_height_fixed == pixel_height_fixed) return true;
    if (FT_Set_Char_Size(state->face, 0, (FT_F26Dot6) pixel_height_fixed,
                         72, 72) != 0) {
        state->selected_pixel_height_fixed = 0;
        memset(state->ascii_advance_valid, 0, sizeof(state->ascii_advance_valid));
        if (v != NULL) v->live.pixel_height_fixed = 0;
        return false;
    }
    state->selected_pixel_height_fixed = pixel_height_fixed;
    if (!freetype_select_advances(state))
        memset(state->ascii_advance_valid, 0, sizeof(state->ascii_advance_valid));
    return true;
}

static FT_Int32 freetype_outline_load_flags(void)
{
    return FT_LOAD_NO_HINTING | FT_LOAD_NO_AUTOHINT | FT_LOAD_NO_BITMAP
           | FT_LOAD_NO_SVG;
}

static int fixed_26_6_to_int(FT_Pos value)
{
#if LONG_MAX > INT_MAX
    if (value > INT_MAX) return INT_MAX;
    if (value < INT_MIN) return INT_MIN;
#endif
    return (int) value;
}
#endif

static int bounded_pixel_height_fixed(int pixel_height_fixed)
{
    return pixel_height_fixed > TILEFINCH_FONT_RASTER_PIXEL_LIMIT * 64
           ? TILEFINCH_FONT_RASTER_PIXEL_LIMIT * 64 : pixel_height_fixed;
}

#ifdef TILEFINCH_HAVE_FREETYPE
/* The size of a page face's own glyphs in text of a size. */
static int font_adjusted_height(const FontFace *face, int pixel_height_fixed)
{
    if (face->adjust.size == 0 || pixel_height_fixed <= 0)
        return pixel_height_fixed;
    int64_t size = (int64_t) pixel_height_fixed * (1000 + face->adjust.size)
        / 1000;
    return bounded_pixel_height_fixed(size < 1 ? 1 : (int) size);
}

/* The parts of a page face's line in text of a size, in 26.6 pixels. False
   without a design size. */
static bool font_page_line(const FontFace *face, FT_Face scalable,
                           int pixel_height_fixed, double *ascent,
                           double *descent, double *gap)
{
    if (scalable->units_per_EM <= 0) return false;
    const FontFaceAdjust *adjust = &face->adjust;
    double size = font_adjusted_height(face, pixel_height_fixed);
    double scale = size / scalable->units_per_EM;
    *ascent = adjust->ascent != 0 ? (adjust->ascent - 1) * size / 1000.0
        : scalable->ascender * scale;
    *descent = adjust->descent != 0 ? (adjust->descent - 1) * size / 1000.0
        : -scalable->descender * scale;
    *gap = adjust->line_gap != 0 ? (adjust->line_gap - 1) * size / 1000.0
        : scalable->height <= 0 ? 0.0
        : (scalable->height - scalable->ascender + scalable->descender)
            * scale;
    return true;
}
#endif

static int integer_pixel_height_to_fixed(int pixel_height)
{
    if (pixel_height <= 0) return pixel_height;
    return pixel_height >= TILEFINCH_FONT_RASTER_PIXEL_LIMIT
           ? TILEFINCH_FONT_RASTER_PIXEL_LIMIT * 64 : pixel_height * 64;
}

/*
 * The PSP application fonts are deliberately Latin subsets. Loading a CJK
 * fallback face merely to show a Korean video title would retain several
 * megabytes and compete directly with the offline voice model. Modern Hangul
 * syllables are compositional, so provide a tiny last-resort raster fallback:
 * decompose each precomposed syllable into its initial, vowel, and optional
 * final jamo and draw those strokes into one em square. This is intentionally
 * a fallback, not a replacement for an authored web font.
 */
static bool builtin_hangul_syllable(unsigned codepoint)
{
    return codepoint >= 0xac00u && codepoint <= 0xd7a3u;
}

static void hangul_plot(unsigned char *pixels, int side, int x, int y,
                        int thickness)
{
    for (int yy = y; yy < y + thickness; yy++) {
        for (int xx = x; xx < x + thickness; xx++) {
            if (xx >= 0 && yy >= 0 && xx < side && yy < side)
                pixels[(size_t) yy * (size_t) side + (size_t) xx] = 255;
        }
    }
}

static void hangul_line(unsigned char *pixels, int side,
                        int x0, int y0, int x1, int y1, int thickness)
{
    int dx = x1 > x0 ? x1 - x0 : x0 - x1;
    int sx = x0 < x1 ? 1 : -1;
    int dy = -(y1 > y0 ? y1 - y0 : y0 - y1);
    int sy = y0 < y1 ? 1 : -1;
    int error = dx + dy;
    for (;;) {
        hangul_plot(pixels, side, x0, y0, thickness);
        if (x0 == x1 && y0 == y1) break;
        int twice = error * 2;
        if (twice >= dy) {
            error += dy;
            x0 += sx;
        }
        if (twice <= dx) {
            error += dx;
            y0 += sy;
        }
    }
}

static void hangul_box(unsigned char *pixels, int side,
                       int x, int y, int width, int height, int thickness)
{
    if (width <= 0 || height <= 0) return;
    int right = x + width - 1;
    int bottom = y + height - 1;
    hangul_line(pixels, side, x, y, right, y, thickness);
    hangul_line(pixels, side, x, y, x, bottom, thickness);
    hangul_line(pixels, side, right, y, right, bottom, thickness);
    hangul_line(pixels, side, x, bottom, right, bottom, thickness);
}

static void hangul_consonant(unsigned char *pixels, int side, unsigned jamo,
                             int x, int y, int width, int height, int thick)
{
    if (width < 3 || height < 3) return;
    int r = x + width - 1, b = y + height - 1;
    int mx = x + width / 2, my = y + height / 2;
#define HLINE(ax, ay, bx, by) \
    hangul_line(pixels, side, (ax), (ay), (bx), (by), thick)
    switch (jamo) {
        case 0: /* giyeok */
            HLINE(x, y, r, y); HLINE(r, y, r, b); break;
        case 1: /* ssanggiyeok */
            hangul_consonant(pixels, side, 0, x, y,
                             width / 2, height, thick);
            hangul_consonant(pixels, side, 0, mx, y,
                             width - width / 2, height, thick);
            break;
        case 2: /* nieun */
            HLINE(x, y, x, b); HLINE(x, b, r, b); break;
        case 3: /* digeut */
            hangul_box(pixels, side, x, y, width, height, thick); break;
        case 4: /* ssangdigeut */
            hangul_box(pixels, side, x, y, width / 2, height, thick);
            hangul_box(pixels, side, mx, y,
                       width - width / 2, height, thick); break;
        case 5: /* rieul */
            HLINE(x, y, r, y); HLINE(r, y, r, my);
            HLINE(x, my, r, my); HLINE(x, my, x, b);
            HLINE(x, b, r, b); break;
        case 6: /* mieum */
            hangul_box(pixels, side, x, y, width, height, thick); break;
        case 7: /* bieup */
            hangul_box(pixels, side, x, y, width, height, thick);
            HLINE(x, my, r, my); break;
        case 8: /* ssangbieup */
            hangul_consonant(pixels, side, 7, x, y,
                             width / 2, height, thick);
            hangul_consonant(pixels, side, 7, mx, y,
                             width - width / 2, height, thick); break;
        case 9: /* siot */
            HLINE(x, b, mx, y); HLINE(mx, y, r, b); break;
        case 10: /* ssangsiot */
            hangul_consonant(pixels, side, 9, x, y,
                             width / 2, height, thick);
            hangul_consonant(pixels, side, 9, mx, y,
                             width - width / 2, height, thick); break;
        case 11: /* ieung */
            hangul_box(pixels, side, x, y, width, height, thick);
            hangul_plot(pixels, side, x, y, thick);
            hangul_plot(pixels, side, r, y, thick);
            hangul_plot(pixels, side, x, b, thick);
            hangul_plot(pixels, side, r, b, thick);
            break;
        case 12: /* jieut */
            HLINE(x, y, r, y);
            HLINE(x, b, mx, y + thick); HLINE(mx, y + thick, r, b); break;
        case 13: /* ssangjieut */
            hangul_consonant(pixels, side, 12, x, y,
                             width / 2, height, thick);
            hangul_consonant(pixels, side, 12, mx, y,
                             width - width / 2, height, thick); break;
        case 14: /* chieut */
            HLINE(x + width / 4, y, r - width / 4, y);
            HLINE(x, y + thick + 1, r, y + thick + 1);
            HLINE(x, b, mx, y + 2 * thick);
            HLINE(mx, y + 2 * thick, r, b); break;
        case 15: /* kieuk */
            HLINE(x, y, r, y); HLINE(r, y, r, b);
            HLINE(x, my, r, my); break;
        case 16: /* tieut */
            hangul_box(pixels, side, x, y, width, height, thick);
            HLINE(x, my, r, my); break;
        case 17: /* pieup */
            HLINE(x, y, r, y); HLINE(x, b, r, b);
            HLINE(x, my, r, my); HLINE(x, y, x, b);
            HLINE(r, y, r, b); break;
        case 18: /* hieuh */
            HLINE(x + width / 4, y, r - width / 4, y);
            HLINE(x, y + thick + 1, r, y + thick + 1);
            if (height > 2 * thick + 2)
                hangul_box(pixels, side, x + 1, y + 2 * thick + 1,
                           width - 2, height - 2 * thick - 1, thick);
            break;
        default:
            hangul_box(pixels, side, x, y, width, height, thick); break;
    }
#undef HLINE
}

static void hangul_vowel(unsigned char *pixels, int side, unsigned vowel,
                         int x, int y, int width, int height, int thick)
{
    int r = x + width - 1, b = y + height - 1;
    int mx = x + width / 2, my = y + height / 2;
#define VLINE(ax, ay, bx, by) \
    hangul_line(pixels, side, (ax), (ay), (bx), (by), thick)
    switch (vowel) {
        case 0: VLINE(mx, y, mx, b); VLINE(mx, my, r, my); break; /* a */
        case 1: VLINE(x, y, x, b); VLINE(x, my, mx, my);
                VLINE(r, y, r, b); break; /* ae */
        case 2: VLINE(mx, y, mx, b); VLINE(mx, my - 2, r, my - 2);
                VLINE(mx, my + 2, r, my + 2); break; /* ya */
        case 3: VLINE(x, y, x, b); VLINE(x, my - 2, mx, my - 2);
                VLINE(x, my + 2, mx, my + 2); VLINE(r, y, r, b); break;
        case 4: VLINE(x, my, mx, my); VLINE(mx, y, mx, b); break; /* eo */
        case 5: VLINE(x, y, x, b); VLINE(x, my, mx, my);
                VLINE(r, y, r, b); break; /* e */
        case 6: VLINE(x, my - 2, mx, my - 2);
                VLINE(x, my + 2, mx, my + 2); VLINE(mx, y, mx, b); break;
        case 7: VLINE(x, y, x, b); VLINE(x, my - 2, mx, my - 2);
                VLINE(x, my + 2, mx, my + 2); VLINE(r, y, r, b); break;
        case 8: VLINE(x, b, r, b); VLINE(mx, y, mx, b); break; /* o */
        case 9: VLINE(x, b, r, b); VLINE(mx, y, mx, b);
                VLINE(r, y, r, b); VLINE(r, my, r + 1, my); break;
        case 10: VLINE(x, b, r, b); VLINE(mx, y, mx, b);
                 VLINE(r - 1, y, r - 1, b); VLINE(r, y, r, b); break;
        case 11: VLINE(x, b, r, b); VLINE(mx, y, mx, b);
                 VLINE(r, y, r, b); break;
        case 12: VLINE(x, b, r, b); VLINE(mx - 2, y, mx - 2, b);
                 VLINE(mx + 2, y, mx + 2, b); break; /* yo */
        case 13: VLINE(x, y, r, y); VLINE(mx, y, mx, b); break; /* u */
        case 14: VLINE(x, y, r, y); VLINE(mx, y, mx, b);
                 VLINE(r, y, r, b); VLINE(mx, my, r, my); break;
        case 15: VLINE(x, y, r, y); VLINE(mx, y, mx, b);
                 VLINE(r - 1, y, r - 1, b); VLINE(r, y, r, b); break;
        case 16: VLINE(x, y, r, y); VLINE(mx, y, mx, b);
                 VLINE(r, y, r, b); break;
        case 17: VLINE(x, y, r, y); VLINE(mx - 2, y, mx - 2, b);
                 VLINE(mx + 2, y, mx + 2, b); break; /* yu */
        case 18: VLINE(x, my, r, my); break; /* eu */
        case 19: VLINE(x, my, r, my); VLINE(r, y, r, b); break; /* ui */
        case 20: VLINE(mx, y, mx, b); break; /* i */
        default: VLINE(mx, y, mx, b); break;
    }
#undef VLINE
}

static void hangul_final(unsigned char *pixels, int side, unsigned final,
                         int x, int y, int width, int height, int thick)
{
    static const int8_t single[28] = {
        -1, 0, 1, -2, 2, -2, -2, 3, 5, -2, -2, -2, -2, -2,
        -2, -2, 6, 7, -2, 9, 10, 11, 12, 14, 15, 16, 17, 18
    };
    static const uint8_t pair[28][2] = {
        {0,0},{0,0},{0,0},{0,9},{0,0},{2,12},{2,18},{0,0},
        {0,0},{5,0},{5,6},{5,7},{5,9},{5,16},{5,17},{5,18},
        {0,0},{0,0},{7,9},{0,0},{0,0},{0,0},{0,0},{0,0},
        {0,0},{0,0},{0,0},{0,0}
    };
    if (final >= 28u || final == 0) return;
    if (single[final] >= 0) {
        hangul_consonant(
            pixels, side, (unsigned) single[final],
            x, y, width, height, thick);
    } else {
        int half = width / 2;
        hangul_consonant(
            pixels, side, pair[final][0], x, y, half, height, thick);
        hangul_consonant(
            pixels, side, pair[final][1], x + half, y,
            width - half, height, thick);
    }
}

static bool builtin_hangul_glyph(const FontFace *face, unsigned codepoint,
                                 int pixel_height_fixed, bool bold,
                                 FontGlyph *glyph)
{
    if (!builtin_hangul_syllable(codepoint) || face == NULL
        || glyph == NULL) return false;
    int side = (pixel_height_fixed + 63) / 64;
    if (side < 8) side = 8;
    if (side > TILEFINCH_FONT_RASTER_PIXEL_LIMIT)
        side = TILEFINCH_FONT_RASTER_PIXEL_LIMIT;
    size_t bytes = (size_t) side * (size_t) side;
    unsigned char *pixels = budget_calloc(face->budget, bytes, 1);
    if (pixels == NULL) return false;

    unsigned syllable = codepoint - 0xac00u;
    unsigned initial = syllable / (21u * 28u);
    unsigned vowel = (syllable / 28u) % 21u;
    unsigned final = syllable % 28u;
    int thick = side >= 24 ? 2 : 1;
    if (bold && thick < 3) thick++;
    int margin = side >= 12 ? 1 : 0;
    int inner = side - margin * 2;
    int final_height = final == 0 ? 0 : (inner + 3) / 4;
    int body_height = inner - final_height;
    bool horizontal = vowel == 8u || vowel == 12u || vowel == 13u
        || vowel == 17u || vowel == 18u;
    if (horizontal) {
        int initial_height = (body_height * 3) / 5;
        hangul_consonant(
            pixels, side, initial, margin, margin,
            inner, initial_height, thick);
        hangul_vowel(
            pixels, side, vowel, margin,
            margin + initial_height, inner,
            body_height - initial_height, thick);
    } else {
        int initial_width = (inner * 3) / 5;
        hangul_consonant(
            pixels, side, initial, margin, margin,
            initial_width, body_height, thick);
        hangul_vowel(
            pixels, side, vowel, margin + initial_width, margin,
            inner - initial_width, body_height, thick);
    }
    if (final != 0) {
        hangul_final(
            pixels, side, final, margin, margin + body_height,
            inner, final_height, thick);
    }
    glyph->pixels = pixels;
    glyph->budget = face->budget;
    glyph->width = side;
    glyph->height = side;
    glyph->x_offset = 0;
    glyph->y_offset = -(side * 7) / 8;
    glyph->advance_fixed = pixel_height_fixed + (bold ? 22 : 0);
    glyph->advance = (glyph->advance_fixed + 32) / 64;
    return true;
}

typedef struct {
    const unsigned char *compressed;
    const uint32_t *block_offsets;
    size_t glyph_count;
    size_t glyph_index;
    unsigned source_width;
} BuiltinBitmap;

static bool builtin_bitmap_table_lookup(
    unsigned codepoint, const void *codepoints, bool codepoints_are_16_bit,
    size_t count,
    const unsigned char *narrow_bits, const uint32_t *block_offsets,
    const unsigned char *compressed,
    BuiltinBitmap *result)
{
    /* Most text lies outside both fallback tables. Reject it before the
       binary search; derive the bounds from the generated sorted data so
       additions to a pack cannot silently become unreachable. */
    if (count == 0) return false;
    unsigned first = codepoints_are_16_bit
        ? ((const uint16_t *) codepoints)[0]
        : ((const uint32_t *) codepoints)[0];
    unsigned last = codepoints_are_16_bit
        ? ((const uint16_t *) codepoints)[count - 1u]
        : ((const uint32_t *) codepoints)[count - 1u];
    if (codepoint < first || codepoint > last) return false;
    size_t low = 0;
    size_t high = count;
    while (low < high) {
        size_t middle = low + (high - low) / 2u;
        unsigned candidate = codepoints_are_16_bit
            ? ((const uint16_t *) codepoints)[middle]
            : ((const uint32_t *) codepoints)[middle];
        if (candidate < codepoint) low = middle + 1u;
        else high = middle;
    }
    if (low >= count) return false;
    unsigned found = codepoints_are_16_bit
        ? ((const uint16_t *) codepoints)[low]
        : ((const uint32_t *) codepoints)[low];
    if (found != codepoint) return false;
    if (result != NULL) {
        result->compressed = compressed;
        result->block_offsets = block_offsets;
        result->glyph_count = count;
        result->glyph_index = low;
        result->source_width =
            (narrow_bits[low / 8u] & (1u << (low & 7u))) != 0 ? 8u : 16u;
    }
    return true;
}

static bool builtin_bitmap_lookup(unsigned codepoint, BuiltinBitmap *result)
{
    if (codepoint <= UINT16_MAX) {
        if (builtin_bitmap_table_lookup(
                codepoint, builtin_cjk_codepoints, true, BUILTIN_CJK_COUNT,
                builtin_cjk_narrow_bits, builtin_cjk_block_offsets,
                builtin_cjk_compressed, result)) {
            return true;
        }
    }
    return builtin_bitmap_table_lookup(
        codepoint, builtin_emoji_codepoints, false, BUILTIN_EMOJI_COUNT,
        builtin_emoji_narrow_bits, builtin_emoji_block_offsets,
        builtin_emoji_compressed, result);
}

static TilefinchGlyphProvider *optional_glyph_provider;
static uint64_t optional_glyph_bindings;

bool font_optional_glyph_provider_install(TilefinchGlyphProvider *provider)
{
    if (provider == NULL || (optional_glyph_provider != NULL
        && optional_glyph_provider != provider)) return false;
    if (optional_glyph_provider != provider) {
        (void) font_next_generation();
        optional_glyph_bindings++;
    }
    optional_glyph_provider = provider;
    return true;
}

bool font_optional_glyph_provider_uninstall(TilefinchGlyphProvider *provider)
{
    if (provider == NULL || optional_glyph_provider != provider) return false;
    (void) font_next_generation();
    optional_glyph_bindings++;
    optional_glyph_provider = NULL;
    return true;
}

uint64_t font_optional_glyph_generation(void)
{
    /* A bound provider only ever gains packs (at most
       TILEFINCH_GLYPH_COMPONENT_PACK_LIMIT); removing or reordering one
       replaces the provider, which is a new binding. */
    size_t packs = optional_glyph_provider == NULL ? 0u
        : tilefinch_glyph_provider_pack_count(optional_glyph_provider);
    return optional_glyph_bindings * 8u + (uint64_t) (packs & 7u);
}

static bool optional_fallback_key(unsigned codepoint, uint32_t *key,
                                  unsigned *width, unsigned *height)
{
    uint32_t found = 0;
    if (optional_glyph_provider == NULL
        || !tilefinch_glyph_provider_has_codepoint(
            optional_glyph_provider, codepoint, &found, NULL)
        || !tilefinch_glyph_provider_metrics(
            optional_glyph_provider, found, width, height, NULL)) return false;
    if (key != NULL) *key = found;
    return true;
}

bool font_optional_glyph_match_sequence(
    const char *text, size_t length, size_t *used, unsigned *glyph_key)
{
    if (optional_glyph_provider == NULL || text == NULL || length == 0
        || used == NULL || glyph_key == NULL) return false;
    unsigned first = 0;
    size_t first_bytes = font_utf8_next(text, length, &first);
    size_t matched = 0;
    uint32_t key = 0;
    if (first_bytes == 0
        || !tilefinch_glyph_provider_match(
            optional_glyph_provider, text, length, &matched, &key, NULL)
        || matched <= first_bytes) return false;
    *used = matched;
    *glyph_key = key;
    return true;
}

/* U+0900-09FF at TEXT, or 0. All are three bytes; other text is never read. */
static unsigned indic_character(const char *text, size_t length)
{
    const unsigned char *at = (const unsigned char *) text;
    if (length < 3u || at[0] != 0xe0u || (at[1] & 0xfcu) != 0xa4u
        || (at[2] & 0xc0u) != 0x80u) return 0;
    return 0x0900u | ((at[1] & 3u) << 6) | (at[2] & 0x3fu);
}

static bool indic_consonant(unsigned c)
{
    return (c >= 0x0915u && c <= 0x0939u) || (c >= 0x0958u && c <= 0x095fu)
        || (c >= 0x0979u && c <= 0x097fu) || (c >= 0x0995u && c <= 0x09b9u)
        || (c >= 0x09dcu && c <= 0x09dfu) || c == 0x09f0u || c == 0x09f1u;
}

size_t font_indic_prebase_vowel(const char *text, size_t length)
{
    /* The longest conjunct either pack's cluster lists holds. */
    enum { CONSONANT_LIMIT = 5 };
    size_t at = 0;
    unsigned consonants = 0;
    for (;;) {
        if (!indic_consonant(indic_character(text + at, length - at)))
            return 0;
        at += 3u;
        unsigned next = indic_character(text + at, length - at);
        if (next == 0x093cu || next == 0x09bcu) {
            at += 3u;
            next = indic_character(text + at, length - at);
        }
        if (next == 0x093fu || next == 0x09bfu
            || next == 0x09c7u || next == 0x09c8u) break;
        if ((next != 0x094du && next != 0x09cdu)
            || ++consonants == CONSONANT_LIMIT) return 0;
        at += 3u;
    }
    /* Walk the cluster as the painter will. A sequence it reaches can draw the
       vowel itself; one that ends on the vowel leaves it alone. */
    for (size_t start = 0; start < at;) {
        size_t used = 0;
        unsigned key = 0;
        if (!font_optional_glyph_match_sequence(
                text + start, length - start, &used, &key)) used = 3u;
        else if (used > at - start) return 0;
        start += used;
    }
    return at;
}

bool font_optional_glyph_match_sequence_ending_at(
    const char *text, size_t end, size_t *start, unsigned *glyph_key)
{
    if (text == NULL || end == 0 || start == NULL || glyph_key == NULL)
        return false;
    size_t candidates[TILEFINCH_GLYPH_COMPONENT_SEQUENCE_CODEPOINT_LIMIT];
    size_t count = 0;
    size_t cursor = end;
    while (cursor > 0 && count < sizeof(candidates) / sizeof(candidates[0])) {
        cursor--;
        while (cursor > 0
               && ((unsigned char) text[cursor] & 0xc0u) == 0x80u) cursor--;
        candidates[count++] = cursor;
    }
    /* Try the longest possible suffix first. The provider's own bounded
       matcher then selects the longest catalog entry at that start. */
    while (count > 0) {
        size_t candidate = candidates[--count];
        size_t used = 0;
        unsigned key = 0;
        if (font_optional_glyph_match_sequence(
                text + candidate, end - candidate, &used, &key)
            && used == end - candidate) {
            *start = candidate;
            *glyph_key = key;
            return true;
        }
    }
    return false;
}

static bool optional_fallback_metrics(unsigned value, uint32_t *key,
                                      unsigned *width, unsigned *height)
{
    if (value <= 0x10ffffu)
        return optional_fallback_key(value, key, width, height);
    if (optional_glyph_provider == NULL
        || !tilefinch_glyph_provider_metrics(
            optional_glyph_provider, value, width, height, NULL)) return false;
    if (key != NULL) *key = value;
    return true;
}

typedef struct {
    const unsigned char *source;
    size_t block;
    size_t bytes;
    bool valid;
    unsigned char decoded[BUILTIN_BITMAP_BLOCK_GLYPHS * 32u];
} BuiltinBitmapCache;

/*
 * Font rasterization is owned by the main rendering thread. Four direct-map
 * slots retain 8 KiB total and bound every miss. This prevents common
 * alternating Kana/CJK blocks from repeatedly expanding one another after
 * the larger budget-owned raster cache is reclaimed.
 */
#define BUILTIN_BITMAP_CACHE_SLOTS 4u
_Static_assert(
    (BUILTIN_BITMAP_CACHE_SLOTS
     & (BUILTIN_BITMAP_CACHE_SLOTS - 1u)) == 0,
    "builtin bitmap cache slot count must be a power of two");
static BuiltinBitmapCache
    builtin_bitmap_cache[BUILTIN_BITMAP_CACHE_SLOTS];

static BuiltinBitmapCache *builtin_bitmap_decode_block(
    const BuiltinBitmap *bitmap)
{
    if (bitmap == NULL || bitmap->compressed == NULL
        || bitmap->block_offsets == NULL) return NULL;
    size_t block = bitmap->glyph_index / BUILTIN_BITMAP_BLOCK_GLYPHS;
    size_t slot = (block ^ ((uintptr_t) bitmap->compressed >> 4u))
        & (BUILTIN_BITMAP_CACHE_SLOTS - 1u);
    BuiltinBitmapCache *cache = &builtin_bitmap_cache[slot];
    if (cache->valid && cache->source == bitmap->compressed
        && cache->block == block) return cache;
    size_t first_glyph = block * BUILTIN_BITMAP_BLOCK_GLYPHS;
    if (first_glyph >= bitmap->glyph_count) return NULL;
    size_t glyphs = bitmap->glyph_count - first_glyph;
    if (glyphs > BUILTIN_BITMAP_BLOCK_GLYPHS)
        glyphs = BUILTIN_BITMAP_BLOCK_GLYPHS;
    size_t expected = glyphs * 32u;
    uint32_t source_at = bitmap->block_offsets[block];
    uint32_t source_end = bitmap->block_offsets[block + 1u];
    /* This direct-mapped slot may still describe an older valid block. The
       refill writes in place, so invalidate that identity before the first
       byte changes; malformed trusted data must leave a miss, not a valid
       cache key pointing at partially replaced pixels. */
    cache->valid = false;
    cache->bytes = 0;
    size_t output_at = 0;
    while (output_at < expected && source_at < source_end) {
        unsigned flags = bitmap->compressed[source_at++];
        for (unsigned bit = 0; bit < 8u && output_at < expected; bit++) {
            if ((flags & (1u << bit)) != 0) {
                if (source_at >= source_end) return NULL;
                cache->decoded[output_at++] =
                    bitmap->compressed[source_at++];
                continue;
            }
            if (source_end - source_at < 2u) return NULL;
            unsigned encoded =
                (unsigned) bitmap->compressed[source_at] << 8
                | bitmap->compressed[source_at + 1u];
            source_at += 2u;
            size_t distance = encoded & 0xfffu;
            size_t length = (encoded >> 12) + 3u;
            if (distance == 0 || distance > output_at
                || length > expected - output_at) return NULL;
            for (size_t copied = 0; copied < length; copied++) {
                cache->decoded[output_at] =
                    cache->decoded[output_at - distance];
                output_at++;
            }
        }
    }
    if (output_at != expected) return NULL;
    cache->source = bitmap->compressed;
    cache->block = block;
    cache->bytes = expected;
    cache->valid = true;
    return cache;
}

static bool builtin_bitmap_rows(const BuiltinBitmap *bitmap,
                                uint16_t rows[16])
{
    if (bitmap == NULL || rows == NULL) return false;
    BuiltinBitmapCache *cache = builtin_bitmap_decode_block(bitmap);
    if (cache == NULL) return false;
    size_t local = bitmap->glyph_index % BUILTIN_BITMAP_BLOCK_GLYPHS;
    size_t offset = local * 32u;
    if (offset > cache->bytes || cache->bytes - offset < 32u) return false;
    for (size_t row = 0; row < 16u; row++) {
        rows[row] =
            (uint16_t) cache->decoded[offset + row * 2u] << 8
            | cache->decoded[offset + row * 2u + 1u];
    }
    return true;
}

bool font_codepoint_default_ignorable(unsigned codepoint)
{
    return codepoint == 0x00adu || codepoint == 0x034fu
        || codepoint == 0x061cu || codepoint == 0xfeffu
        || (codepoint >= 0x180bu && codepoint <= 0x180fu)
        || (codepoint >= 0x200bu && codepoint <= 0x200fu)
        || (codepoint >= 0x202au && codepoint <= 0x202eu)
        || (codepoint >= 0x2060u && codepoint <= 0x206fu)
        || (codepoint >= 0xfe00u && codepoint <= 0xfe0fu)
        || (codepoint >= 0x1bca0u && codepoint <= 0x1bca3u)
        || (codepoint >= 0x1d173u && codepoint <= 0x1d17au)
        || (codepoint >= 0xe0100u && codepoint <= 0xe01efu);
}

static bool builtin_fallback_supported(unsigned codepoint)
{
    return font_codepoint_default_ignorable(codepoint)
        || builtin_hangul_syllable(codepoint)
        /* A tiny procedural fallback for the navigation/search subset used
           by common web icon fonts. It keeps critical mobile controls
           legible while their optional WOFF is still loading. */
        || codepoint == 0xe0d5u || codepoint == 0xe700u
        || codepoint == 0xe70du || codepoint == 0xe721u
        || codepoint == 0x25b2u || codepoint == 0x25b3u
        || builtin_bitmap_lookup(codepoint, NULL);
}

static bool builtin_navigation_icon(unsigned codepoint)
{
    return codepoint == 0xe0d5u || codepoint == 0xe700u
        || codepoint == 0xe70du || codepoint == 0xe721u
        || codepoint == 0x25b2u || codepoint == 0x25b3u;
}

/* A pack stores one weight, so its monochrome glyphs need emboldening whenever
   the text is bold, including when the text's own face is a real bold face and
   so needs no synthesis for its own glyphs. Color glyphs have no weight. */
static bool optional_mono_bold(const FontFace *face, bool synthetic_bold,
                               TilefinchGlyphComponentKind kind)
{
    return kind == TILEFINCH_GLYPH_COMPONENT_MONO
        && (synthetic_bold
            || (face != NULL
                && (face->authored_weight != 0
                    ? face->authored_weight >= 600 : face->application_bold)));
}

bool font_codepoint_combining_mark(unsigned codepoint)
{
    static const uint16_t ranges[][2] = {
        {0x0300u, 0x036fu}, {0x0483u, 0x0489u}, {0x0591u, 0x05bdu},
        {0x05bfu, 0x05bfu}, {0x05c1u, 0x05c2u}, {0x05c4u, 0x05c5u},
        {0x05c7u, 0x05c7u}, {0x0610u, 0x061au}, {0x064bu, 0x065fu},
        {0x0670u, 0x0670u}, {0x06d6u, 0x06dcu}, {0x06dfu, 0x06e4u},
        {0x06e7u, 0x06e8u}, {0x06eau, 0x06edu}, {0x0898u, 0x089fu},
        {0x08cau, 0x08e1u}, {0x08e3u, 0x0902u}, {0x093au, 0x093au},
        {0x093cu, 0x093cu}, {0x0941u, 0x0948u}, {0x094du, 0x094du},
        {0x0951u, 0x0957u}, {0x0962u, 0x0963u}, {0x0981u, 0x0981u},
        {0x09bcu, 0x09bcu}, {0x09c1u, 0x09c4u}, {0x09cdu, 0x09cdu},
        {0x09e2u, 0x09e3u}, {0x09feu, 0x09feu}, {0x1ab0u, 0x1affu},
        {0x1dc0u, 0x1dffu}, {0x20d0u, 0x20f0u}, {0x2de0u, 0x2dffu},
        {0xa66fu, 0xa672u},
        {0xa674u, 0xa67du}, {0xa69eu, 0xa69fu}, {0xfb1eu, 0xfb1eu},
        {0xfe20u, 0xfe2fu},
    };
    if (codepoint < 0x0300u || codepoint > 0xfe2fu) return false;
    for (size_t at = 0; at < sizeof(ranges) / sizeof(ranges[0]); at++) {
        if (codepoint <= ranges[at][1]) return codepoint >= ranges[at][0];
    }
    return false;
}

static bool optional_fallback_advance_fixed(const FontFace *face,
                                            unsigned codepoint,
                                            int pixel_height_fixed,
                                            bool bold, int *advance)
{
    unsigned width = 0, height = 0;
    uint32_t key = 0;
    TilefinchGlyphComponentKind kind = TILEFINCH_GLYPH_COMPONENT_MONO;
    if (advance == NULL
        || !optional_fallback_metrics(codepoint, &key, &width, &height)
        || height == 0
        || !tilefinch_glyph_provider_metrics(
            optional_glyph_provider, key, NULL, NULL, &kind)) return false;
    /* A pack with column boxes stores a mark with its box ending at the pen, to
       be drawn back over the letter before it. A pack without them draws a mark
       as a glyph of its own, as it always has: its marks were fitted to the whole
       cell and cannot sit on a letter. */
    if (font_codepoint_combining_mark(codepoint)
        && tilefinch_glyph_provider_key_is_metric(
            optional_glyph_provider, key)) {
        *advance = 0;
        return true;
    }
    bool mono_bold = optional_mono_bold(face, bold, kind);
    /* A proportional cell gains the stroke's column; a full-width cell already
       has spare room around its centred ink. */
    bool wider = mono_bold && width < height;
    int64_t scaled = (int64_t) pixel_height_fixed * (width + (wider ? 1u : 0u));
    scaled = (scaled + (int64_t) height / 2) / height;
    scaled += bold || mono_bold ? (wider ? 0 : 22) : 0;
    *advance = scaled > INT_MAX ? INT_MAX : (int) scaled;
    return true;
}

static bool optional_sequence_advance_fixed(
    const FontFace *face, const char *text, size_t length,
    int pixel_height_fixed, bool bold, size_t *used, int *advance)
{
    unsigned key = 0;
    return font_optional_glyph_match_sequence(
               text, length, used, &key)
        && optional_fallback_advance_fixed(
               face, key, pixel_height_fixed, bold, advance);
}

/*
 * Whether this face can actually serve the codepoint, as opposed to being
 * willing to hand back something for it.
 *
 * font_glyph_load() reports success for a codepoint the face does not have:
 * both backends fall through to glyph index 0, and .notdef is a legal glyph.
 * DejaVuSans-Latin's is empty, so a missing character came back as a blank
 * cell with a real advance; DejaVuSans-Bold-Latin's is a box, so the same
 * character came back as tofu. Neither is distinguishable from a hit by the
 * return value, which is why the chrome's "known_missing" flag never fired on
 * a device and its designed substitutions never ran once fonts were loaded.
 * The cmap lookup is the only exact answer, so callers that need one ask
 * here.
 */
bool font_face_has_codepoint(const FontFace *face, unsigned codepoint)
{
    if (face == NULL) return false;
    if (codepoint > 0x10ffffu)
        return optional_fallback_metrics(codepoint, NULL, NULL, NULL);
    if (builtin_fallback_supported(codepoint)
        || optional_fallback_key(codepoint, NULL, NULL, NULL)) return true;
#ifdef TILEFINCH_HAVE_FREETYPE
    FreeTypeWebFace *freetype = freetype_info(face);
    if (freetype != NULL) {
        return freetype->face != NULL
            && freetype_char_index(freetype, codepoint) != 0;
    }
#endif
    const stbtt_fontinfo *info = font_info(face);
    return info != NULL
        && stbtt_FindGlyphIndex(info, (int) codepoint) != 0;
}

static bool builtin_fallback_advance_fixed(unsigned codepoint,
                                           int pixel_height_fixed,
                                           bool bold, int *advance)
{
    if (advance == NULL) return false;
    if (font_codepoint_default_ignorable(codepoint)) {
        *advance = 0;
        return true;
    }
    if (builtin_hangul_syllable(codepoint)) {
        *advance = pixel_height_fixed + (bold ? 22 : 0);
        return true;
    }
    if (builtin_navigation_icon(codepoint)) {
        *advance = pixel_height_fixed + (bold ? 22 : 0);
        return true;
    }
    BuiltinBitmap bitmap;
    if (!builtin_bitmap_lookup(codepoint, &bitmap)) return false;
    *advance = (int) (((int64_t) pixel_height_fixed
                       * (int64_t) bitmap.source_width + 8) / 16)
        + (bold ? (bitmap.source_width == 8u ? 11 : 22) : 0);
    return true;
}

/* The exact share of one output pixel covered by a monochrome cell, computed
   once at glyph creation. Between multiples of the cell, nearest sampling turns
   a one-pixel stem into one or two pixels depending on where it falls, and
   averaging every touched source pixel darkens small text, so the letters of a
   word differ in weight either way. A one-pixel mark always keeps some ink.
   Bold reads the cell with every stroke one column wider, so its weight stays
   in proportion to the size instead of being one output pixel at any size;
   the caller then passes a source one column wider than the stored glyph. */
static unsigned char optional_mono_coverage(
    const TilefinchGlyphSource *source, bool bold, unsigned width,
    unsigned height, unsigned x, unsigned y)
{
    unsigned ink = 0;
    for (unsigned sy = y * source->height / height;
         sy * height < (y + 1u) * source->height; sy++) {
        unsigned top = sy * height > y * source->height
            ? sy * height : y * source->height;
        unsigned bottom = (sy + 1u) * height < (y + 1u) * source->height
            ? (sy + 1u) * height : (y + 1u) * source->height;
        const uint8_t *row = source->pixels + sy * 2u;
        for (unsigned sx = x * source->width / width;
             sx * width < (x + 1u) * source->width; sx++) {
            unsigned column = source->first_column + sx;
            bool here = (!bold || sx + 1u < source->width)
                && (row[column >> 3u] & (0x80u >> (column & 7u))) != 0;
            bool before = bold && sx > 0
                && (row[(column - 1u) >> 3u]
                    & (0x80u >> ((column - 1u) & 7u))) != 0;
            if (!here && !before) continue;
            unsigned left = sx * width > x * source->width
                ? sx * width : x * source->width;
            unsigned right = (sx + 1u) * width < (x + 1u) * source->width
                ? (sx + 1u) * width : (x + 1u) * source->width;
            ink += (bottom - top) * (right - left);
        }
    }
    return (unsigned char) (ink * 255u / (source->width * source->height));
}

static bool optional_fallback_glyph(
    const FontFace *face, unsigned codepoint, int pixel_height_fixed,
    bool bold, FontGlyph *glyph, bool *pending)
{
    if (pending != NULL) *pending = false;
    uint32_t key = 0;
    unsigned source_width = 0, source_height = 0;
    if (face == NULL || glyph == NULL
        || !optional_fallback_metrics(
            codepoint, &key, &source_width, &source_height)) return false;
    TilefinchGlyphSource source;
    if (!tilefinch_glyph_provider_source(
            optional_glyph_provider, key, &source)) {
        if (pending != NULL) *pending = true;
        return false;
    }
    int height = (pixel_height_fixed + 63) / 64;
    if (height < 1) height = 1;
    if (height > TILEFINCH_FONT_RASTER_PIXEL_LIMIT)
        height = TILEFINCH_FONT_RASTER_PIXEL_LIMIT;
    bool mono_bold = optional_mono_bold(face, bold, source.kind);
    if (mono_bold) {
        source.width++;
        source_width++;
    }
    int width = (int) (((uint64_t) source_width * (unsigned) height
                        + source_height / 2u) / source_height);
    if (width < 1) width = 1;
    if ((size_t) width > SIZE_MAX / (size_t) height) return false;
    size_t pixels_count = (size_t) width * (size_t) height;
    unsigned char *coverage = budget_calloc(face->budget, pixels_count, 1);
    if (coverage == NULL) return false;
    uint16_t *colors = source.kind == TILEFINCH_GLYPH_COMPONENT_COLOR
        ? budget_alloc_array(face->budget, pixels_count, sizeof(*colors)) : NULL;
    if (source.kind == TILEFINCH_GLYPH_COMPONENT_COLOR && colors == NULL) {
        budget_free(face->budget, coverage);
        return false;
    }
    size_t source_pixels = (size_t) source.width * source.height;
    for (int y = 0; y < height; y++) {
        for (int x = 0; x < width; x++) {
            size_t output_at = (size_t) y * (size_t) width + (size_t) x;
            if (source.kind == TILEFINCH_GLYPH_COMPONENT_MONO) {
                coverage[output_at] = optional_mono_coverage(
                    &source, mono_bold, (unsigned) width, (unsigned) height,
                    (unsigned) x, (unsigned) y);
            } else {
                unsigned source_y =
                    (unsigned) y * source.height / (unsigned) height;
                unsigned source_x =
                    (unsigned) x * source.width / (unsigned) width;
                size_t source_at = (size_t) source_y * source.width + source_x;
                const uint8_t *color = source.pixels + source_at * 2u;
                colors[output_at] = (uint16_t) color[0] << 8 | color[1];
                coverage[output_at] = source.pixels[source_pixels * 2u
                                                     + source_at];
            }
        }
    }
    glyph->pixels = coverage;
    glyph->colors = colors;
    glyph->budget = face->budget;
    glyph->width = width;
    glyph->height = height;
    glyph->x_offset = source.baseline_rows != 0
            && font_codepoint_combining_mark(codepoint) ? -width : 0;
    glyph->y_offset = source.baseline_rows != 0
        ? -(int) ((unsigned) height * source.baseline_rows / source.height)
        : -(height * 7) / 8;
    if (!optional_fallback_advance_fixed(
            face, codepoint, pixel_height_fixed, bold, &glyph->advance_fixed)) {
        budget_free(face->budget, colors);
        budget_free(face->budget, coverage);
        memset(glyph, 0, sizeof(*glyph));
        return false;
    }
    glyph->advance = (glyph->advance_fixed + 32) / 64;
    return true;
}

static bool builtin_bitmap_glyph(const FontFace *face, unsigned codepoint,
                                 int pixel_height_fixed, bool bold,
                                 FontGlyph *glyph)
{
    if (face == NULL || glyph == NULL) return false;
    if (font_codepoint_default_ignorable(codepoint)) {
        glyph->budget = face->budget;
        return true;
    }
    BuiltinBitmap bitmap;
    if (!builtin_bitmap_lookup(codepoint, &bitmap)) return false;
    uint16_t rows[16];
    if (!builtin_bitmap_rows(&bitmap, rows)) return false;
    int height = (pixel_height_fixed + 63) / 64;
    if (height < 1) height = 1;
    if (height > TILEFINCH_FONT_RASTER_PIXEL_LIMIT)
        height = TILEFINCH_FONT_RASTER_PIXEL_LIMIT;
    /* The rows as bytes, to read them like an installed pack's glyph. */
    uint8_t cell[32];
    for (unsigned y = 0; y < 16u; y++) {
        cell[y * 2u] = (uint8_t) (rows[y] >> 8);
        cell[y * 2u + 1u] = (uint8_t) rows[y];
    }
    TilefinchGlyphSource source = {
        .pixels = cell, .width = bitmap.source_width + (bold ? 1u : 0u),
        .height = 16u, .kind = TILEFINCH_GLYPH_COMPONENT_MONO
    };
    int width = (int) ((source.width * (unsigned) height + 8u) / 16u);
    if (width < 1) width = 1;
    size_t bytes = (size_t) width * (size_t) height;
    unsigned char *pixels = budget_calloc(face->budget, bytes, 1);
    if (pixels == NULL) return false;
    for (int y = 0; y < height; y++)
        for (int x = 0; x < width; x++)
            pixels[(size_t) y * (size_t) width + (size_t) x] =
                optional_mono_coverage(&source, bold, (unsigned) width,
                                       (unsigned) height, (unsigned) x,
                                       (unsigned) y);
    glyph->pixels = pixels;
    glyph->budget = face->budget;
    glyph->width = width;
    glyph->height = height;
    glyph->x_offset = 0;
    glyph->y_offset = -(height * 7) / 8;
    if (!builtin_fallback_advance_fixed(
            codepoint, pixel_height_fixed, bold, &glyph->advance_fixed)) {
        budget_free(face->budget, pixels);
        memset(glyph, 0, sizeof(*glyph));
        return false;
    }
    glyph->advance = (glyph->advance_fixed + 32) / 64;
    return true;
}

static bool builtin_navigation_icon_glyph(
    const FontFace *face, unsigned codepoint, int pixel_height_fixed,
    bool bold, FontGlyph *glyph)
{
    if (face == NULL || glyph == NULL
        || !builtin_navigation_icon(codepoint)) return false;
    int side = (pixel_height_fixed + 63) / 64;
    if (side < 8) side = 8;
    if (side > TILEFINCH_FONT_RASTER_PIXEL_LIMIT)
        side = TILEFINCH_FONT_RASTER_PIXEL_LIMIT;
    size_t bytes = (size_t) side * (size_t) side;
    unsigned char *pixels = budget_calloc(face->budget, bytes, 1);
    if (pixels == NULL) return false;
    int thickness = bold ? 2 : 1;
    for (int y = 0; y < side; y++) {
        int sy = y * 16 / side;
        for (int x = 0; x < side; x++) {
            int sx = x * 16 / side;
            bool mark = false;
            if (codepoint == 0x25b2u || codepoint == 0x25b3u) {
                unsigned coverage = 0;
                for (int yy = 0; yy < 4; yy++) for (int xx = 0; xx < 4; xx++) {
                    int px = ((x * 4 + xx) * 64 + 32) / (side * 4);
                    int py = ((y * 4 + yy) * 64 + 32) / (side * 4);
                    int edge = (py - 12) * 20;
                    int distance = abs(px - 32) * 36;
                    coverage += py >= 12 && py <= 48 && distance <= edge
                        && (codepoint == 0x25b2u || py >= 44
                            || distance >= edge - (bold ? 160 : 100));
                }
                pixels[(size_t) y * side + x] = (unsigned char) ((coverage * 255u + 8u) / 16u);
                continue;
            } else if (codepoint == 0xe700u) {
                mark = sx >= 2 && sx <= 13
                    && (abs(sy - 4) <= thickness - 1
                        || abs(sy - 8) <= thickness - 1
                        || abs(sy - 12) <= thickness - 1);
            } else if (codepoint == 0xe721u) {
                int dx = sx - 6;
                int dy = sy - 6;
                int distance = dx * dx + dy * dy;
                mark = (distance >= 12 && distance <= 25)
                    || (sx >= 9 && sy >= 9 && abs(sx - sy) <= thickness);
            } else if (codepoint == 0xe70du) {
                mark = sy >= 5 && sy <= 10
                    && (abs((sx - 3) - (sy - 5)) <= thickness
                        || abs((13 - sx) - (sy - 5)) <= thickness);
            } else {
                mark = sx >= 4 && sx <= 11
                    && (abs((sy - 8) - (sx - 7)) <= thickness
                        || abs((8 - sy) - (sx - 7)) <= thickness);
            }
            if (mark) pixels[(size_t) y * (size_t) side + (size_t) x] = 255;
        }
    }
    glyph->pixels = pixels;
    glyph->budget = face->budget;
    glyph->width = side;
    glyph->height = side;
    glyph->x_offset = 0;
    glyph->y_offset = -(side * 7) / 8;
    glyph->advance_fixed = pixel_height_fixed + (bold ? 22 : 0);
    glyph->advance = (glyph->advance_fixed + 32) / 64;
    return true;
}

static bool builtin_fallback_glyph(const FontFace *face, unsigned codepoint,
                                   int pixel_height_fixed, bool bold,
                                   FontGlyph *glyph)
{
    if (builtin_hangul_syllable(codepoint))
        return builtin_hangul_glyph(
            face, codepoint, pixel_height_fixed, bold, glyph);
    if (builtin_navigation_icon(codepoint))
        return builtin_navigation_icon_glyph(
            face, codepoint, pixel_height_fixed, bold, glyph);
    return builtin_bitmap_glyph(
        face, codepoint, pixel_height_fixed, bold, glyph);
}

/* CSS font-size maps the font's em square to the requested pixel size.  The
   stb pixel-height helper maps ascent minus descent instead, which makes
   common fonts materially smaller than their CSS metrics. */
static float css_font_scale_fixed(const stbtt_fontinfo *info,
                                  int pixel_height_fixed)
{
    return stbtt_ScaleForMappingEmToPixels(
        info, (float) bounded_pixel_height_fixed(pixel_height_fixed) / 64.0f);
}

static int stb_units_per_em(const stbtt_fontinfo *info)
{
    if (info == NULL || info->data == NULL) return 0;
    const unsigned char *value = info->data + info->head + 18;
    return ((int) value[0] << 8) | value[1];
}

static bool font_width_accumulate(int64_t *total, int64_t delta)
{
    if (delta > 0 && *total > INT64_MAX - delta) {
        *total = INT64_MAX;
        return false;
    }
    if (delta < 0 && *total < INT64_MIN - delta) {
        *total = INT64_MIN;
        return false;
    }
    *total += delta;
    return true;
}

static int font_width_round_ratio(int64_t numerator, int64_t denominator)
{
    if (denominator <= 0) return -1;
    /* Text commands are normally short enough that their accumulated fixed
       advance and the font's bounded em denominator both fit in 32 bits.
       Keep that overwhelmingly common path on Allegrex's hardware divider;
       retain the wide path for long unbroken runs and unusual fonts. */
    if (numerator >= INT32_MIN && numerator <= INT32_MAX
        && denominator <= INT32_MAX) {
        int32_t narrow_numerator = (int32_t) numerator;
        int32_t narrow_denominator = (int32_t) denominator;
        int32_t quotient = narrow_numerator / narrow_denominator;
        int32_t remainder = narrow_numerator % narrow_denominator;
        if (remainder < 0) remainder = -remainder;
        int32_t halfway = narrow_denominator / 2
                          + narrow_denominator % 2;
        if (remainder >= halfway) {
            quotient += narrow_numerator < 0 ? -1 : 1;
        }
        return quotient;
    }
    int64_t quotient = numerator / denominator;
    int64_t remainder = numerator % denominator;
    if (remainder < 0) remainder = -remainder;
    int64_t halfway = denominator / 2 + denominator % 2;
    if (remainder >= halfway) {
        quotient += numerator < 0 ? -1 : 1;
    }
    if (quotient > INT_MAX) return INT_MAX;
    if (quotient < INT_MIN) return INT_MIN;
    return (int) quotient;
}

/* The application face that draws a character FACE, another of them, lacks: a
   symbol the metric family has, or the regular sans with its blank .notdef
   rather than the box of a bold or italic one. NULL keeps FACE. Only the two
   faces loaded at startup lend glyphs, so widths and glyphs cached under
   FACE's serial stay right when a deferred face arrives. */
static const FontFace *application_substitute_face(const FontFace *face,
                                                   unsigned codepoint)
{
    const FontSet *fonts = published_font_set;
    if (codepoint < 128u || fonts == NULL
        || (face != &fonts->sans && face != &fonts->sans_bold
            && face != &fonts->sans_italic && face != &fonts->serif
            && face != &fonts->serif_bold && face != &fonts->metric_sans
            && face != &fonts->metric_sans_bold)) return NULL;
    const FontFace *lenders[] = { &fonts->sans, &fonts->metric_sans };
    for (size_t i = 0; i < sizeof(lenders) / sizeof(lenders[0]); i++) {
        const stbtt_fontinfo *info = font_info(lenders[i]);
        if (lenders[i] != face && info != NULL
            && stbtt_FindGlyphIndex(info, (int) codepoint) != 0)
            return lenders[i];
    }
    return face != &fonts->sans && font_info(&fonts->sans) != NULL
        ? &fonts->sans : NULL;
}

/* The advance the glyph loader will report for a substitute's glyph. */
static bool substitute_advance_fixed(
    const FontFace *substitute, unsigned codepoint, int pixel_height_fixed,
    bool bold, int *advance)
{
    if (substitute == NULL) return false;
    const stbtt_fontinfo *info = font_info(substitute);
    int units = 0, units_per_em = stb_units_per_em(info);
    if (units_per_em <= 0) return false;
    stbtt_GetCodepointHMetrics(info, (int) codepoint, &units, NULL);
    *advance = font_width_round_ratio(
        (int64_t) units * pixel_height_fixed, units_per_em)
        + (bold ? 22 : 0);
    return true;
}

static bool application_substitute_advance_fixed(
    const FontFace *face, unsigned codepoint, int pixel_height_fixed,
    bool bold, int *advance)
{
    return substitute_advance_fixed(
        application_substitute_face(face, codepoint), codepoint,
        pixel_height_fixed, bold, advance);
}

#ifdef TILEFINCH_HAVE_FREETYPE
/* The application face that draws a character a page's font lacks, as the
   next family in a font-family list does. NULL when none has it. A font
   often covers one script only, or arrives as one subset of several. */
static __attribute__((noinline)) const FontFace *web_substitute_face(
    unsigned codepoint)
{
    const FontSet *fonts = published_font_set;
    if (fonts == NULL) return NULL;
    const FontFace *lenders[] = { &fonts->metric_sans, &fonts->sans };
    for (size_t i = 0; i < sizeof(lenders) / sizeof(lenders[0]); i++) {
        const stbtt_fontinfo *info = font_info(lenders[i]);
        if (info != NULL
            && stbtt_FindGlyphIndex(info, (int) codepoint) != 0)
            return lenders[i];
    }
    return NULL;
}

/* A lender has the regular weight only. */
static bool web_substitute_bold(const FontFace *face, bool bold)
{
    return bold || face->authored_weight >= TILEFINCH_FONT_BOLD_FACE_WEIGHT;
}
#endif

int font_text_width_at_size_fixed_mode(
    const FontFace *face, const char *text, size_t length,
    int pixel_height_fixed, bool bold, bool kerning)
{
    const stbtt_fontinfo *info = font_info(face);
    if (text == NULL || pixel_height_fixed < 0) return -1;
    if (pixel_height_fixed == 0) return 0;
#ifdef TILEFINCH_HAVE_FREETYPE
    FreeTypeWebFace *freetype = freetype_info(face);
    if (freetype != NULL) {
        pixel_height_fixed = bounded_pixel_height_fixed(pixel_height_fixed);
        if (!freetype_set_pixel_height_fixed(
                freetype, font_adjusted_height(face, pixel_height_fixed))) {
            return -1;
        }
        int64_t width = 0;
        FT_UInt previous = 0;
        unsigned previous_codepoint = 0;
        for (size_t at = 0; at < length;) {
            size_t sequence_used = 0;
            int sequence_advance = 0;
            if (optional_sequence_advance_fixed(
                    face, text + at, length - at, pixel_height_fixed, bold,
                    &sequence_used, &sequence_advance)) {
                width += sequence_advance;
                if (width > INT_MAX) return INT_MAX;
                previous = 0;
                at += sequence_used;
                continue;
            }
            unsigned codepoint = 0;
            size_t used = font_utf8_next(text + at, length - at,
                                         &codepoint);
            if (used == 0) break;
            if (font_codepoint_default_ignorable(codepoint)) {
                at += used;
                continue;
            }
            FT_UInt glyph = freetype_char_index(freetype, codepoint);
            int fallback_advance = 0;
            if (glyph == 0
                && (optional_fallback_advance_fixed(
                        face, codepoint, pixel_height_fixed, bold,
                        &fallback_advance)
                    || builtin_fallback_advance_fixed(
                        codepoint, pixel_height_fixed, bold,
                        &fallback_advance)
                    || substitute_advance_fixed(
                        web_substitute_face(codepoint), codepoint,
                        pixel_height_fixed, web_substitute_bold(face, bold),
                        &fallback_advance))) {
                width += fallback_advance;
                previous = 0;
                at += used;
                continue;
            }
            if (kerning && previous != 0 && glyph != 0 && freetype->has_pair_kerning)
                width += freetype_pair_kerning(freetype, previous, glyph,
                                               previous_codepoint, codepoint);
            uint32_t bit = UINT32_C(1) << (codepoint & 31u);
            int advance;
            if (codepoint < 128u
                && (freetype->ascii_advance_valid[codepoint >> 5] & bit) != 0) {
                advance = freetype->ascii_advances[codepoint];
            } else {
#ifdef TILEFINCH_TEST_FAULTS
                tilefinch_test_faults()->web_font_advance_loads++;
#endif
                if (FT_Load_Glyph(freetype->face, glyph,
                                  freetype_outline_load_flags()) != 0) return -1;
                advance = (int) freetype->face->glyph->advance.x;
                if (codepoint < 128u) {
                    freetype->ascii_advances[codepoint] = advance;
                    freetype->ascii_advance_valid[codepoint >> 5] |= bit;
                }
            }
            width += advance + (bold ? 22 : 0);
            if (width > INT_MAX) return INT_MAX;
            if (width < INT_MIN) return INT_MIN;
            previous = glyph;
            previous_codepoint = codepoint;
            at += used;
        }
        return (int) width;
    }
#endif
    if (info == NULL) return -1;
    pixel_height_fixed = bounded_pixel_height_fixed(pixel_height_fixed);
    int units_per_em = stb_units_per_em(info);
    if (units_per_em <= 0) return -1;
    /* Keep fifths in the denominator so synthetic bold's 0.35 px is the
       exact 112/5 of a 26.6 pixel. Native advances and kerning remain in font
       design units; one final round preserves run-level wrapping semantics. */
    int64_t denominator = (int64_t) units_per_em * 5;
    int64_t numerator = 0;
    unsigned previous = 0;
    int previous_glyph = 0;
    for (size_t at = 0; at < length;) {
        size_t sequence_used = 0;
        int sequence_advance = 0;
        if (optional_sequence_advance_fixed(
                face, text + at, length - at, pixel_height_fixed, bold,
                &sequence_used, &sequence_advance)) {
            if (!font_width_accumulate(
                    &numerator,
                    (int64_t) sequence_advance * denominator)) {
                return numerator < 0 ? INT_MIN : INT_MAX;
            }
            previous = 0;
            at += sequence_used;
            continue;
        }
        unsigned codepoint = 0;
        size_t used = font_utf8_next(text + at, length - at, &codepoint);
        if (used == 0) break;
        if (font_codepoint_default_ignorable(codepoint)) {
            at += used;
            continue;
        }
        int fallback_advance = 0;
        /* STB is used only for the deliberately Latin-subset application
           faces. Prefer the built-in glyph here: format-4 cmaps can alias
           supplementary code points into a bogus non-zero glyph index. */
        if (optional_fallback_advance_fixed(
                face, codepoint, pixel_height_fixed, bold, &fallback_advance)
            || builtin_fallback_advance_fixed(
                codepoint, pixel_height_fixed, bold, &fallback_advance)) {
            if (!font_width_accumulate(
                    &numerator, (int64_t) fallback_advance * denominator)) {
                return numerator < 0 ? INT_MIN : INT_MAX;
            }
            previous = 0;
            at += used;
            continue;
        }
        /* Resolve the cmap once: both kerning and advance use this glyph,
           and the next pair can reuse it. Keep the codepoint sentinel:
           U+0000 and fallback sequences intentionally break kerning. */
        int glyph = stbtt_FindGlyphIndex(info, (int) codepoint);
        if (glyph == 0 && application_substitute_advance_fixed(
                face, codepoint, pixel_height_fixed, bold,
                &fallback_advance)) {
            if (!font_width_accumulate(
                    &numerator, (int64_t) fallback_advance * denominator)) {
                return numerator < 0 ? INT_MIN : INT_MAX;
            }
            previous = 0;
            at += used;
            continue;
        }
        if (kerning && previous != 0) {
            int kerning = stbtt_GetGlyphKernAdvance(
                info, previous_glyph, glyph);
            if (!font_width_accumulate(
                    &numerator,
                    (int64_t) kerning * pixel_height_fixed * 5)) {
                return numerator < 0 ? INT_MIN : INT_MAX;
            }
        }
        int advance = 0;
        stbtt_GetGlyphHMetrics(info, glyph, &advance, NULL);
        int64_t delta = (int64_t) advance * pixel_height_fixed * 5
                        + (bold ? (int64_t) 112 * units_per_em : 0);
        if (!font_width_accumulate(&numerator, delta)) {
            return numerator < 0 ? INT_MIN : INT_MAX;
        }
        previous = codepoint;
        previous_glyph = glyph;
        at += used;
    }
    return font_width_round_ratio(numerator, denominator);
}

int font_text_width_at_size_fixed(const FontFace *face, const char *text,
                                  size_t length, int pixel_height_fixed,
                                  bool bold)
{
    return font_text_width_at_size_fixed_mode(
        face, text, length, pixel_height_fixed, bold, true);
}

/* Advance widths in 2048-unit em space for printable ASCII.  These are a
   compact, independently measured Verdana-compatible profile, not embedded
   font software.  Reusing the bundled DejaVu outlines keeps the PSP font
   allocation unchanged while preserving the wrapping of a common legacy web
   family.  Native DejaVu kerning remains active between these advances. */
static const uint16_t humanist_sans_regular_advances[95] = {
    720, 806, 940, 1676, 1302, 2204, 1488, 550, 930, 930,
    1302, 1676, 745, 930, 745, 930, 1302, 1302, 1302, 1302,
    1302, 1302, 1302, 1302, 1302, 1302, 930, 930, 1676, 1676,
    1676, 1117, 2048, 1400, 1404, 1430, 1578, 1295, 1177, 1588,
    1539, 862, 931, 1419, 1140, 1726, 1532, 1612, 1235, 1612,
    1424, 1400, 1262, 1499, 1400, 2025, 1403, 1260, 1403, 930,
    930, 930, 1676, 1302, 1302, 1230, 1276, 1067, 1276, 1220,
    720, 1276, 1296, 562, 705, 1212, 562, 1992, 1296, 1243,
    1276, 1276, 874, 1067, 807, 1296, 1212, 1676, 1212, 1212,
    1076, 1300, 930, 1300, 1676
};

static const uint16_t humanist_sans_bold_advances[95] = {
    700, 824, 1203, 1776, 1456, 2605, 1766, 680, 1113, 1113,
    1456, 1776, 740, 983, 740, 1412, 1456, 1456, 1456, 1456,
    1456, 1456, 1456, 1456, 1456, 1456, 824, 824, 1776, 1776,
    1776, 1263, 1974, 1590, 1560, 1482, 1700, 1399, 1332, 1661,
    1715, 1118, 1137, 1579, 1305, 1941, 1734, 1741, 1501, 1741,
    1602, 1455, 1396, 1663, 1564, 2311, 1564, 1509, 1417, 1113,
    1412, 1113, 1776, 1456, 1456, 1368, 1432, 1205, 1432, 1360,
    865, 1432, 1459, 700, 825, 1374, 700, 2167, 1459, 1406,
    1432, 1432, 1018, 1215, 933, 1459, 1331, 2006, 1370, 1333,
    1222, 1456, 1113, 1456, 1776
};

/* Independently measured modern system-sans advances in 2048-unit em
   space at 13px and 22px. Reuse the existing metric-sans
   outlines and Unicode fallback, as the humanist profile does. These are
   advances, not font software; platform-specific outlines and non-ASCII
   optical metrics remain with the existing fallback faces. */
static const uint16_t system_sans_advances[2][95] = {
    {
        470,565,874,1239,1239,1744,1387,538,694,694,
        865,1239,495,896,495,573,1241,904,1171,1222,
        1252,1206,1259,1118,1242,1259,495,495,1239,1239,
        1239,1001,1809,1314,1265,1410,1412,1149,1100,1462,
        1450,478,1032,1262,1092,1720,1450,1513,1215,1513,
        1255,1234,1217,1442,1310,1911,1319,1272,1282,694,
        573,694,1239,1110,1000,1052,1169,1059,1169,1082,
        654,1159,1128,438,436,1026,441,1686,1110,1121,
        1160,1159,677,985,653,1110,1022,1498,989,1027,
        1003,694,460,694,1239
    }, {
        439,662,1019,1315,1325,1940,1454,604,803,803,
        930,1325,573,921,573,627,1347,990,1250,1304,
        1340,1293,1342,1179,1348,1342,573,573,1325,1325,
        1325,1092,1832,1432,1338,1463,1455,1197,1146,1497,
        1522,570,1160,1368,1138,1783,1491,1550,1295,1550,
        1339,1311,1265,1476,1407,1996,1422,1380,1311,803,
        627,803,1325,1205,1000,1138,1251,1133,1250,1157,
        755,1241,1219,514,513,1139,523,1811,1205,1194,
        1243,1243,790,1080,759,1205,1110,1649,1108,1136,
        1070,803,527,803,1325
    }
};

static const uint16_t system_sans_small_advances[2][95] = {
    {
        564,625,966,1278,1278,1883,1445,596,770,770,
        954,1278,596,954,596,612,1278,938,1224,1272,
        1306,1254,1292,1154,1296,1292,596,596,1278,1278,
        1278,1038,1868,1368,1334,1454,1476,1208,1160,1517,
        1508,536,1090,1337,1151,1778,1508,1568,1289,1568,
        1326,1293,1286,1498,1368,1970,1378,1330,1343,770,
        612,770,1278,1183,1012,1118,1246,1134,1246,1158,
        729,1236,1193,494,493,1100,506,1770,1183,1198,
        1238,1236,768,1060,732,1183,1098,1574,1062,1100,
        1092,770,518,770,1278
    }, {
        516,718,1153,1363,1363,2109,1513,700,866,866,
        980,1363,700,980,700,673,1390,1036,1305,1358,
        1395,1347,1388,1226,1409,1388,700,700,1363,1363,
        1363,1129,1887,1488,1408,1506,1519,1262,1212,1545,
        1592,640,1219,1441,1206,1845,1561,1599,1368,1599,
        1410,1371,1340,1545,1465,2055,1482,1438,1372,866,
        673,866,1363,1273,1012,1196,1322,1191,1322,1219,
        824,1310,1283,576,576,1220,592,1897,1273,1257,
        1313,1314,879,1148,833,1273,1182,1723,1177,1211,
        1148,866,601,866,1363
    }
};

/* Advances of the common narrow serif, regular then bold, in 2048ths of an
   em. The bundled serif outlines are a quarter wider. */
static const uint16_t metric_serif_advances[2][95] = {
    {
        512, 682, 836, 1024, 1024, 1706, 1593, 369, 682, 682,
        1024, 1155, 512, 682, 512, 569, 1024, 1024, 1024, 1024,
        1024, 1024, 1024, 1024, 1024, 1024, 569, 569, 1155, 1155,
        1155, 909, 1886, 1479, 1366, 1366, 1479, 1251, 1139, 1479,
        1479, 682, 797, 1479, 1251, 1821, 1479, 1479, 1139, 1479,
        1366, 1139, 1251, 1479, 1479, 1933, 1479, 1479, 1251, 682,
        569, 682, 961, 1024, 682, 909, 1024, 909, 1024, 909,
        682, 1024, 1024, 569, 569, 1024, 569, 1593, 1024, 1024,
        1024, 1024, 682, 797, 569, 1024, 1024, 1479, 1024, 1024,
        909, 983, 410, 983, 1108
    }, {
        512, 682, 1137, 1024, 1024, 2048, 1706, 569, 682, 682,
        1024, 1167, 512, 682, 512, 569, 1024, 1024, 1024, 1024,
        1024, 1024, 1024, 1024, 1024, 1024, 682, 682, 1167, 1167,
        1167, 1024, 1905, 1479, 1366, 1479, 1479, 1366, 1251, 1593,
        1593, 797, 1024, 1593, 1366, 1933, 1479, 1593, 1251, 1593,
        1479, 1139, 1366, 1479, 1479, 2048, 1479, 1479, 1366, 682,
        569, 682, 1190, 1024, 682, 1024, 1139, 909, 1139, 909,
        682, 1024, 1139, 569, 682, 1139, 569, 1706, 1139, 1024,
        1139, 1139, 909, 797, 682, 1139, 1024, 1479, 1024, 1024,
        909, 807, 451, 807, 1065
    }
};

#include "font_system_pairs.inc"

unsigned font_family_fit(FontFamily family, bool bold)
{
    return family == FONT_SERIF ? FONT_FIT_SERIF
        : family == FONT_MONOSPACE ? FONT_FIT_MONOSPACE
        : family == FONT_METRIC_SERIF
            ? (bold ? FONT_FIT_METRIC_SERIF_BOLD : FONT_FIT_METRIC_SERIF) : 0;
}

/* The fitted advance of a glyph `native` units wide, in the same 2048-unit
   em. A combining mark keeps having none. */
static int font_fit_advance(unsigned fit, unsigned codepoint, int native)
{
    if (native <= 0) return native;
    if (fit == FONT_FIT_MONOSPACE) return 1229;
    if (fit == FONT_FIT_SERIF) return (native * 87 + 50) / 100;
    if (codepoint >= 32 && codepoint <= 126)
        return metric_serif_advances[fit == FONT_FIT_METRIC_SERIF_BOLD]
                                    [codepoint - 32];
    return (native * 80 + 50) / 100;
}

/* The scales and shift that fit an outline to its advance: serifs at their
   face's usual lower-case height, fixed-width letters centered and no wider
   than their cell. */
static void font_fit_outline(const stbtt_fontinfo *info, unsigned fit,
                             unsigned codepoint, int native, float *scale_x,
                             float *scale_y, float *shift_x)
{
    int advance = font_fit_advance(fit, codepoint, native);
    if (advance <= 0) return;
    if (fit != FONT_FIT_MONOSPACE) {
        *scale_x *= (float) advance / native;
        *scale_y *= fit == FONT_FIT_SERIF ? 0.93f : 0.88f;
        return;
    }
    int left = 0, right = 0;
    if (!stbtt_GetCodepointBox(info, (int) codepoint, &left, NULL, &right,
                               NULL) || right <= left) return;
    float scale = *scale_x;
    if ((right - left) * 20 > advance * 19)
        *scale_x = scale * advance * 0.95f / (right - left);
    *shift_x = (advance * scale - (left + right) * *scale_x) / 2.0f;
}

/* The system sans small advances and pair adjustments were measured at
   13 px and the ordinary tables at 22 px. Sizes in between interpolate
   linearly (rounding half away from zero); sizes outside take the nearer
   table. Measuring runs, positioning glyphs and kerning all go through
   here so they agree at every size. */
#define SYSTEM_SANS_OPTICAL_SMALL_FIXED (13 * 64)
#define SYSTEM_SANS_OPTICAL_LARGE_FIXED (22 * 64)

static int system_sans_optical_mix(int small, int large, int size_fixed)
{
    if (size_fixed <= SYSTEM_SANS_OPTICAL_SMALL_FIXED || small == large)
        return small;
    if (size_fixed >= SYSTEM_SANS_OPTICAL_LARGE_FIXED) return large;
    const int span = SYSTEM_SANS_OPTICAL_LARGE_FIXED
        - SYSTEM_SANS_OPTICAL_SMALL_FIXED;
    int fraction = size_fixed - SYSTEM_SANS_OPTICAL_SMALL_FIXED;
    return font_width_round_ratio(
        (int64_t) small * (span - fraction) + (int64_t) large * fraction,
        span);
}

static bool family_compatible_kerning(FontFamily family, unsigned left,
                                      unsigned right, int size_fixed,
                                      bool bold, int *units)
{
    if (font_family_fit(family, bold) != 0) {
        *units = 0;
        return true;
    }
    if (family != FONT_SYSTEM_SANS || left < 32 || left > 126
        || right < 32 || right > 126) return false;
    size_t lo = system_pair_starts[left - 32];
    size_t end = system_pair_starts[left - 31], hi = end;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (system_pairs[mid].right < right) lo = mid + 1;
        else hi = mid;
    }
    *units = 0;
    if (lo == end || system_pairs[lo].right != right) return true;
    *units = system_sans_optical_mix(system_pairs[lo].small[bold ? 1 : 0],
                                     system_pairs[lo].large[bold ? 1 : 0],
                                     size_fixed);
    return true;
}

int font_kerning_for_family_at_size_fixed(const FontFace *face,
    FontFamily family, unsigned left, unsigned right, int size_fixed, bool bold)
{
    if (family & FONT_METRIC_TABULAR) {
        if (left - '0' < 10u || right - '0' < 10u) return 0;
        family &= ~FONT_METRIC_TABULAR;
    }
    if (size_fixed <= 0) return 0;
    size_fixed = bounded_pixel_height_fixed(size_fixed);
    int units = 0;
    if (family_compatible_kerning(family, left, right, size_fixed, bold, &units))
        return units == 0 ? 0
            : font_width_round_ratio((int64_t) units * size_fixed, 2048);
    return font_kerning_at_size_fixed(face, left, right, size_fixed);
}

static bool family_compatible_advance(FontFamily family, unsigned codepoint,
                                      int size_fixed, bool bold,
                                      unsigned *units)
{
    if ((family != FONT_HUMANIST_SANS && family != FONT_SYSTEM_SANS)
        || codepoint < 32
        || codepoint > 126 || units == NULL) return false;
    const uint16_t *advances = family == FONT_SYSTEM_SANS
        ? system_sans_advances[bold ? 1 : 0]
        : (bold ? humanist_sans_bold_advances
                : humanist_sans_regular_advances);
    *units = advances[codepoint - 32];
    if (family == FONT_SYSTEM_SANS) {
        *units = (unsigned) system_sans_optical_mix(
            system_sans_small_advances[bold ? 1 : 0][codepoint - 32],
            (int) *units, size_fixed);
    }
    return true;
}

int font_text_width_for_family_at_size_fixed_mode(
    const FontFace *face, FontFamily metric_family,
    const char *text, size_t length, int pixel_height_fixed,
    bool synthetic_bold, bool metric_bold, bool kerning)
{
    /* Use the selected face's 1ch as the digit cell. Keep non-digit spans
       together so e.g. kerning and joined glyphs elsewhere are unchanged. */
    if (metric_family & FONT_METRIC_TABULAR) {
        if (!text || pixel_height_fixed < 0) return -1;
        metric_family &= ~FONT_METRIC_TABULAR;
        int cell = -1;
        int64_t total = 0;
        for (size_t i = 0; i < length;) {
            size_t start = i;
            while (i < length && (text[i] < '0' || text[i] > '9')) i++;
            if (i != start) {
                int span = font_text_width_for_family_at_size_fixed_mode(
                    face, metric_family, text + start, i - start,
                    pixel_height_fixed, synthetic_bold, metric_bold, kerning);
                if (span < 0) return -1;
                total += span;
            }
            if (i < length) {
                if (cell < 0) cell = font_text_width_for_family_at_size_fixed(
                    face, metric_family, "0", 1, pixel_height_fixed,
                    synthetic_bold, metric_bold);
                if (cell < 0) return -1;
                total += cell;
                i++;
            }
            if (total > INT_MAX) return INT_MAX;
        }
        return (int)total;
    }
    unsigned fit = stb_units_per_em(font_info(face)) == 2048
        ? font_family_fit(metric_family, metric_bold) : 0;
    if (metric_family != FONT_HUMANIST_SANS
        && metric_family != FONT_SYSTEM_SANS && fit == 0) {
        return font_text_width_at_size_fixed_mode(
            face, text, length, pixel_height_fixed, synthetic_bold, kerning);
    }
    const stbtt_fontinfo *info = font_info(face);
    if (info == NULL) {
        return font_text_width_at_size_fixed_mode(
            face, text, length, pixel_height_fixed, synthetic_bold, kerning);
    }
    if (text == NULL || pixel_height_fixed < 0) return -1;
    if (pixel_height_fixed == 0) return 0;
    pixel_height_fixed = bounded_pixel_height_fixed(pixel_height_fixed);
    int units_per_em = stb_units_per_em(info);
    if (units_per_em <= 0) return -1;
    /* Compatible Latin profiles use a fixed 2048-unit em while native
       kerning stays in the loaded face's em. Their bounded common
       denominator lets both accumulate without floating point. */
    int64_t denominator = (int64_t) units_per_em * 2048 * 5;
    int64_t numerator = 0;
    unsigned previous = 0;
    /* stbtt's codepoint kerning and metrics each resolve their codepoints
       through the cmap; resolving each glyph once and carrying the previous
       one gives the same values with one lookup per glyph. */
    int previous_glyph = 0;
    for (size_t at = 0; at < length;) {
        size_t sequence_used = 0;
        int sequence_advance = 0;
        if (optional_sequence_advance_fixed(
                face, text + at, length - at, pixel_height_fixed,
                synthetic_bold, &sequence_used, &sequence_advance)) {
            if (!font_width_accumulate(
                    &numerator,
                    (int64_t) sequence_advance * denominator)) {
                return numerator < 0 ? INT_MIN : INT_MAX;
            }
            previous = 0;
            at += sequence_used;
            continue;
        }
        unsigned codepoint = 0;
        size_t used = font_utf8_next(text + at, length - at, &codepoint);
        if (used == 0) break;
        if (font_codepoint_default_ignorable(codepoint)) {
            at += used;
            continue;
        }
        unsigned compatible_units = 0;
        bool compatible = family_compatible_advance(
            metric_family, codepoint, pixel_height_fixed, metric_bold,
            &compatible_units);
        /* Painting draws these from a pack or the built-in bitmaps, so they
           must not be measured as this face's .notdef. */
        int fallback_advance = 0;
        if (!compatible
            && (optional_fallback_advance_fixed(
                    face, codepoint, pixel_height_fixed, synthetic_bold,
                    &fallback_advance)
                || builtin_fallback_advance_fixed(
                    codepoint, pixel_height_fixed, synthetic_bold,
                    &fallback_advance))) {
            if (!font_width_accumulate(
                    &numerator, (int64_t) fallback_advance * denominator)) {
                return numerator < 0 ? INT_MIN : INT_MAX;
            }
            previous = 0;
            at += used;
            continue;
        }
        int glyph = kerning || !compatible
            ? stbtt_FindGlyphIndex(info, (int) codepoint) : 0;
        if (glyph == 0 && !compatible
            && application_substitute_advance_fixed(
                   face, codepoint, pixel_height_fixed, synthetic_bold,
                   &fallback_advance)) {
            if (!font_width_accumulate(
                    &numerator, (int64_t) fallback_advance * denominator)) {
                return numerator < 0 ? INT_MIN : INT_MAX;
            }
            previous = 0;
            at += used;
            continue;
        }
        if (kerning && previous != 0) {
            int kerning = 0;
            bool profile = family_compatible_kerning(metric_family, previous,
                codepoint, pixel_height_fixed, metric_bold, &kerning);
            if (!profile) kerning = stbtt_GetGlyphKernAdvance(
                info, previous_glyph, glyph);
            if (!font_width_accumulate(
                    &numerator,
                    (int64_t) kerning * pixel_height_fixed
                        * (profile ? units_per_em : 2048) * 5)) {
                return numerator < 0 ? INT_MIN : INT_MAX;
            }
        }
        if (compatible) {
            if (!font_width_accumulate(
                    &numerator,
                    (int64_t) compatible_units * pixel_height_fixed
                    * units_per_em * 5)) {
                return numerator < 0 ? INT_MIN : INT_MAX;
            }
        } else {
            int native_units = 0;
            stbtt_GetGlyphHMetrics(info, glyph, &native_units, NULL);
            if (fit != 0)
                native_units = font_fit_advance(fit, codepoint, native_units);
            if (!font_width_accumulate(
                    &numerator,
                    (int64_t) native_units * pixel_height_fixed
                    * 2048 * 5)) {
                return numerator < 0 ? INT_MIN : INT_MAX;
            }
        }
        if (synthetic_bold && fit != FONT_FIT_MONOSPACE
            && !font_width_accumulate(
                   &numerator,
                   (int64_t) 112 * units_per_em * 2048)) {
            return numerator < 0 ? INT_MIN : INT_MAX;
        }
        previous = codepoint;
        previous_glyph = glyph;
        at += used;
    }
    return font_width_round_ratio(numerator, denominator);
}

int font_text_width_for_family_at_size_fixed(
    const FontFace *face, FontFamily metric_family,
    const char *text, size_t length, int pixel_height_fixed,
    bool synthetic_bold, bool metric_bold)
{
    return font_text_width_for_family_at_size_fixed_mode(
        face, metric_family, text, length, pixel_height_fixed,
        synthetic_bold, metric_bold, true);
}

int font_glyph_advance_for_family_at_size_fixed(
    FontFamily metric_family, unsigned codepoint, int pixel_height_fixed,
    bool synthetic_bold, bool metric_bold, int native_advance_fixed)
{
    unsigned compatible_units = 0;
    if (!family_compatible_advance(
            metric_family, codepoint, pixel_height_fixed, metric_bold,
            &compatible_units)
        || pixel_height_fixed <= 0) return native_advance_fixed;
    pixel_height_fixed = bounded_pixel_height_fixed(pixel_height_fixed);
    int64_t advance = (int64_t) compatible_units * pixel_height_fixed;
    advance = (advance + 1024) / 2048 + (synthetic_bold ? 22 : 0);
    return advance > INT_MAX ? INT_MAX : (int) advance;
}

int font_text_width_fixed(const FontFace *face, const char *text,
                          size_t length, int pixel_height, bool bold)
{
    return font_text_width_at_size_fixed(
        face, text, length, integer_pixel_height_to_fixed(pixel_height), bold);
}

int font_text_width(const FontFace *face, const char *text, size_t length,
                    int pixel_height, bool bold)
{
    int fixed = font_text_width_fixed(
        face, text, length, pixel_height, bold);
    if (fixed < 0) return fixed;
    return fixed > INT_MAX - 32 ? INT_MAX / 64 : (fixed + 32) / 64;
}

int font_metric_height_fixed_at_size(const FontFace *face,
                                     int pixel_height_fixed)
{
    const stbtt_fontinfo *info = font_info(face);
    if (pixel_height_fixed <= 0) return pixel_height_fixed < 0 ? -1 : 0;
    pixel_height_fixed = bounded_pixel_height_fixed(pixel_height_fixed);
#ifdef TILEFINCH_HAVE_FREETYPE
    FreeTypeWebFace *freetype = freetype_info(face);
    if (freetype != NULL) {
        if (freetype->variations != NULL
            && !freetype_set_pixel_height_fixed(
                freetype, font_adjusted_height(face, pixel_height_fixed))) return -1;
        FT_Face scalable = freetype->face;
        /* size->metrics.height is grid-fitted to the nearest pixel.  That is
           useful for a terminal cell but makes CSS half-leading jump when a
           fractional design-space box happens to round down.  Scale the
           face's unhinted design metric and ceil it, matching the trusted
           stb path below. */
        double ascent, descent, gap;
        if (!font_page_line(face, scalable, pixel_height_fixed,
                            &ascent, &descent, &gap)
            || !(ascent + descent + gap > 0.0)) return pixel_height_fixed;
        double rounded = ascent + descent + gap + 0.5;
        if (rounded > INT_MAX) return INT_MAX;
        return rounded > 0 ? (int) rounded : 1;
    }
#endif
    if (info == NULL) return -1;
    int ascent = 0, descent = 0, gap = 0;
    stbtt_GetFontVMetrics(info, &ascent, &descent, &gap);
    float scale = css_font_scale_fixed(info, pixel_height_fixed);
    double fixed = (ascent - descent + gap) * (double) scale * 64.0;
    if (fixed > INT_MAX) return INT_MAX;
    return fixed > 0.0 ? (int) lround(fixed) : 1;
}

int font_metric_height_at_size(const FontFace *face,
                               int pixel_height_fixed)
{
    int fixed = font_metric_height_fixed_at_size(face, pixel_height_fixed);
    if (fixed < 0) return fixed;
    return fixed > INT_MAX - 63 ? INT_MAX / 64 : (fixed + 63) / 64;
}

int font_metric_height(const FontFace *face, int pixel_height)
{
    return font_metric_height_at_size(
        face, integer_pixel_height_to_fixed(pixel_height));
}

int font_line_height_fixed_at_size(const FontFace *face,
                                   int pixel_height_fixed)
{
    if (pixel_height_fixed <= 0) return pixel_height_fixed < 0 ? -1 : 0;
    pixel_height_fixed = bounded_pixel_height_fixed(pixel_height_fixed);
    int metric_height = font_metric_height_fixed_at_size(
        face, pixel_height_fixed);
    if (metric_height <= 0) return -1;
    /* Downloaded faces supply their own normal line box, rounded once to a
       device pixel. Explicit fractional CSS leading stays fractional. The
       application fallback's minimum leading must not enlarge these metrics. */
    if (face->backend == FONT_FACE_BACKEND_FREETYPE_WEB) {
        int64_t rounded = ((int64_t) metric_height + 32) / 64 * 64;
        if (rounded < 64) return 64;
        return rounded > INT_MAX ? INT_MAX : (int) rounded;
    }
    /* CSS leaves `normal` line-height to the user agent, with roughly 1.2em
       as the interoperable expectation.  Several compact TrueType fallbacks
       expose zero lineGap and a shorter hhea box (for example 14px at a
       12px em), which otherwise packs successive lines more tightly than
       common browser fonts.  Preserve any taller face metrics while giving
       a zero-gap fallback the same bounded minimum leading. */
    int64_t scaled_floor = (int64_t) pixel_height_fixed * 6;
    int normal_floor = scaled_floor > (int64_t) INT_MAX * 5
                       ? INT_MAX : (int) ((scaled_floor + 2) / 5);
    return metric_height < normal_floor ? normal_floor : metric_height;
}

int font_normal_line_height_fixed(const FontFace *face, FontFamily family,
                                  int pixel_height_fixed)
{
    /* Ascent, descent and gap of Arial and of Times, in 2048ths of an em:
       desktop engines round each to a pixel, and pages are laid out against
       that box rather than the roomier fallback one. */
    static const uint16_t parts[2][3] = {{1854, 434, 67}, {1825, 443, 87}};
    bool sans = family == FONT_METRIC_SANS;
    if ((!sans && family != FONT_METRIC_SERIF) || pixel_height_fixed <= 0
        || face == NULL || face->backend == FONT_FACE_BACKEND_FREETYPE_WEB)
        return font_line_height_fixed_at_size(face, pixel_height_fixed);
    int64_t size = bounded_pixel_height_fixed(pixel_height_fixed);
    int64_t pixels = 0;
    for (size_t i = 0; i < 3; i++)
        pixels += (size * parts[!sans][i] + 32 * 2048) / (64 * 2048);
    return pixels < 1 ? 64 : (int) (pixels * 64);
}

int font_line_height_at_size(const FontFace *face, int pixel_height_fixed)
{
    int fixed = font_line_height_fixed_at_size(face, pixel_height_fixed);
    if (fixed < 0) return fixed;
    return fixed > INT_MAX - 63 ? INT_MAX / 64 : (fixed + 63) / 64;
}

int font_line_height(const FontFace *face, int pixel_height)
{
    return font_line_height_at_size(
        face, integer_pixel_height_to_fixed(pixel_height));
}

int font_ascent_at_size(const FontFace *face, int pixel_height_fixed)
{
    const stbtt_fontinfo *info = font_info(face);
    if (pixel_height_fixed <= 0) return pixel_height_fixed < 0 ? -1 : 0;
    pixel_height_fixed = bounded_pixel_height_fixed(pixel_height_fixed);
#ifdef TILEFINCH_HAVE_FREETYPE
    FreeTypeWebFace *freetype = freetype_info(face);
    if (freetype != NULL) {
        if (!freetype_set_pixel_height_fixed(
                freetype, font_adjusted_height(face, pixel_height_fixed))) {
            return -1;
        }
        FT_Pos ascent = freetype->face->size->metrics.ascender;
        double above, below, gap;
        if (face->adjust.ascent != 0
            && font_page_line(face, freetype->face, pixel_height_fixed,
                              &above, &below, &gap)) ascent = (FT_Pos) above;
        int64_t rounded = ((int64_t) ascent + 63) / 64;
        if (rounded > INT_MAX) return INT_MAX;
        if (rounded < INT_MIN) return INT_MIN;
        return (int) rounded;
    }
#endif
    if (info == NULL) return -1;
    int ascent = 0;
    stbtt_GetFontVMetrics(info, &ascent, NULL, NULL);
    return (int) ceil(ascent * css_font_scale_fixed(info, pixel_height_fixed));
}

int font_x_height_fixed(const FontFace *face, int pixel_height_fixed)
{
    if (!face || pixel_height_fixed <= 0) return 0;
    pixel_height_fixed = bounded_pixel_height_fixed(pixel_height_fixed);
    double height = 0;
#ifdef TILEFINCH_HAVE_FREETYPE
    FreeTypeWebFace *web = freetype_info(face);
    if (web) {
        const TT_OS2 *os = FT_Get_Sfnt_Table(web->face, FT_SFNT_OS2);
        if (os && os->version >= 2 && os->version != 0xffff &&
            os->sxHeight > 0 && web->face->units_per_EM)
            height = (double)os->sxHeight * font_adjusted_height(face, pixel_height_fixed)
                / web->face->units_per_EM;
    } else
#endif
    {
        const stbtt_fontinfo *info = font_info(face);
        int glyph = info ? stbtt_FindGlyphIndex(info, 'x') : 0;
        int top = 0;
        if (glyph && stbtt_GetGlyphBox(info, glyph, NULL, NULL, NULL, &top))
            height = top * css_font_scale_fixed(info, pixel_height_fixed) * 64.0;
    }
    return height > 0 && height <= 2.0 * pixel_height_fixed ? (int)(height + 0.5) : 0;
}

bool font_content_area_at_size(const FontFace *face, int pixel_height_fixed,
                               int *ascent, int *height)
{
    if (face == NULL || pixel_height_fixed <= 0) return false;
    pixel_height_fixed = bounded_pixel_height_fixed(pixel_height_fixed);
    double above, below;
#ifdef TILEFINCH_HAVE_FREETYPE
    FreeTypeWebFace *freetype = freetype_info(face);
    if (freetype != NULL) {
        double gap;
        if (!font_page_line(face, freetype->face, pixel_height_fixed,
                            &above, &below, &gap)) return false;
        above /= 64.0;
        below /= 64.0;
    } else
#endif
    {
        const stbtt_fontinfo *info = font_info(face);
        int ascender = 0, descender = 0;
        if (info == NULL) return false;
        stbtt_GetFontVMetrics(info, &ascender, &descender, NULL);
        double scale = css_font_scale_fixed(info, pixel_height_fixed);
        above = ascender * scale;
        below = -descender * scale;
    }
    /* The negated tests also refuse a NaN. */
    if (!(above >= 0.0 && above < 16384.0)
        || !(below >= 0.0 && below < 16384.0)) return false;
    *ascent = (int) (above + 0.5);
    *height = *ascent + (int) (below + 0.5);
    return *height > 0;
}

int font_ascent(const FontFace *face, int pixel_height)
{
    return font_ascent_at_size(
        face, integer_pixel_height_to_fixed(pixel_height));
}

int font_line_baseline_at_size(const FontFace *face,
                               int pixel_height_fixed,
                               int used_line_height)
{
    /* Text of no size sits in the middle of its leading. */
    if (pixel_height_fixed == 0) return used_line_height / 2;
#ifdef TILEFINCH_HAVE_FREETYPE
    FreeTypeWebFace *freetype = freetype_info(face);
    if (freetype != NULL && used_line_height > 0) {
        /* Size metrics have already rounded the ascender upward. Combining
           that with a separately ceiled height adds a pixel to fractional
           labels and middle-aligned icons. Distribute leading in design
           space and round the final baseline only once. */
        int metric = font_metric_height_fixed_at_size(face, pixel_height_fixed);
        FT_Face scalable = freetype->face;
        double above, below, gap;
        if (metric > 0
            && font_page_line(face, scalable,
                              bounded_pixel_height_fixed(pixel_height_fixed),
                              &above, &below, &gap)) {
            int64_t position = (int64_t) above * 2
                + (int64_t) used_line_height * 64 - metric;
            int64_t rounded = position >= 0 ? (position + 64) / 128
                : -((-position + 64) / 128);
            if (rounded > INT_MAX) return INT_MAX;
            if (rounded < INT_MIN) return INT_MIN;
            return (int) rounded;
        }
    }
#endif
    int ascent = font_ascent_at_size(face, pixel_height_fixed);
    if (ascent < 0) return -1;
    int metric_height = font_metric_height_at_size(face, pixel_height_fixed);
    if (used_line_height <= 0 || metric_height <= 0) return ascent;

    /* CSS distributes the difference between the used line-height and the
       font's metric box equally above and below the glyphs.  The difference
       may be negative (tight line-height), so use floor division rather than
       C's truncation toward zero.  Keep all arithmetic wide because both the
       stylesheet and a hostile font contribute to this calculation. */
    int64_t leading = (int64_t) used_line_height - metric_height;
    int64_t half_leading = leading >= 0
        ? leading / 2 : -((-leading + 1) / 2);
    int64_t baseline = (int64_t) ascent + half_leading;
    if (baseline > INT_MAX) return INT_MAX;
    if (baseline < INT_MIN) return INT_MIN;
    return (int) baseline;
}

int font_line_baseline(const FontFace *face, int pixel_height,
                       int used_line_height)
{
    return font_line_baseline_at_size(
        face, integer_pixel_height_to_fixed(pixel_height), used_line_height);
}

int font_kerning(const FontFace *face, unsigned left, unsigned right,
                 int pixel_height)
{
    const stbtt_fontinfo *info = font_info(face);
    if (pixel_height <= 0 || left == 0 || right == 0) return 0;
    int pixel_height_fixed = integer_pixel_height_to_fixed(pixel_height);
#ifdef TILEFINCH_HAVE_FREETYPE
    FreeTypeWebFace *freetype = freetype_info(face);
    if (freetype != NULL) {
        if (!freetype->has_pair_kerning
            || !freetype_set_pixel_height_fixed(
                freetype, font_adjusted_height(face, pixel_height_fixed))) return 0;
        FT_UInt left_glyph = freetype_char_index(freetype, left);
        FT_UInt right_glyph = freetype_char_index(freetype, right);
        return freetype_pair_kerning(freetype, left_glyph, right_glyph, left, right) / 64;
    }
#endif
    if (info == NULL) return 0;
    /* Most pairs have no kerning: skip the scale and the double lround,
       whose result would be exactly zero. */
    int units = stbtt_GetCodepointKernAdvance(info, (int) left, (int) right);
    if (units == 0) return 0;
    float scale = css_font_scale_fixed(info, pixel_height_fixed);
    return (int) lround(units * scale);
}

int font_kerning_at_size_fixed(const FontFace *face, unsigned left,
                               unsigned right, int pixel_height_fixed)
{
    const stbtt_fontinfo *info = font_info(face);
    if (pixel_height_fixed <= 0 || left == 0 || right == 0) return 0;
    pixel_height_fixed = bounded_pixel_height_fixed(pixel_height_fixed);
#ifdef TILEFINCH_HAVE_FREETYPE
    FreeTypeWebFace *freetype = freetype_info(face);
    if (freetype != NULL) {
        if (!freetype->has_pair_kerning
            || !freetype_set_pixel_height_fixed(
                freetype, font_adjusted_height(face, pixel_height_fixed))) return 0;
        FT_UInt left_glyph = freetype_char_index(freetype, left);
        FT_UInt right_glyph = freetype_char_index(freetype, right);
        return freetype_pair_kerning(freetype, left_glyph, right_glyph, left, right);
    }
#endif
    if (info == NULL) return 0;
    int units = stbtt_GetCodepointKernAdvance(info, (int) left, (int) right);
    if (units == 0) return 0;
    float scale = css_font_scale_fixed(info, pixel_height_fixed);
    return (int) lround(units * scale * 64.0f);
}

int font_kerning_fixed(const FontFace *face, unsigned left, unsigned right,
                       int pixel_height)
{
    return font_kerning_at_size_fixed(
        face, left, right, integer_pixel_height_to_fixed(pixel_height));
}

#include "humanist_ink_bounds.inc"

bool font_glyph_load_at_size_phase(const FontFace *face, unsigned codepoint,
                                  int pixel_height_fixed, bool bold,
                                  unsigned humanist_profile, unsigned x_phase,
                                  FontGlyph *glyph)
{
    if (glyph == NULL) return false;
    memset(glyph, 0, sizeof(*glyph));
    const stbtt_fontinfo *info = font_info(face);
    if (face == NULL || pixel_height_fixed <= 0) return false;
    pixel_height_fixed = bounded_pixel_height_fixed(pixel_height_fixed);
    if (codepoint > 0x10ffffu) {
        bool pending = false;
        bool loaded = optional_fallback_glyph(
            face, codepoint, pixel_height_fixed, bold, glyph, &pending);
        glyph->provider_pending = pending;
        return loaded;
    }
#ifdef TILEFINCH_HAVE_FREETYPE
    FreeTypeWebFace *freetype = freetype_info(face);
    if (freetype != NULL) {
        if (!freetype_set_pixel_height_fixed(
                freetype, font_adjusted_height(face, pixel_height_fixed))) {
            return false;
        }
        FT_UInt index = freetype_char_index(freetype, codepoint);
        bool provider_pending = false;
        if (index == 0) {
            if (optional_fallback_glyph(
                    face, codepoint, pixel_height_fixed, bold, glyph,
                    &provider_pending)) return true;
            if (builtin_fallback_supported(codepoint)) {
                bool loaded = builtin_fallback_glyph(
                    face, codepoint, pixel_height_fixed, bold, glyph);
                if (loaded) glyph->provider_pending = provider_pending;
                return loaded;
            }
            const FontFace *substitute = web_substitute_face(codepoint);
            if (substitute != NULL) {
                bool loaded = font_glyph_load_at_size_phase(
                    substitute, codepoint, pixel_height_fixed,
                    web_substitute_bold(face, bold), 0, x_phase, glyph);
                if (loaded) glyph->provider_pending = provider_pending;
                return loaded;
            }
        }
        if (FT_Load_Glyph(freetype->face, index,
                          freetype_outline_load_flags()) != 0) return false;
        FT_GlyphSlot slot = freetype->face->glyph;
        if ((x_phase & 3u) && slot->format == FT_GLYPH_FORMAT_OUTLINE)
            FT_Outline_Translate(&slot->outline, (FT_Pos)(x_phase & 3u) * 16, 0);
        FT_Pos metric_width = slot->metrics.width;
        FT_Pos metric_height = slot->metrics.height;
        if (metric_width < 0 || metric_height < 0) return false;
        size_t predicted_width =
            (size_t) (((int64_t) metric_width + 63) / 64);
        size_t predicted_height =
            (size_t) (((int64_t) metric_height + 63) / 64);
        size_t dimension_limit = TILEFINCH_FONT_RASTER_PIXEL_LIMIT * 4u;
        if (predicted_width > dimension_limit
            || predicted_height > dimension_limit
            || (predicted_height != 0
                && predicted_width
                       > TILEFINCH_WEB_FONT_GLYPH_PIXEL_LIMIT
                         / predicted_height)) return false;
        FT_Pos advance = slot->advance.x + (bold ? 22 : 0);
        /* Even rectangular stems have fractional edges. Use the same
           bounded rasterizer and bitmap placement as every other glyph;
           the glyph cache amortizes this work across later paints. */
        if (FT_Render_Glyph(slot, FT_RENDER_MODE_NORMAL) != 0) return false;
        size_t width = slot->bitmap.width;
        size_t height = slot->bitmap.rows;
        if (width > dimension_limit || height > dimension_limit
            || (height != 0
                && width > TILEFINCH_WEB_FONT_GLYPH_PIXEL_LIMIT / height)) {
            return false;
        }
        unsigned char *pixels = NULL;
        if (width != 0 && height != 0) {
            pixels = budget_alloc_array(face->budget, width, height);
            if (pixels == NULL) return false;
            int pitch = slot->bitmap.pitch;
            size_t source_pitch = (size_t) (pitch < 0 ? -pitch : pitch);
            for (size_t row = 0; row < height; row++) {
                size_t source_row = pitch < 0 ? height - row - 1 : row;
                const unsigned char *source = slot->bitmap.buffer
                    + source_row * source_pitch;
                if (slot->bitmap.pixel_mode == FT_PIXEL_MODE_GRAY) {
                    if (source_pitch < width) {
                        budget_free(face->budget, pixels);
                        return false;
                    }
                    unsigned levels = slot->bitmap.num_grays;
                    for (size_t column = 0; column < width; column++) {
                        pixels[row * width + column] = levels > 1
                            ? (unsigned char) ((unsigned) source[column]
                                               * 255u / (levels - 1u))
                            : 0;
                    }
                } else if (slot->bitmap.pixel_mode == FT_PIXEL_MODE_MONO) {
                    if (source_pitch < (width + 7u) / 8u) {
                        budget_free(face->budget, pixels);
                        return false;
                    }
                    for (size_t column = 0; column < width; column++) {
                        pixels[row * width + column] =
                            (source[column / 8u]
                             & (unsigned char) (0x80u >> (column & 7u)))
                            ? 255 : 0;
                    }
                } else {
                    budget_free(face->budget, pixels);
                    return false;
                }
            }
        }
        glyph->pixels = pixels;
        glyph->budget = face->budget;
        glyph->width = (int) width;
        glyph->height = (int) height;
        glyph->x_offset = slot->bitmap_left;
        glyph->y_offset = -slot->bitmap_top;
        glyph->advance_fixed = fixed_26_6_to_int(advance);
        glyph->advance = (glyph->advance_fixed + 32) / 64;
        glyph->provider_pending = provider_pending;
        return true;
    }
#endif
    if (info == NULL || face->budget == NULL) return false;
    bool provider_pending = false;
    if (optional_fallback_glyph(
            face, codepoint, pixel_height_fixed, bold, glyph,
            &provider_pending)) return true;
    if (builtin_fallback_supported(codepoint)) {
        bool loaded = builtin_fallback_glyph(
            face, codepoint, pixel_height_fixed, bold, glyph);
        if (loaded) glyph->provider_pending = provider_pending;
        return loaded;
    }
    if (codepoint >= 128u
        && stbtt_FindGlyphIndex(info, (int) codepoint) == 0) {
        const FontFace *substitute =
            application_substitute_face(face, codepoint);
        if (substitute != NULL) {
            face = substitute;
            info = font_info(face);
            humanist_profile = 0;
        }
    }
    float scale = css_font_scale_fixed(info, pixel_height_fixed);
    int advance = 0;
    stbtt_GetCodepointHMetrics(info, (int) codepoint, &advance, NULL);
    float scale_x = scale, scale_y = scale;
    float shift_x = 0.0f;
    float scaled_advance = advance * scale + (bold ? 0.35f : 0.0f);
    if (humanist_profile >= FONT_FIT_SERIF && stb_units_per_em(info) == 2048) {
        font_fit_outline(info, humanist_profile, codepoint, advance,
                         &scale_x, &scale_y, &shift_x);
        scaled_advance = font_fit_advance(humanist_profile, codepoint, advance)
            * scale
            + (bold && humanist_profile != FONT_FIT_MONOSPACE ? 0.35f : 0.0f);
    }
    if (humanist_profile >= 1 && humanist_profile <= 3
        && codepoint >= 32 && codepoint <= 126
        && !bold && stb_units_per_em(info) == 2048) {
        int left = 0, right = 0;
        const HumanistInkBound *target = humanist_ink_bound(
            humanist_profile, codepoint);
        unsigned compatible_advance = 0;
        /* Small metric differences do not justify deforming an outline.
           Admit only >=25% positive advance mismatch, an excess following
           sidebearing, and a horizontal scale in [3/4, 3/2]. The profile is
           bounded to qualified ASCII candidates; no warm glyph is refit. */
        if (target != NULL && target->right > target->left
            && family_compatible_advance(
                   FONT_HUMANIST_SANS, codepoint, pixel_height_fixed,
                   (humanist_profile & 1u) == 0u, &compatible_advance)
            && stbtt_GetCodepointBox(info, (int) codepoint,
                                     &left, NULL, &right, NULL)
            && right > left && advance > 0
            && (int64_t) compatible_advance * 4 >= (int64_t) advance * 5
            && target->right > right
            && (int64_t) (target->right - target->left) * 4
                   >= (int64_t) (right - left) * 3
            && (int64_t) (target->right - target->left) * 2
                   <= (int64_t) (right - left) * 3) {
            float target_scale = (float) pixel_height_fixed / (64.0f * 2048.0f);
            scale_x = (target->right - target->left)
                * target_scale / (right - left);
            shift_x = target->left * target_scale - left * scale_x;
        }
    }
    /* STB's void raster stages can return an allocated, incomplete bitmap
       after refusing an internal allocation. A Budget is single-owner here;
       reject the entire synchronous cold load if any stage refused memory. */
    size_t failures_before = face->budget->failure_count;
    glyph->pixels = stbtt_GetCodepointBitmapSubpixel(info, scale_x, scale_y,
                                              shift_x, 0.0f,
                                              (int) codepoint,
                                              &glyph->width, &glyph->height,
                                              &glyph->x_offset,
                                              &glyph->y_offset);
    if (face->budget->failure_count != failures_before) {
        budget_free(face->budget, glyph->pixels);
        memset(glyph, 0, sizeof(*glyph));
        return false;
    }
    glyph->advance = (int) lround(scaled_advance);
    glyph->advance_fixed = (int) lround(scaled_advance * 64.0f);
    glyph->budget = face->budget;
    glyph->provider_pending = provider_pending;
    return glyph->pixels != NULL || (glyph->width == 0 && glyph->height == 0);
}

bool font_glyph_load_at_size_profile(const FontFace *face, unsigned codepoint,
                                    int pixel_height_fixed, bool bold,
                                    unsigned humanist_profile,
                                    FontGlyph *glyph)
{
    return font_glyph_load_at_size_phase(face, codepoint, pixel_height_fixed,
                                        bold, humanist_profile, 0, glyph);
}

bool font_glyph_load_at_size(const FontFace *face, unsigned codepoint,
                             int pixel_height_fixed, bool bold,
                             FontGlyph *glyph)
{
    return font_glyph_load_at_size_profile(
        face, codepoint, pixel_height_fixed, bold, 0, glyph);
}

bool font_glyph_load(const FontFace *face, unsigned codepoint,
                     int pixel_height, bool bold, FontGlyph *glyph)
{
    return font_glyph_load_at_size(
        face, codepoint, integer_pixel_height_to_fixed(pixel_height), bold,
        glyph);
}

void font_glyph_destroy(const FontFace *face, FontGlyph *glyph)
{
    (void) face;
    if (glyph == NULL) return;
    if (glyph->colors != NULL && glyph->budget != NULL)
        budget_free(glyph->budget, glyph->colors);
    if (glyph->pixels != NULL && glyph->budget != NULL)
        budget_free(glyph->budget, glyph->pixels);
    memset(glyph, 0, sizeof(*glyph));
}

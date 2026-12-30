#ifndef TILEFINCH_FONT_H
#define TILEFINCH_FONT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "tilefinch/budget.h"

typedef struct TilefinchGlyphProvider TilefinchGlyphProvider;

#include "tilefinch/preference_types.h"

/* Keep retained transform products from turning a single glyph into an
   unbounded stb_truetype raster job on the PSP.  This is deliberately above
   the largest untransformed CSS font accepted by the style layer. */
#define TILEFINCH_FONT_RASTER_PIXEL_LIMIT 256
#define TILEFINCH_BITMAP_FONT_SCALE_LIMIT 32
#define TILEFINCH_WEB_FONT_FAMILY_LIMIT 8
#define TILEFINCH_WEB_FONT_WEIGHT_LIMIT 6
/* From here text uses the bold face, or synthetic emboldening without one:
   CSS weight matching paints 600 bold when a family has only 400 and 700. */
#define TILEFINCH_FONT_BOLD_FACE_WEIGHT 550u
#define TILEFINCH_WEB_FONT_FAMILY_STRIDE 7
#define TILEFINCH_WEB_FONT_BASE 8
#define TILEFINCH_WEB_FONT_GLYPH_PIXEL_LIMIT (64u * 1024u)

typedef enum {
    FONT_FACE_BACKEND_NONE = 0,
    /* Application assets are trusted build inputs and retain the smaller
       stb implementation used by the existing PSP renderer. */
    FONT_FACE_BACKEND_STB_TRUSTED,
    /* Page-provided bytes must use the size-aware FreeType backend. */
    FONT_FACE_BACKEND_FREETYPE_WEB
} FontFaceBackend;

/* Font families are retained in every computed style.  The bounded web-font
   slots are encoded above the built-ins but still fit comfortably in one
   byte; keep the semantic type explicit instead of relying on the compiler's
   four-byte enum representation. */
typedef uint8_t FontFamily;
/* Metric keys only, never face selection. The width cache already keys on
   this byte, so proportional and tabular runs cannot share advances. */
#define FONT_METRIC_TABULAR UINT8_C(0x80)
enum {
    FONT_SANS,
    FONT_SERIF,
    FONT_MONOSPACE,
    FONT_METRIC_SANS,
    /* Keep a separate family identity while reusing the bounded sans face so
       named Verdana stacks can apply compatible Latin advances without
       retaining another raster font on the PSP. */
    FONT_HUMANIST_SANS,
    /* Modern system stacks reuse the metric sans outlines with their own
       bounded Latin advances; no additional font data is retained. */
    FONT_SYSTEM_SANS,
    /* `serif` and Times stacks: the serif outlines at the size and advances
       of that narrower face. FONT_SERIF is the wider Georgia. */
    FONT_METRIC_SERIF
};

_Static_assert(FONT_METRIC_SERIF < TILEFINCH_WEB_FONT_FAMILY_STRIDE
                   && FONT_METRIC_SERIF < TILEFINCH_WEB_FONT_BASE,
               "every built-in family can stand in for a web font");
_Static_assert(TILEFINCH_WEB_FONT_BASE
                   + TILEFINCH_WEB_FONT_FAMILY_LIMIT
                     * TILEFINCH_WEB_FONT_FAMILY_STRIDE
                   <= UINT8_MAX,
               "web-font family encoding must remain byte-sized");
_Static_assert(TILEFINCH_WEB_FONT_WEIGHT_LIMIT <= 8,
               "per-family face usage fits one byte");

/* The metrics a @font-face rule changes, in tenths of a percent: the size of
   its glyphs less 100%, and the lines' parts plus one, 0 for the font's. */
typedef struct {
    int16_t size;
    uint16_t ascent, descent, line_gap;
} FontFaceAdjust;

typedef struct FontFace {
    Budget *budget;
    unsigned char *data;
    size_t data_length;
    void *implementation;
    FontFaceBackend backend;
    bool loaded;
    /* One of the application's bold faces. Language packs store one weight, so
       a pack glyph reached through such a face has to be emboldened. */
    bool application_bold;
    /* Zero for application faces; declared CSS weight for loaded page faces.
       Reuses tail padding on both host and PSP. */
    uint16_t authored_weight;
    FontFaceAdjust adjust;
    /* Stable lifetime identity, independent of allocator address reuse. */
    uint64_t serial;
} FontFace;

/* Changes when a loaded face is published or retired. */
uint64_t font_generation(void);

#ifndef __PSP__
/* Host-only probes for the lab and tests. Retained allocator payload for the
   backend, excluding encoded bytes and Budget bookkeeping, for comparing
   page-font ownership; and the number of exact ASCII advances cached. */
size_t font_face_backend_bytes(const FontFace *face);
size_t font_face_cached_ascii_advances(const FontFace *face);
#endif
/* Temporary reconstruction is separately bounded; retained backend and page
   ceilings remain authoritative after opening. An oversized compressed face
   may temporarily use twice this allowance (at most 2 MiB) to pack its
   outlines, but its published backend must still fit the retained limit. */
size_t font_face_load_workspace_limit(size_t retained_limit);
/* Share an already admitted page face only after the new response has passed
   request policy and its exact bytes and allocator ceiling match. */
bool font_face_share_encoded(FontFace *destination, const FontFace *source,
    Budget *budget, const unsigned char *data, size_t length,
    size_t maximum_backend_bytes);

typedef struct {
    FontFace sans;
    FontFace sans_bold;
    FontFace sans_italic;
    FontFace serif;
    FontFace serif_bold;
    FontFace metric_sans;
    FontFace metric_sans_bold;
} FontSet;

typedef struct FontFaceLoad FontFaceLoad;

typedef enum {
    FONT_FACE_LOAD_FAILED = 0,
    FONT_FACE_LOAD_PENDING,
    FONT_FACE_LOAD_COMPLETE
} FontFaceLoadStatus;

typedef uint8_t FontSetFaceMask;
enum {
    FONT_SET_FACE_SANS = 1u << 0,
    FONT_SET_FACE_SANS_BOLD = 1u << 1,
    FONT_SET_FACE_SANS_ITALIC = 1u << 2,
    FONT_SET_FACE_SERIF = 1u << 3,
    FONT_SET_FACE_SERIF_BOLD = 1u << 4,
    FONT_SET_FACE_METRIC_SANS = 1u << 5,
    FONT_SET_FACE_METRIC_SANS_BOLD = 1u << 6,
    FONT_SET_FACE_ALL = (1u << 7) - 1u
};

/* Page-owned faces stay separate from the application fallback set so a
   transactional navigation can stage and discard them without mutating the
   incumbent page.  The style layer encodes the family slot plus a bounded
   fallback family in FontFamily. */
typedef struct {
    union {
        struct { FontFace regular; FontFace bold; };
        FontFace faces[TILEFINCH_WEB_FONT_WEIGHT_LIMIT];
    };
    uint16_t weights[TILEFINCH_WEB_FONT_WEIGHT_LIMIT];
    /* Zero means a static descriptor; otherwise the inclusive range end. */
    uint16_t weight_max[TILEFINCH_WEB_FONT_WEIGHT_LIMIT];
    /* Loaded slots no layout has measured with yet; text does not resolve to
       them, so paint keeps the glyphs the committed widths belong to. */
    uint8_t held;
} WebFontFamilyFaces;

/* The same CSS weight ranking is used before admission and after loading. */
/* How far a face of the weights from `low` to `high` is from one asked for;
   the closest face has the least. */
unsigned font_weight_distance(unsigned weight, unsigned low, unsigned high);
size_t font_family_face_slot_at_weight(const WebFontFamilyFaces *faces,
    unsigned weight, bool loaded_only);
uint8_t font_family_face_usage_mask(const WebFontFamilyFaces *faces, unsigned weight);

typedef struct {
    WebFontFamilyFaces families[TILEFINCH_WEB_FONT_FAMILY_LIMIT];
} WebFontSet;

/* The loaded faces text can resolve to, one bit per slot: family index times
   TILEFINCH_WEB_FONT_WEIGHT_LIMIT plus face index. The setter holds every
   other loaded face back; UINT64_MAX holds none. */
uint64_t web_font_set_shown_faces(const WebFontSet *fonts);
void web_font_set_show_faces(WebFontSet *fonts, uint64_t shown);
bool web_font_set_holds_faces(const WebFontSet *fonts);

bool font_face_needs_synthetic_bold(const FontSet *fonts,
    const WebFontSet *web_fonts, const FontFace *face, unsigned weight);

typedef struct {
    unsigned char *pixels;
    uint16_t *colors;
    Budget *budget;
    int width;
    int height;
    int x_offset;
    int y_offset;
    int advance;
    int advance_fixed;
    /* A preferred optional glyph was queued but not storage-resident yet.
       The renderer may show the embedded fallback for this frame, but must
       not retain it in the glyph cache across the provider pump. */
    bool provider_pending;
} FontGlyph;

/* Process-singleton binding for immutable optional packs. Font work and the
   provider pump both run on the browser thread; ownership remains with the
   application component session. */
bool font_optional_glyph_provider_install(TilefinchGlyphProvider *provider);
bool font_optional_glyph_provider_uninstall(
    TilefinchGlyphProvider *provider);
/* Changes whenever the bound provider or the packs attached to it change:
   what an optional codepoint resolves to, and what an opaque cluster key
   names. Retained glyph caches outside the font cache compare it. */
uint64_t font_optional_glyph_generation(void);
/* Match a multi-codepoint optional glyph. Single-scalar fallback retains the
   normal face-first policy; this path exists so one grapheme is measured and
   rasterized under one opaque cache key. */
bool font_optional_glyph_match_sequence(
    const char *text, size_t length, size_t *used, unsigned *glyph_key);
bool font_optional_glyph_match_sequence_ending_at(
    const char *text, size_t end, size_t *start, unsigned *glyph_key);

/* When TEXT starts a Devanagari or Bengali consonant cluster whose pre-base
   vowel no pack sequence covers, the byte offset of that vowel, which belongs
   in front of the cluster; otherwise 0. Reads at most a few characters. */
size_t font_indic_prebase_vowel(const char *text, size_t length);

/* Whether a codepoint is a combining mark in the scripts language packs cover. */
bool font_codepoint_combining_mark(unsigned codepoint);

bool font_set_load(FontSet *fonts, Budget *budget,
                   const char *sans_path, const char *serif_path,
                   const char *sans_italic_path, const char *sans_bold_path,
                   const char *serif_bold_path,
                   const char *metric_sans_path,
                   const char *metric_sans_bold_path,
                   size_t max_total_bytes);
bool font_set_load_selected(
    FontSet *fonts, Budget *budget, const char *sans_path,
    const char *serif_path, const char *sans_italic_path,
    const char *sans_bold_path, const char *serif_bold_path,
    const char *metric_sans_path, const char *metric_sans_bold_path,
    size_t max_total_bytes, FontSetFaceMask selected);
/* Trusted application faces are read in bounded chunks so a Memory Stick
   access cannot monopolize the browser thread for a whole frame. The load
   owns its staging bytes until COMPLETE transfers them into `face`. */
FontFaceLoad *font_face_load_begin(
    Budget *budget, const char *path, size_t maximum_bytes);
FontFaceLoadStatus font_face_load_pump(
    FontFaceLoad *load, size_t maximum_bytes, FontFace *face);
void font_face_load_destroy(FontFaceLoad *load);
size_t font_set_loaded_bytes(const FontSet *fonts);
void font_set_destroy(FontSet *fonts);
const FontFace *font_set_face(const FontSet *fonts, FontFamily family);
const FontFace *font_set_face_style(const FontSet *fonts, FontFamily family,
                                    bool italic);
/* The application's font set, for text inside pictures: SVG decoding has no
   page to take one from. The set is borrowed until it is withdrawn;
   font_set_destroy withdraws it too. */
void font_set_publish(const FontSet *fonts);
void font_set_withdraw(const FontSet *fonts);
const FontSet *font_set_published(void);
const FontFace *font_set_face_variant(const FontSet *fonts, FontFamily family,
                                      bool italic, bool bold);
bool font_set_face_is_bold(const FontSet *fonts, const FontFace *face);
/* Record which faces of a set are bold. Call after loading or publishing one. */
void font_set_mark_bold_faces(FontSet *fonts);
bool font_family_web(unsigned slot, FontFamily fallback, FontFamily *family);
bool font_family_is_web(FontFamily family);
unsigned font_family_web_slot(FontFamily family);
FontFamily font_family_web_fallback(FontFamily family);
/* Return the platform fallback family whose metrics apply to the selected
   face.  A successfully loaded web face uses its own metrics instead. */
FontFamily font_context_metric_family(
    const WebFontSet *web_fonts, FontFamily family, const FontFace *face);
const FontFace *font_context_face_at_weight(
    const FontSet *fonts, const WebFontSet *web_fonts, FontFamily family,
    bool italic, bool fallback_bold, unsigned weight);
/* The upright, normal-weight face of a family. */
const FontFace *font_context_face(
    const FontSet *fonts, const WebFontSet *web_fonts, FontFamily family);
/* Accepts bounded TrueType-flavoured sfnt or WOFF 1.0 data through the
   size-aware page-font backend and owns an internal encoded copy on success.
   The pinned backend also accepts TrueType-flavored WOFF2, charging Brotli
   state and reconstructed tables to this same cap with cancellation slices.
   TTC, CFF, and every stb path are deliberately rejected here. */
bool font_face_load_encoded(FontFace *face, Budget *budget,
                            const unsigned char *data, size_t length,
                            size_t maximum_backend_bytes);
/* A bounded variable-weight view sharing the face's decoded storage. */
const FontFace *font_face_at_weight(const FontFace *face, unsigned weight);
void font_face_destroy(FontFace *face);
void web_font_set_destroy(WebFontSet *fonts);
int font_text_width(const FontFace *face, const char *text, size_t length,
                    int pixel_height, bool bold);
/* Returns the same advance in signed 26.6 pixels so adjacent text runs can
   retain fractional glyph advances instead of rounding every DOM/word
   boundary independently. */
int font_text_width_fixed(const FontFace *face, const char *text,
                          size_t length, int pixel_height, bool bold);
int font_text_width_at_size_fixed(const FontFace *face, const char *text,
                                  size_t length, int pixel_height_fixed,
                                  bool bold);
int font_text_width_at_size_fixed_mode(
    const FontFace *face, const char *text, size_t length,
    int pixel_height_fixed, bool bold, bool kerning);
/* Measure a platform family with any bounded metric-compatibility profile.
   `metric_bold` chooses the real bold face's advances independently of the
   synthetic emboldening flag used by the raster backend. */
int font_text_width_for_family_at_size_fixed(
    const FontFace *face, FontFamily metric_family,
    const char *text, size_t length, int pixel_height_fixed,
    bool synthetic_bold, bool metric_bold);
int font_text_width_for_family_at_size_fixed_mode(
    const FontFace *face, FontFamily metric_family,
    const char *text, size_t length, int pixel_height_fixed,
    bool synthetic_bold, bool metric_bold, bool kerning);
int font_glyph_advance_for_family_at_size_fixed(
    FontFamily metric_family, unsigned codepoint, int pixel_height_fixed,
    bool synthetic_bold, bool metric_bold, int native_advance_fixed);
/* Returns the unhinted scalable face metric box at the CSS font size.  This
   deliberately excludes the user agent's minimum `normal` line-height. */
int font_metric_height(const FontFace *face, int pixel_height);
int font_metric_height_at_size(const FontFace *face,
                               int pixel_height_fixed);
int font_metric_height_fixed_at_size(const FontFace *face,
                                     int pixel_height_fixed);
int font_line_height(const FontFace *face, int pixel_height);
int font_line_height_at_size(const FontFace *face, int pixel_height_fixed);
int font_line_height_fixed_at_size(const FontFace *face,
                                   int pixel_height_fixed);
/* CSS `line-height: normal` for text of `family` drawn with `face`. */
int font_normal_line_height_fixed(const FontFace *face, FontFamily family,
                                  int pixel_height_fixed);
int font_ascent(const FontFace *face, int pixel_height);
int font_ascent_at_size(const FontFace *face, int pixel_height_fixed);
/* 26.6 pixels, or zero when no x-height is available. */
int font_x_height_fixed(const FontFace *face, int pixel_height_fixed);
/* An inline box's content area: ascent and descent, each rounded to a
   pixel. False without scalable metrics. */
bool font_content_area_at_size(const FontFace *face, int pixel_height_fixed,
                               int *ascent, int *height);
/* Returns the baseline relative to the top of a used line box, including
   bounded CSS half-leading for an explicit used line-height. */
int font_line_baseline(const FontFace *face, int pixel_height,
                       int used_line_height);
int font_line_baseline_at_size(const FontFace *face,
                               int pixel_height_fixed,
                               int used_line_height);
int font_kerning(const FontFace *face, unsigned left, unsigned right,
                 int pixel_height);
int font_kerning_fixed(const FontFace *face, unsigned left, unsigned right,
                       int pixel_height);
int font_kerning_at_size_fixed(const FontFace *face, unsigned left,
                               unsigned right, int pixel_height_fixed);
/* Keep compatible profile pair spacing identical in measurement and paint. */
int font_kerning_for_family_at_size_fixed(const FontFace *face,
    FontFamily family, unsigned left, unsigned right, int size_fixed, bool bold);
/* Exact cmap coverage. font_glyph_load() succeeds for a codepoint the face
   lacks -- it renders .notdef, which is blank in one shipped subset and a box
   in another -- so a caller that must know whether the face really has the
   character has to ask this instead of reading a load result. */
bool font_face_has_codepoint(const FontFace *face, unsigned codepoint);
bool font_glyph_load(const FontFace *face, unsigned codepoint,
                     int pixel_height, bool bold, FontGlyph *glyph);
bool font_glyph_load_at_size(const FontFace *face, unsigned codepoint,
                             int pixel_height_fixed, bool bold,
                             FontGlyph *glyph);
/* Optional cold-raster horizontal ink fitting for trusted platform faces.
   Profiles 1/2/3 are qualified humanist regular/bold/italic; 0 is unchanged.
   Non-2048 em faces and authored FreeType faces decline it. Native advances
   and kerning are never changed by those three. FONT_FIT_* fit a whole
   application face to another's proportions, advances included. */
enum {
    FONT_FIT_SERIF = 4,
    FONT_FIT_METRIC_SERIF,
    FONT_FIT_METRIC_SERIF_BOLD,
    FONT_FIT_MONOSPACE
};
/* The fit `family` text is drawn with, or zero. */
unsigned font_family_fit(FontFamily family, bool bold);
bool font_glyph_load_at_size_profile(const FontFace *face, unsigned codepoint,
                                    int pixel_height_fixed, bool bold,
                                    unsigned humanist_profile,
                                    FontGlyph *glyph);
/* Paint-only web-font origin in quarter pixels; has no effect on advances. */
bool font_glyph_load_at_size_phase(const FontFace *face, unsigned codepoint,
                                  int pixel_height_fixed, bool bold,
                                  unsigned humanist_profile, unsigned x_phase,
                                  FontGlyph *glyph);
void font_glyph_destroy(const FontFace *face, FontGlyph *glyph);
size_t font_utf8_next(const char *text, size_t remaining,
                      unsigned *codepoint);
bool font_codepoint_default_ignorable(unsigned codepoint);

#endif

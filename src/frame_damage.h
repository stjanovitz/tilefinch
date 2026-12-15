#ifndef TILEFINCH_LIBRARY_DISPLAY
#error "library display builds only"
#endif
#ifndef TILEFINCH_FRAME_DAMAGE_H
#define TILEFINCH_FRAME_DAMAGE_H

/* Changed regions of the engine framebuffer, recorded where pixels are
   written (docs/ARCHITECTURE.md, "Rendering and presentation"). Every
   writer of the frame marks what it wrote or resets the tracker; a reset
   makes the next report the whole frame. */
#include "tilefinch/render.h"
#include "tilefinch/view_limits.h"

#include <stdbool.h>
#include <stdint.h>

enum { TF_DAMAGE_COLUMNS = 15, TF_DAMAGE_ROWS = 10,
       TF_DAMAGE_CELLS = TF_DAMAGE_COLUMNS * TF_DAMAGE_ROWS,
       TF_DAMAGE_WORDS = (TF_DAMAGE_CELLS + 63) / 64 };
_Static_assert(TF_DAMAGE_COLUMNS * TILEFINCH_TILE_SIZE >= TILEFINCH_MAX_WIDTH, "columns");
_Static_assert((TF_DAMAGE_ROWS - 1) * TILEFINCH_TILE_SIZE >= TILEFINCH_MAX_HEIGHT, "rows");

/* A box inside one cell, in tile-local pixels, 0..128, ends exclusive.
   Empty when x1 <= x0. */
typedef struct { uint8_t x0, y0, x1, y1; } TfCellBox;

typedef enum { TF_COMPOSE_TILES, TF_COMPOSE_CANVAS } TfComposeKind;

/* One tracker per engine framebuffer. Cell (column, row) shows tile
   (column, first_ty + row). */
typedef struct TfFrameDamage {
    /* Baseline: the last full compose the tracker followed. owner 0: none. */
    uint32_t owner;
    uint32_t owners;           /* Last cache identity handed out. */
    int scroll_y;              /* Device pixels, after clamping. */
    int width, height;         /* Viewport of the grid below. */
    int first_ty;
    uint8_t columns, rows;
    bool composing;            /* Between compose begin and end. */
    bool tracked;              /* The running compose follows the baseline. */
    bool pending_full;         /* The next take reports the whole frame. */
    bool canvas;               /* The running compose is a canvas fast frame. */
    bool park_ok;              /* Fixed-only cells may be parked this compose. */
    bool any_parked;
    bool blitted;              /* The cached fixed layer was blitted. */
    uint32_t compose_owner;    /* damage_owner of the composing cache. */
    uint32_t fixed_epoch;      /* damage_fixed_epoch of the baseline. */
    uint64_t rastered[TF_DAMAGE_WORDS]; /* Tile rasterized since the baseline. */
    /* The cell's ink includes more than the cached fixed layer. */
    uint64_t other_prev[TF_DAMAGE_WORDS], other_now[TF_DAMAGE_WORDS];
    /* Left as it was: its tile and the fixed layer over it are unchanged. */
    uint64_t parked[TF_DAMAGE_WORDS];
    TfCellBox ink_prev[TF_DAMAGE_CELLS]; /* Ink in the frame, per cell. */
    TfCellBox ink_now[TF_DAMAGE_CELLS];  /* Ink written by the running compose. */
    TfCellBox pending[TF_DAMAGE_CELLS];  /* Damage not yet taken. */
} TfFrameDamage;
_Static_assert(sizeof(TfFrameDamage) <= 2048, "tracker stays about 2 KiB");

/* A rectangle in frame pixels. */
typedef struct { int x, y, width, height; } TfDamageRect;
enum { TF_DAMAGE_RECT_LIMIT = 16 };

/* The tracker forgets everything and reports the whole frame next. */
void tf_damage_reset(TfFrameDamage *damage);
/* The cache paints the tracked frame from now on, under a new identity. */
void tf_damage_bind(TfFrameDamage *damage, TileCache *cache);
/* A rectangle in screen pixels (ends exclusive) was written outside a
   compose, on top of the last compose. */
void tf_damage_mark(TfFrameDamage *damage, int left, int top, int right, int bottom);
/* Write at most limit rectangles of the changes since the last take and
   clear them. Returns the count; *full and *merged describe the list. */
unsigned tf_damage_take(TfFrameDamage *damage, int width, int height,
                        TfDamageRect *rects, unsigned limit, bool *full, bool *merged);
bool tf_damage_pending(const TfFrameDamage *damage);

/* The engine's tracker, for the view (src/browser_engine/display.inc). */
typedef struct BrowserEngine BrowserEngine;
bool browser_engine_take_damage(BrowserEngine *engine, TfDamageRect *rects, unsigned limit,
                                unsigned *count, bool *full, bool *merged,
                                int *width, int *height);
bool browser_engine_damage_all(BrowserEngine *engine);
/* The frame hold. While it lasts no writer touches the framebuffer. */
bool browser_engine_hold_frame(BrowserEngine *engine);
bool browser_engine_release_frame(BrowserEngine *engine);
bool browser_engine_frame_held(const BrowserEngine *engine);
bool browser_engine_frame_status(const BrowserEngine *engine, bool *held,
                                 bool *paint_waiting, bool *damage_pending);

#endif

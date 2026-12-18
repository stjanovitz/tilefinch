#ifndef TILEFINCH_PAGE_SELECTION_H
#define TILEFINCH_PAGE_SELECTION_H

#include <stdbool.h>
#include <stdint.h>
#include "tilefinch/embed.h"

/* Owned only while the native picker is open. No page pointers or script
   clipboard access. Geometry is in screen pixels, text in reading order. */
#define PAGE_SELECTION_BYTES 512u
#define PAGE_SELECTION_RECTS 64u
typedef struct { uint32_t run, first, end; } SelectionUnit;
typedef struct {
    uint64_t owner, generation, fingerprint;
    SelectionUnit anchor, cursor;
    TilefinchSelection preview;
} PageSelection;
_Static_assert(sizeof(((TilefinchSelection *)0)->text) > PAGE_SELECTION_BYTES &&
    sizeof(((TilefinchSelection *)0)->rects) / sizeof(TilefinchRect) >= PAGE_SELECTION_RECTS,
    "selection capacity");

typedef enum {
    SELECT_PREVIOUS_WORD, SELECT_NEXT_WORD, SELECT_LINE_UP, SELECT_LINE_DOWN,
    SELECT_PREVIOUS_LETTER, SELECT_NEXT_LETTER, SELECT_ANCHOR
} PageSelectionMove;
#endif

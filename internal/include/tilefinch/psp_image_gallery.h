#ifndef TILEFINCH_PSP_IMAGE_GALLERY_H
#define TILEFINCH_PSP_IMAGE_GALLERY_H
#include "tilefinch/page_services.h"
#include "tilefinch/psp_ui.h"

typedef struct {
    TilefinchContextTarget target;
    uint64_t since_ms;
    bool pointing;
} PspPagePress;

/* A tap is replayed on release. Only a completed hold writes a target. */
bool psp_page_hold(PspPagePress *press, TilefinchView *page,
    PspUiState *ui, PspUiInput *input, uint64_t now_ms, TilefinchContextTarget *out);
#endif

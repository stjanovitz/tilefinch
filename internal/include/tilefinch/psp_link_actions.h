#ifndef TILEFINCH_PSP_LINK_ACTIONS_H
#define TILEFINCH_PSP_LINK_ACTIONS_H

#include "tilefinch/budget.h"
#include "tilefinch/page_services.h"
#include "tilefinch/psp_ui.h"

/* Resolve from the displayed document, not the shortened chrome text.
   Never activates the element or accepts a pending preview's stale target. */
bool psp_link_target(TilefinchView *page, const PspUiState *ui,
                     bool focused, char url[TILEFINCH_URL_CAPACITY]);
bool psp_link_supported(const char *url);
void psp_link_sync_focus(PspUiState *ui, TilefinchView *page,
                         const TilefinchPageSnapshot *view, uint64_t document_id);

/* These explicit user actions own Budget allocations. Free the QR on
   dismissal and the native (not web-accessible) clipboard on shutdown. */
PspUiShareQr *psp_link_qr_create(Budget *budget, const char *url, bool link);
bool psp_link_copy(Budget *budget, char **clipboard, const char *url);
bool psp_text_copy(Budget *budget, char **clipboard, const char *text);
typedef enum {
    PSP_SELECTION_IDLE, PSP_SELECTION_DRAW, PSP_SELECTION_CANCEL, PSP_SELECTION_COPY,
    PSP_SELECTION_ACTIONS
} PspSelectionResult;
PspSelectionResult psp_selection_input(TilefinchView *, uint32_t pressed);
void psp_context_link(PspContextMenu *, const char *url, unsigned allowed, bool image);
void psp_context_selection(PspContextMenu *, const char *text);
void psp_context_field(PspContextMenu *, bool can_paste);
PspContextChoice psp_context_input(PspContextMenu *, uint32_t pressed);
bool psp_selection_destination(PspContextChoice, const char *text,
    BrowserSearchEngine, const char *custom, char *url, size_t capacity);

#endif

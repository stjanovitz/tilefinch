#ifndef TILEFINCH_PSP_BASIC_FALLBACK_H
#define TILEFINCH_PSP_BASIC_FALLBACK_H

#include "tilefinch/browser_policy.h"

/* The Basic choices a recovery prompt adds (PSP_UI_FAILURE_* bits):
   "Show Basic view" while the failed page's DOM exists and a Basic tree is
   prepared or preparable for it, otherwise "Reload in Basic view" when a
   navigation failed after its document arrived. Off offers neither. */
uint8_t psp_basic_fallback_failure_actions(BrowserBasicFallbackMode mode,
                                           bool basic_available,
                                           bool basic_active,
                                           bool document_failed_after_arrival);

/* The status after Page tools' Basic view turned the view on (ENABLE) or
   off: it says when preparing the view stopped the page's scripts
   (ANALYSIS->scripts_stopped), which turning the view off does not undo. */
const char *psp_basic_view_toggle_status(
    bool enable, const ReaderDocumentAnalysis *analysis);

#endif

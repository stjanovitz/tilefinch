#include "tilefinch/psp_basic_fallback.h"

#include "tilefinch/psp_ui.h"

uint8_t psp_basic_fallback_failure_actions(BrowserBasicFallbackMode mode,
                                           bool basic_available,
                                           bool basic_active,
                                           bool document_failed_after_arrival)
{
    if (mode == BROWSER_BASIC_FALLBACK_OFF || basic_active) return 0u;
    if (basic_available) return (uint8_t) PSP_UI_FAILURE_BASIC_VIEW;
    return document_failed_after_arrival
        ? (uint8_t) PSP_UI_FAILURE_RELOAD_BASIC : 0u;
}

const char *psp_basic_view_toggle_status(
    bool enable, const ReaderDocumentAnalysis *analysis)
{
    if (!enable) return "BASIC VIEW OFF";
    if (analysis != NULL && analysis->script_shell)
        return "BASIC VIEW ON\nSOME CONTENT MAY BE MISSING";
    return analysis != NULL && analysis->scripts_stopped
        ? "BASIC VIEW ON\nPAGE SCRIPTS STOPPED" : "BASIC VIEW ON";
}

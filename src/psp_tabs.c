#include "tilefinch/psp_tabs.h"
#include <string.h>

bool psp_tabs_document_visible(const PspUiState *ui)
{
    /* Menus preserve base_screen: opening one over Home must not make the
       hidden backing document authoritative for a retained tab. */
    return ui != NULL && !ui->captive_portal_active
        && !psp_ui_screen_is_native_surface((PspUiScreen) ui->base_screen);
}

const char *psp_tabs_refusal_status(TilefinchTabRequest result, size_t count,
                                    PspUiAction action)
{
    if (result == TILEFINCH_TAB_BUSY)
        return "WAIT FOR THE PAGE TO FINISH, THEN RETRY";
    if (result != TILEFINCH_TAB_REFUSED) return NULL;
    if (count == 0) return "TABS UNAVAILABLE";
    return count >= TILEFINCH_TAB_LIMIT
            && action == PSP_UI_ACTION_NEW_TAB
        ? "FIVE TAB LIMIT" : "KEEP ONE TAB OPEN";
}

const char *psp_tabs_unread_notice(bool settings_unread, bool tabs_unread)
{
    if (settings_unread) return PSP_TABS_PROFILE_UNREAD_NOTICE;
    return tabs_unread ? PSP_TABS_SESSION_UNREAD_NOTICE : NULL;
}

void psp_tabs_remove_thumbnail(PspUiTabsView *view, size_t index)
{
    if (view == NULL || index >= PSP_UI_TAB_LIMIT) return;
    for (size_t at = index; at + 1u < PSP_UI_TAB_LIMIT; at++) {
        memcpy(
            view->thumbnails[at], view->thumbnails[at + 1u],
            sizeof(view->thumbnails[at]));
    }
    memset(
        view->thumbnails[PSP_UI_TAB_LIMIT - 1u], 0,
        sizeof(view->thumbnails[0]));
    uint8_t lower = (uint8_t) (
        view->thumbnail_valid_mask & ((1u << index) - 1u));
    uint8_t upper = (uint8_t) (
        (view->thumbnail_valid_mask >> (index + 1u)) << index);
    view->thumbnail_valid_mask = (uint8_t) (lower | upper);
}


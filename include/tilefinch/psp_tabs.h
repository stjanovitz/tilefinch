#ifndef TILEFINCH_PSP_TABS_H
#define TILEFINCH_PSP_TABS_H

#include "tilefinch/psp_ui.h"
#include "tilefinch/view_tabs.h"

bool psp_tabs_document_visible(const PspUiState *ui);
void psp_tabs_remove_thumbnail(PspUiTabsView *view, size_t index);
static inline TilefinchTabRequest psp_tabs_request(
    TilefinchView *view, bool capture, PspUiAction action, size_t index,
    const char *home, const char *hibernation, char destination[TILEFINCH_URL_CAPACITY])
{
    TilefinchTabAction op;
    switch (action) {
    case PSP_UI_ACTION_SWITCH_TAB: op = TILEFINCH_TAB_SWITCH; break;
    case PSP_UI_ACTION_NEW_TAB: op = TILEFINCH_TAB_NEW; break;
    case PSP_UI_ACTION_CLOSE_TAB: op = TILEFINCH_TAB_CLOSE; break;
    default: return TILEFINCH_TAB_REFUSED;
    }
    return tilefinch_view_begin_tab(view, capture, op, index, home, hibernation, destination);
}
/* The status for a refused or busy request (NULL for any other result). */
const char *psp_tabs_refusal_status(TilefinchTabRequest result, size_t count,
                                    PspUiAction action);
/* The one boot notice for a profile or tab session that could not be read
   (saving is then refused), or NULL. */
#define PSP_TABS_PROFILE_UNREAD_NOTICE "SETTINGS UNREADABLE - NOT SAVING"
#define PSP_TABS_SESSION_UNREAD_NOTICE "LAST TABS UNREADABLE - NOT SAVING"
_Static_assert(sizeof(PSP_TABS_SESSION_UNREAD_NOTICE) - 1u
                   <= PSP_UI_LARGE_TOAST_CHARACTER_LIMIT,
               "the unread notice must fit the large PSP toast");
const char *psp_tabs_unread_notice(bool settings_unread, bool tabs_unread);

#endif

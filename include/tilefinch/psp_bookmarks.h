#ifndef TILEFINCH_PSP_BOOKMARKS_H
#define TILEFINCH_PSP_BOOKMARKS_H

#include "tilefinch/psp_ui.h"

typedef enum {
    PSP_BOOKMARK_ALL, PSP_BOOKMARK_FILTERED,
    PSP_BOOKMARK_TOOLS, PSP_BOOKMARK_GROUPS, PSP_BOOKMARK_MOVE, PSP_BOOKMARK_REMOVE,
    PSP_BOOKMARK_HOME
} PspBookmarkMode;

/* The profile owns every bookmark. This is transient Library state only;
   no second URL table and no saved searches. */
typedef struct {
    uint8_t selection, first, tools_selection, target;
    uint8_t unfiltered_selection, unfiltered_first;
    bool by_group;
    char filter[64];
    uint8_t indices[BROWSER_PROFILE_BOOKMARK_LIMIT];
} PspBookmarks;

typedef struct {
    const char *label;
    const char *initial;
} PspBookmarkPrompt;

void psp_bookmarks_start(PspBookmarks *manager, const TilefinchSettings *profile,
                         PspUiState *ui, PspUiCollectionsView *view);
PspBookmarkPrompt psp_bookmarks_prompt(const PspBookmarks *manager,
    const TilefinchSettings *profile, const PspUiState *ui, PspUiAction action);
/* Caller handles keyboard input without the presentation fence, then
   takes the fence to update the borrowed view and the profile together.
   Returns true only for a profile mutation requiring a save. */
bool psp_bookmarks_apply(PspBookmarks *manager, TilefinchSettings *profile,
    PspUiState *ui, PspUiCollectionsView *view, PspUiAction action, const char *answer);

#endif

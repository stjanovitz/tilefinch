#include "tilefinch/psp_bookmarks.h"
#include "tilefinch/ui_language.h"

#include <string.h>

enum { SEARCH, GROUPS, RENAME, HOME_SLOT, MOVE, REMOVE };
static const char *const slots[] = {"1", "2", "3", "4", "5", "6"};
_Static_assert(sizeof(slots)/sizeof(slots[0]) == BROWSER_PROFILE_HOME_LIMIT, "Home slots");

_Static_assert(BROWSER_PROFILE_BOOKMARK_LIMIT + 2 <= PSP_UI_COLLECTIONS_ROW_LIMIT,
               "group chooser must fit even with one group per bookmark");

static void add(PspUiCollectionsView *view, const char *title, const char *detail)
{
    view->rows[view->count++] = (PspUiCollectionsRow){ .title = title, .detail = detail };
}

static bool filtered(const PspBookmarks *m)
{
    return m->by_group || m->filter[0];
}

static void show(PspBookmarks *m, const TilefinchSettings *profile,
                 PspUiState *ui, PspUiCollectionsView *view,
                 PspBookmarkMode mode, uint8_t selection, uint8_t first)
{
    view->bookmark_mode = mode;
    view->section = PSP_UI_COLLECTION_BOOKMARKS;
    view->count = 0;
    size_t count = tilefinch_settings_bookmark_count(profile);
    const TilefinchSettingsPage *target = tilefinch_settings_bookmark(profile, m->target);
    const char *group = tilefinch_settings_bookmark_group(profile, m->target);
    if (mode == PSP_BOOKMARK_TOOLS && target) {
        add(view, tilefinch_ui_text("Search"), !m->by_group ? m->filter : "");
        add(view, tilefinch_ui_text("Browse groups"), m->by_group ? m->filter : "");
        add(view, tilefinch_ui_text("Rename bookmark"), target->title);
        unsigned slot = tilefinch_settings_home_slot(profile, m->target);
        add(view, tilefinch_ui_text("Home page"), slot ? slots[slot-1] : tilefinch_ui_text("Off"));
        add(view, tilefinch_ui_text("Move to group"), *group ? group : tilefinch_ui_text("Ungrouped"));
        add(view, tilefinch_ui_text("Remove"), target->url);
    } else if (mode == PSP_BOOKMARK_HOME && target) {
        unsigned slot = tilefinch_settings_home_slot(profile, m->target);
        unsigned empty = 0;
        for (unsigned i = 1; i <= BROWSER_PROFILE_HOME_LIMIT; i++) {
            const char *title = NULL;
            for (size_t j = 0; j < count; j++) {
                if (tilefinch_settings_home_slot(profile, j) == i) {
                    title = tilefinch_settings_bookmark(profile, j)->title;
                    break;
                }
            }
            if (!title && !empty) empty = i;
            add(view, slots[i-1], title ? title : "—");
        }
        selection = slot ? slot - 1u : empty ? empty - 1u : 0;
        if (slot)
            add(view, tilefinch_ui_text("Remove"), tilefinch_ui_text("Home page"));
    } else if (mode == PSP_BOOKMARK_REMOVE && target) {
        add(view, tilefinch_ui_text("Cancel"), target->title);
        add(view, tilefinch_ui_text("Remove?"), target->url);
    } else if (mode == PSP_BOOKMARK_GROUPS || mode == PSP_BOOKMARK_MOVE) {
        add(view, tilefinch_ui_text(mode == PSP_BOOKMARK_MOVE ? "New group" : "See all"), "");
        add(view, tilefinch_ui_text("Ungrouped"), "");
        for (size_t i = 0; i < count; ++i) {
            const char *name = tilefinch_settings_bookmark_group(profile, i);
            if (!*name) continue;
            unsigned row = 2;
            while (row < view->count && strcmp(name, view->rows[row].title) != 0) ++row;
            if (row == view->count)
                add(view, name, tilefinch_settings_bookmark(profile, i)->title);
        }
    } else {
        view->bookmark_mode = filtered(m) ? PSP_BOOKMARK_FILTERED : PSP_BOOKMARK_ALL;
        view->empty_message = filtered(m) ? "NO MATCHES" : "NO BOOKMARKS YET";
        for (size_t i = 0; i < count; ++i) {
            const TilefinchSettingsPage *page = tilefinch_settings_bookmark(profile, i);
            const char *name = tilefinch_settings_bookmark_group(profile, i);
            if (!page->url[0] || (m->by_group ? strcmp(m->filter, name) != 0
                : !tilefinch_settings_bookmark_matches(profile, i, m->filter))) continue;
            m->indices[view->count] = (uint8_t)i;
            PspUiCollectionsRow *row = &view->rows[view->count];
            add(view, *page->title ? page->title : page->url, page->url);
            /* Short tag on the title line; Move shows the whole name. */
            size_t n = strlen(name);
            if (n >= sizeof(row->trailing)) {
                n = sizeof(row->trailing) - 2;
                while (n && ((unsigned char)name[n] & 0xc0u) == 0x80u) --n;
                row->trailing[n] = '.';
            }
            memcpy(row->trailing, name, n);
        }
    }
    ui->collections_selection = selection;
    ui->collections_first_row = first;
    psp_ui_set_collections(ui, view);
}

void psp_bookmarks_start(PspBookmarks *m, const TilefinchSettings *profile,
                         PspUiState *ui, PspUiCollectionsView *view)
{
    memset(m, 0, sizeof(*m));
    show(m, profile, ui, view, PSP_BOOKMARK_ALL, ui->collections_selection,
         ui->collections_first_row);
}

PspBookmarkPrompt psp_bookmarks_prompt(const PspBookmarks *m,
    const TilefinchSettings *profile, const PspUiState *ui, PspUiAction action)
{
    unsigned mode = ui->collections->bookmark_mode;
    unsigned row = ui->collections_selection;
    if (action == PSP_UI_ACTION_BOOKMARK_SEARCH ||
        (action == PSP_UI_ACTION_BOOKMARK_CHOOSE && mode == PSP_BOOKMARK_TOOLS && row == SEARCH))
        return (PspBookmarkPrompt){"Search", m->by_group ? "" : m->filter};
    if (action == PSP_UI_ACTION_BOOKMARK_CHOOSE && mode == PSP_BOOKMARK_MOVE && !row)
        return (PspBookmarkPrompt){"New group", ""};
    const TilefinchSettingsPage *target = tilefinch_settings_bookmark(profile, m->target);
    if (target && action == PSP_UI_ACTION_BOOKMARK_CHOOSE && mode == PSP_BOOKMARK_TOOLS && row == RENAME)
        return (PspBookmarkPrompt){"Rename bookmark", target->title};
    return (PspBookmarkPrompt){0};
}

bool psp_bookmarks_apply(PspBookmarks *m, TilefinchSettings *profile,
    PspUiState *ui, PspUiCollectionsView *view, PspUiAction action, const char *answer)
{
    uint8_t mode = view->bookmark_mode, row = ui->collections_selection;
    if (ui->screen != PSP_UI_SCREEN_COLLECTIONS || ui->collections != view ||
        ui->collections_section != PSP_UI_COLLECTION_BOOKMARKS ||
        view->section != PSP_UI_COLLECTION_BOOKMARKS) return false;
    bool changed = false;
    if (mode <= PSP_BOOKMARK_FILTERED) {
        m->selection = row;
        m->first = ui->collections_first_row;
        if (!filtered(m)) {
            m->unfiltered_selection = row;
            m->unfiltered_first = m->first;
        }
    }
    if (action == PSP_UI_ACTION_BOOKMARK_BACK) {
        if (mode == PSP_BOOKMARK_FILTERED) {
            m->by_group = false;
            m->filter[0] = '\0';
            m->selection = m->unfiltered_selection;
            m->first = m->unfiltered_first;
        } else if (mode > PSP_BOOKMARK_TOOLS) {
            show(m, profile, ui, view, PSP_BOOKMARK_TOOLS, m->tools_selection, 0);
            return false;
        }
    } else if (action == PSP_UI_ACTION_BOOKMARK_TOOLS && mode <= PSP_BOOKMARK_FILTERED
               && row < view->count) {
        m->target = m->indices[row];
        show(m, profile, ui, view, PSP_BOOKMARK_TOOLS, 0, 0);
        return false;
    } else if (action == PSP_UI_ACTION_BOOKMARK_SEARCH ||
               (action == PSP_UI_ACTION_BOOKMARK_CHOOSE && mode == PSP_BOOKMARK_TOOLS && row == SEARCH)) {
        if (!answer) return false;
        if (strlen(answer) >= sizeof(m->filter)) goto invalid;
        m->by_group = false;
        memmove(m->filter, answer, strlen(answer) + 1);
        m->selection = *answer ? 0 : m->unfiltered_selection;
        m->first = *answer ? 0 : m->unfiltered_first;
    } else if (action == PSP_UI_ACTION_BOOKMARK_CHOOSE && row < view->count) {
        if (mode == PSP_BOOKMARK_TOOLS) {
            if (row == HOME_SLOT) {
                m->tools_selection = row;
                show(m, profile, ui, view, PSP_BOOKMARK_HOME, 0, 0);
                return false;
            }
            if (row == RENAME) {
                if (!answer) return false;
                changed = tilefinch_settings_edit_bookmark(profile, m->target, answer, NULL);
                if (!changed) goto invalid;
            } else {
                m->tools_selection = row;
                show(m, profile, ui, view, row == MOVE ? PSP_BOOKMARK_MOVE :
                     row == REMOVE ? PSP_BOOKMARK_REMOVE : PSP_BOOKMARK_GROUPS, 0, 0);
                return false;
            }
        } else if (mode == PSP_BOOKMARK_GROUPS) {
            m->by_group = row != 0;
            strcpy(m->filter, row > 1 ? view->rows[row].title : "");
            m->selection = row ? 0 : m->unfiltered_selection;
            m->first = row ? 0 : m->unfiltered_first;
        } else if (mode == PSP_BOOKMARK_MOVE) {
            if (!row && !answer) return false;
            if (!row && !*answer) goto invalid;
            const char *name = !row ? answer : row == 1 ? "" : view->rows[row].title;
            changed = tilefinch_settings_edit_bookmark(profile, m->target, NULL, name);
            if (!changed) goto invalid;
        } else if (mode == PSP_BOOKMARK_HOME) {
            changed = tilefinch_settings_set_home_slot(profile, m->target,
                row == BROWSER_PROFILE_HOME_LIMIT ? 0 : row + 1u);
            if (!changed) goto invalid;
        } else if (mode == PSP_BOOKMARK_REMOVE && row == 1) {
            const TilefinchSettingsPage *target = tilefinch_settings_bookmark(profile, m->target);
            changed = target && tilefinch_settings_remove_bookmark(profile, target->url);
            if (!changed) goto invalid;
            if (m->target < m->unfiltered_selection) {
                --m->unfiltered_selection;
                if (m->unfiltered_first) --m->unfiltered_first;
            }
        }
    } else return false;
    show(m, profile, ui, view, PSP_BOOKMARK_ALL, m->selection, m->first);
    return changed;
invalid:
    psp_ui_show_status(ui, "BOOKMARK NOT UPDATED", 150);
    return false;
}

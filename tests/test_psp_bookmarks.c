#include "tilefinch/browser_profile.h"
#include "tilefinch/psp_bookmarks.h"

#include <stdio.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "%d: %s\n", __LINE__, #c); return 1; } } while (0)

static PspUiState ui;
static PspUiCollectionsView list;
static PspBookmarks manager;
static TilefinchSettings *profile;

static PspUiAction press(uint32_t key)
{
    PspUiInput input = {.pressed = key, .analog_x = 128, .analog_y = 128};
    return psp_ui_update(&ui, &input).action;
}

static bool edit(uint32_t key, const char *answer)
{
    return psp_bookmarks_apply(&manager, profile, &ui, &list, press(key), answer);
}

int main(void)
{
    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);
    profile = browser_profile_create(&budget);
    CHECK(profile && psp_ui_state_bytes() <= 1024);
    for (unsigned i = 0; i < BROWSER_PROFILE_BOOKMARK_LIMIT; ++i) {
        char url[64];
        snprintf(url, sizeof(url), "https://example.org/%u/article", i);
        CHECK(tilefinch_settings_add_bookmark(profile, url, "News"));
    }
    size_t before = budget.current;
    psp_ui_init(&ui);
    psp_ui_show_home(&ui);
    psp_ui_show_collections(&ui, PSP_UI_COLLECTION_BOOKMARKS);
    psp_bookmarks_start(&manager, profile, &ui, &list);
    const unsigned last = BROWSER_PROFILE_BOOKMARK_LIMIT - 1;
    const uint32_t square = PSP_UI_BUTTON_RELOAD, up = PSP_UI_BUTTON_UP;
    const uint32_t down = PSP_UI_BUTTON_DOWN, cross = PSP_UI_BUTTON_CONFIRM;
    const uint32_t circle = PSP_UI_BUTTON_CANCEL, right = PSP_UI_BUTTON_RIGHT;
    press(up);
    CHECK(ui.collections_selection == last && ui.collections_first_row == last - 5);
    CHECK(!edit(square, NULL) && list.bookmark_mode == PSP_BOOKMARK_TOOLS);
    CHECK(list.count == 6 && !strcmp(list.rows[3].title, "Home page"));
    press(down); press(down);
    PspBookmarkPrompt p = psp_bookmarks_prompt(&manager, profile, &ui, PSP_UI_ACTION_BOOKMARK_CHOOSE);
    CHECK(p.label && !strcmp(p.initial, "News"));
    CHECK(!edit(cross, NULL) && ui.collections_selection == 2); /* cancelled keyboard */
    CHECK(edit(cross, "Weekend") && ui.collections_selection == last);
    CHECK(ui.collections_first_row == last - 5 && !strcmp(list.rows[last].title, "Weekend"));
    edit(square, NULL); press(up); press(up);
    CHECK(!edit(cross, NULL) && list.bookmark_mode == PSP_BOOKMARK_MOVE);
    CHECK(edit(cross, "Books") && !strcmp(tilefinch_settings_bookmark_group(profile, last), "Books"));
    CHECK(!edit(right, "not found") && !list.count && list.bookmark_mode == PSP_BOOKMARK_FILTERED);
    CHECK(!edit(right, "week") && list.count == 1 && ui.collections_selection == 0);
    CHECK(!strcmp(list.rows[0].detail, "https://example.org/0/article"));
    CHECK(press(cross) == PSP_UI_ACTION_COLLECTION_ACTIVATE);
    edit(square, NULL); press(down); press(down); press(down);
    CHECK(!edit(cross, NULL) && list.bookmark_mode == PSP_BOOKMARK_HOME && list.count == 6);
    CHECK(edit(cross, NULL) && tilefinch_settings_home_slot(profile, last) == 1);
    uint8_t order[BROWSER_PROFILE_BOOKMARK_LIMIT];
    CHECK(tilefinch_settings_home_order(profile, order) == 1 && order[0] == last);
    ui.collections_delete_confirmation = 0;
    CHECK(!edit(circle, NULL) && ui.collections_selection == last && ui.collections_first_row == last - 5);
    press(up);
    edit(square, NULL); press(up); press(up); edit(cross, NULL);
    CHECK(list.count == 3);
    press(up);
    CHECK(edit(cross, NULL) && !strcmp(tilefinch_settings_bookmark_group(profile, last - 1), "Books"));
    edit(square, NULL); press(down); edit(cross, NULL); press(up);
    CHECK(!edit(cross, NULL) && list.count == 2 && ui.collections_selection == 0);
    press(down); edit(square, NULL); press(up);
    CHECK(!edit(cross, NULL) && list.bookmark_mode == PSP_BOOKMARK_REMOVE);
    CHECK(!edit(circle, NULL) && list.bookmark_mode == PSP_BOOKMARK_TOOLS);
    CHECK(ui.collections_selection == 5 && tilefinch_settings_bookmark_count(profile) == last + 1);
    edit(cross, NULL); press(down);
    CHECK(edit(cross, NULL) && list.count == 1 && !tilefinch_settings_has_bookmark(profile,
          "https://example.org/0/article") && !strcmp(list.rows[0].detail, "https://example.org/1/article"));
    CHECK(!edit(circle, NULL) && list.count == last && ui.collections_selection == last - 1);
    CHECK(ui.collections_first_row == last - 6);
    CHECK(tilefinch_settings_home_order(profile, order) == 6 && order[0] == 0);
    CHECK(press(circle) == PSP_UI_ACTION_LIBRARY_RETURN_HOME && ui.screen == PSP_UI_SCREEN_HOME);
    CHECK(!ui.home); /* Returning must not reinterpret Library rows as Home tiles. */
    CHECK(budget.current == before);
    browser_profile_destroy(profile);
    CHECK(!budget.current);
    return 0;
}

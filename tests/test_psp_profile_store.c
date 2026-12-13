#include "tilefinch/browser_profile.h"
#include "device_view_fixture.h"
#include "tilefinch/psp_profile_store.h"
#include "tilefinch/browser_engine.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include "tilefinch/budget.h"
#include "tilefinch/session.h"
#include "../src/tilefinch_test_faults.h"

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "CHECK failed at %s:%d: %s\n", \
                __FILE__, __LINE__, #condition); \
        return 1; \
    } \
} while (0)

static bool file_exists(const char *path)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) return false;
    fclose(file);
    return true;
}

static void remove_generations(const char *path)
{
    char other[200];
    (void) remove(path);
    snprintf(other, sizeof(other), "%s.bak", path);
    (void) remove(other);
    snprintf(other, sizeof(other), "%s.tmp", path);
    (void) remove(other);
}

static int test_failed_forget_preserves_policy(void)
{
    char directory[] = "/tmp/tilefinch-profile-forget-XXXXXX";
    CHECK(mkdtemp(directory) != NULL);
    const char *origin = "https://storage.example.test/";
    Budget budget; budget_init(&budget, 2u * 1024u * 1024u);
    BrowserConfig config;
    char error[128];
    CHECK(browser_config_init_psp(&config, BROWSER_PSP_MEMORY_REALISTIC));
    TilefinchView *view = tilefinch_device_create(&config, error, sizeof(error));
    CHECK(view);
    BrowserSession *session = browser_engine_session(tilefinch_view_engine(view));
    TilefinchSettings *profile = browser_profile_create(&budget);
    CHECK(profile != NULL && session
          && browser_session_site_storage_configure(session, directory)
          && browser_session_site_storage_set_policy(session, origin, BROWSER_SITE_STORAGE_STICK)
          && tilefinch_settings_set_site_storage_policy(profile, origin, BROWSER_SITE_STORAGE_STICK)
          && browser_session_storage_set(session, origin, true, "key", "value", 5));
    PspProfileStore store;
    psp_profile_store_init(&store, profile, NULL);
    tilefinch_test_faults()->fail_site_storage_remove_at = 1;
    CHECK(!psp_profile_store_forget_site_storage(&store, view, origin, 123));
    CHECK(!store.dirty && tilefinch_settings_site_storage_policy(profile, origin)
              == BROWSER_SITE_STORAGE_STICK);
    CHECK(psp_profile_store_forget_site_storage(&store, view, origin, 456)
          && store.dirty && store.dirty_since_us == 456
          && tilefinch_settings_site_storage_policy(profile, origin) == BROWSER_SITE_STORAGE_ASK);
    CHECK(tilefinch_view_destroy(view));
    browser_profile_destroy(profile);
    CHECK(budget.current == 0 && rmdir(directory) == 0);
    return 0;
}

static int test_history_delete_save_failure(void)
{
    char directory[] = "/tmp/tilefinch-history-delete-XXXXXX";
    CHECK(mkdtemp(directory) != NULL);
    char path[160];
    snprintf(path, sizeof(path), "%s/profile.cfg", directory);
    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);
    TilefinchSettings *profile = browser_profile_create(&budget);
    TilefinchSettings *restart = browser_profile_create(&budget);
    const char *url = "https://history.example.test/";
    tilefinch_settings_set_history_enabled(profile, true);
    CHECK(profile != NULL && restart != NULL
          && tilefinch_settings_record_history(profile, url, "Visit")
          && tilefinch_settings_save(profile, path));
    PspProfileStore store;
    psp_profile_store_init(&store, profile, path);
    CHECK(tilefinch_settings_forget_history(profile, url));
    tilefinch_test_faults()->replace_file_fail_install = true;
    CHECK(!psp_profile_store_commit_edit(&store, 123)
          && store.dirty && tilefinch_settings_history_count(profile) == 0
          && tilefinch_settings_load(restart, path)
          && tilefinch_settings_history_count(restart) == 1);
    bool attempted = false;
    CHECK(psp_profile_store_flush_due(&store, 223, 100, false, &attempted)
          && attempted && !store.dirty && tilefinch_settings_load(restart, path)
          && tilefinch_settings_history_count(restart) == 0);
    remove_generations(path);
    browser_profile_destroy(restart);
    browser_profile_destroy(profile);
    CHECK(budget.current == 0 && rmdir(directory) == 0);
    return 0;
}

static int test_bookmark_edits(void)
{
    char directory[] = "/tmp/tilefinch-bookmarks-XXXXXX";
    CHECK(mkdtemp(directory));
    char path[160];
    snprintf(path, sizeof(path), "%s/profile.cfg", directory);
    Budget budget; budget_init(&budget, 2u * 1024u * 1024u);
    TilefinchSettings *p = browser_profile_create(&budget);
    TilefinchSettings *restart = browser_profile_create(&budget);
    const char *first = "https://example.org/a";
    const char *other = "https://example.org/b";
    CHECK(p && restart && tilefinch_settings_add_bookmark(p, first, "First")
          && tilefinch_settings_save(p, path) && tilefinch_settings_load(restart, path)
          && !*tilefinch_settings_bookmark_group(restart, 0));
    PspProfileStore store;
    psp_profile_store_init(&store, p, path);
    CHECK(tilefinch_settings_edit_bookmark(p, 0, "North", "Travel % 中文"));
    CHECK(tilefinch_settings_add_bookmark(p, other, "Other"));
    CHECK(!*tilefinch_settings_bookmark_group(p, 0));
    CHECK(!strcmp(tilefinch_settings_bookmark_group(p, 1), "Travel % 中文"));
    CHECK(tilefinch_settings_bookmark_matches(p, 1, "NoRth")
          && tilefinch_settings_bookmark_matches(p, 1, "aVel")
          && tilefinch_settings_bookmark_matches(p, 1, "ORG/A")
          && !tilefinch_settings_bookmark_matches(p, 0, "north"));
    CHECK(tilefinch_settings_add_bookmark(p, tilefinch_settings_bookmark(p, 1)->url, "North"));
    CHECK(!strcmp(tilefinch_settings_bookmark_group(p, 0), "Travel % 中文"));
    CHECK(tilefinch_settings_edit_bookmark(p, 1, NULL, "Magazine"));
    CHECK(tilefinch_settings_remove_bookmark(p, first));
    CHECK(!strcmp(tilefinch_settings_bookmark_group(p, 0), "Magazine"));
    CHECK(tilefinch_settings_edit_bookmark(p, 0, "East", "Travel % 中文"));
    CHECK(!tilefinch_settings_edit_bookmark(p, 0, "Wrong",
          "1234567890123456789012345678901234567890"));
    CHECK(!tilefinch_settings_edit_bookmark(p, 1, "Unknown", NULL));
    CHECK(!tilefinch_settings_edit_bookmark(p, 0, "", NULL));
    tilefinch_test_faults()->replace_file_fail_install = true;
    CHECK(!psp_profile_store_commit_edit(&store, 123) && store.dirty);
    CHECK(!store.checkpoint.known);
    CHECK(tilefinch_settings_load(restart, path) && tilefinch_settings_has_bookmark(restart, first));
    bool attempted = false;
    CHECK(psp_profile_store_flush_due(&store, 223, 100, false, &attempted)
          && attempted && !store.dirty && tilefinch_settings_load(restart, path));
    CHECK(!strcmp(tilefinch_settings_bookmark_group(restart, 0), "Travel % 中文"));
    CHECK(store.checkpoint.known);
    TilefinchSettingsFingerprint receipt = store.checkpoint.saved;
    CHECK(tilefinch_settings_edit_bookmark(p, 0, "Unsaved", NULL));
    tilefinch_test_faults()->replace_file_fail_install = true;
    CHECK(!psp_profile_store_commit_edit(&store, 250) && store.dirty
          && store.checkpoint.saved.hash == receipt.hash
          && store.checkpoint.saved.length == receipt.length);
    CHECK(tilefinch_settings_edit_bookmark(p, 0, "East", NULL));
    CHECK(psp_profile_store_flush(&store) && !store.dirty);
    TilefinchSettingsSuggestion suggestion[1];
    CHECK(tilefinch_settings_suggest(restart, "east", suggestion, 1) == 1
          && suggestion[0].bookmark && !strcmp(suggestion[0].url, other));
    CHECK(tilefinch_settings_edit_bookmark(p, 0, NULL, "") && psp_profile_store_commit_edit(&store, 500));
    CHECK(tilefinch_settings_load(restart, path) && !*tilefinch_settings_bookmark_group(restart, 0));
    remove_generations(path);
    browser_profile_destroy(restart);
    browser_profile_destroy(p);
    CHECK(budget.current == 0 && rmdir(directory) == 0);
    return 0;
}

static int test_full_bookmark_library(void)
{
    Budget budget; budget_init(&budget, 2u * 1024u * 1024u);
    TilefinchSettings *profile = browser_profile_create(&budget);
    CHECK(profile);
    for (unsigned i = 0; i < BROWSER_PROFILE_BOOKMARK_LIMIT; ++i) {
        char url[64];
        snprintf(url, sizeof(url), "https://example.org/%u", i);
        CHECK(tilefinch_settings_add_bookmark(profile, url, "Entry"));
    }
    CHECK(!tilefinch_settings_add_bookmark(profile, "https://example.org/overflow", "Extra"));
    CHECK(tilefinch_settings_has_bookmark(profile, "https://example.org/0"));
    CHECK(tilefinch_settings_add_bookmark(profile, "https://example.org/0", "Updated"));
    CHECK(tilefinch_settings_bookmark_count(profile) == BROWSER_PROFILE_BOOKMARK_LIMIT);
    CHECK(!strcmp(tilefinch_settings_bookmark(profile, 0)->title, "Updated"));
    browser_profile_destroy(profile);
    CHECK(!budget.current);
    return 0;
}

static int test_reading(void)
{
    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);
    TilefinchSettings *profile = browser_profile_create(&budget);
    TilefinchSettings *loaded = browser_profile_create(&budget);
    BrowserConfig config;
    CHECK(profile && loaded && browser_config_init_psp(&config, BROWSER_PSP_MEMORY_REALISTIC));
    char error[256] = "", path[128];
    snprintf(path, sizeof(path), "/tmp/tilefinch-reading-%ld.cfg", (long)getpid());
    remove_generations(path);
    TilefinchView *view = tilefinch_device_create(&config, error, sizeof(error));
    BrowserEngine *engine = tilefinch_view_engine(view);
    const char html[] = "<article style='height:2300px'>Text</article>";
    CHECK(engine && browser_engine_commit_html(engine, "https://reading.test/article",
                                              html, sizeof(html)-1, true));
    PspProfileStore store;
    psp_profile_store_init(&store, profile, path);
    CHECK(!tilefinch_settings_reading_enabled(profile));
    CHECK(browser_engine_history_restore_scroll(engine, 200));
    ReadingPosition mark = browser_engine_reading_position(engine);
    CHECK(mark.key && mark.y == 200 && !tilefinch_settings_record_reading(profile, mark));
    tilefinch_settings_set_reading_enabled(profile, true);
    psp_profile_store_track_reading(&store, view, mark.y, false, 10);
    CHECK(browser_engine_history_restore_scroll(engine, 550));
    psp_profile_store_track_reading(&store, view, 550, true, 20);
    CHECK(!store.dirty && !file_exists(path));
    CHECK(psp_profile_store_flush(&store));
    CHECK(tilefinch_settings_load(loaded, path) && tilefinch_settings_reading_enabled(loaded));
    CHECK(tilefinch_settings_reading(loaded, mark.key).y == 550);
    CHECK(!tilefinch_settings_history_count(loaded));
    CHECK(browser_engine_commit_html(engine, "https://reading.test/article",
                                     html, sizeof(html)-1, true));
    psp_profile_store_track_reading(&store, view, 0, true, 30);
    CHECK(psp_profile_store_flush(&store) && tilefinch_settings_reading(profile, mark.key).y == 550);
    CHECK(browser_engine_history_restore_scroll(engine, 710));
    psp_profile_store_track_reading(&store, view, 710, true, 40);
    CHECK(browser_engine_commit_html(engine, "https://reading.test/other",
                                     html, sizeof(html)-1, true));
    psp_profile_store_track_reading(&store, view, 0, false, 50);
    CHECK(store.dirty && tilefinch_settings_reading(profile, mark.key).y == 710);
    mark.y = mark.maximum;
    CHECK(tilefinch_settings_record_reading(profile, mark) && !tilefinch_settings_reading(profile, mark.key).key);
    for (unsigned i = 1; i <= BROWSER_PROFILE_RESUME_LIMIT + 1; i++)
        CHECK(tilefinch_settings_record_reading(profile, (ReadingPosition){i, 200, 800}));
    CHECK(!tilefinch_settings_reading(profile, 1).key && tilefinch_settings_reading(profile, 2).key);
    tilefinch_settings_set_reading_enabled(profile, false);
    CHECK(psp_profile_store_commit_edit(&store, 60) && tilefinch_settings_load(loaded, path));
    CHECK(!tilefinch_settings_reading_enabled(loaded));
    tilefinch_settings_set_reading_enabled(loaded, true);
    CHECK(!tilefinch_settings_reading(loaded, 2).key && !tilefinch_settings_reading(loaded, mark.key).key);
    CHECK(tilefinch_view_destroy(view));
    remove_generations(path);
    browser_profile_destroy(profile);
    browser_profile_destroy(loaded);
    CHECK(!budget.current);
    return 0;
}

int main(void)
{
    CHECK(test_reading() == 0);
    CHECK(test_full_bookmark_library() == 0);
    CHECK(test_bookmark_edits() == 0);
    CHECK(test_failed_forget_preserves_policy() == 0);
    CHECK(test_history_delete_save_failure() == 0);
    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);
    TilefinchSettings *profile = browser_profile_create(&budget);
    CHECK(profile != NULL);
    char path[128];
    snprintf(path, sizeof(path), "/tmp/tilefinch-profile-store-%ld.cfg",
             (long) getpid());
    remove_generations(path);

    PspProfileStore store;
    psp_profile_store_init(&store, profile, path);
    tilefinch_settings_set_ui_scale(profile, 2);
    psp_profile_store_mark_dirty(&store, 100);
    psp_profile_store_mark_dirty(&store, 500);
    bool attempted = true;
    CHECK(psp_profile_store_flush_due(&store, 1199, 700, false, &attempted));
    CHECK(!attempted && store.dirty);
    CHECK(psp_profile_store_flush_due(&store, 1200, 700, false, &attempted));
    CHECK(attempted && !store.dirty);

    TilefinchSettings *loaded = browser_profile_create(&budget);
    CHECK(loaded != NULL);
    CHECK(tilefinch_settings_load(loaded, path));
    CHECK(tilefinch_settings_ui_scale(loaded) == 2);

    /* An edit that changes nothing durable (a value stepped and stepped
       back, a history entry recorded with history off) does not touch the
       Memory Stick. The file is removed here so a write would show. */
    CHECK(remove(path) == 0);
    tilefinch_settings_set_ui_scale(profile, 1);
    tilefinch_settings_set_ui_scale(profile, 2);
    psp_profile_store_mark_dirty(&store, 2000);
    CHECK(psp_profile_store_flush_due(&store, 2700, 700, false, &attempted));
    CHECK(attempted && !store.dirty);
    CHECK(!file_exists(path));
    psp_profile_store_mark_dirty(&store, 3000);
    CHECK(psp_profile_store_flush(&store) && !store.dirty);
    CHECK(!file_exists(path));
    /* A real change is written. */
    tilefinch_settings_set_ui_scale(profile, 1);
    psp_profile_store_mark_dirty(&store, 4000);
    CHECK(psp_profile_store_flush_due(&store, 4700, 700, false, &attempted));
    CHECK(attempted && !store.dirty && file_exists(path));
    browser_profile_destroy(loaded);
    loaded = browser_profile_create(&budget);
    CHECK(loaded != NULL && tilefinch_settings_load(loaded, path));
    CHECK(tilefinch_settings_ui_scale(loaded) == 1);

    /* While the user acts or the page loads, the save waits, but no longer
       than the hold bound after the first unsaved edit. */
    uint64_t t = UINT64_C(10000000);
    tilefinch_settings_set_ui_scale(profile, 2);
    psp_profile_store_mark_dirty(&store, t);
    CHECK(psp_profile_store_flush_due(&store, t + 800000u, 700000u, true,
                                      &attempted));
    CHECK(!attempted && store.dirty);
    psp_profile_store_mark_dirty(&store, t + 900000u);
    CHECK(psp_profile_store_flush_due(
        &store, t + PSP_PROFILE_STORE_MAXIMUM_HOLD_US - 1u, 700000u, true,
        &attempted));
    CHECK(!attempted && store.dirty);
    CHECK(psp_profile_store_flush_due(
        &store, t + PSP_PROFILE_STORE_MAXIMUM_HOLD_US, 700000u, true,
        &attempted));
    CHECK(attempted && !store.dirty);
    /* An idle frame saves at the debounce. */
    tilefinch_settings_set_ui_scale(profile, 1);
    t += UINT64_C(20000000);
    psp_profile_store_mark_dirty(&store, t);
    CHECK(psp_profile_store_flush_due(&store, t + 700000u, 700000u, false,
                                      &attempted));
    CHECK(attempted && !store.dirty);

    /* A failing save (stick full, removed or write-protected) backs off:
       twice the debounce, doubling up to the retry bound, instead of
       writing until it fails every debounce period. */
    char unavailable[160];
    snprintf(unavailable, sizeof(unavailable), "%s/missing/profile.cfg",
             path);
    store.path = unavailable;
    tilefinch_settings_set_ui_scale(profile, 2);
    t += UINT64_C(20000000);
    psp_profile_store_mark_dirty(&store, t);
    uint64_t now = t + 700000u;
    CHECK(!psp_profile_store_flush_due(&store, now, 700000u, false,
                                       &attempted));
    CHECK(attempted && store.dirty);
    uint64_t expected_delay = 1400000u;
    unsigned attempts = 1;
    for (unsigned step = 0; step < 12u; step++) {
        CHECK(psp_profile_store_flush_due(
            &store, now + expected_delay - 1u, 700000u, false, &attempted));
        CHECK(!attempted && store.dirty);
        now += expected_delay;
        CHECK(!psp_profile_store_flush_due(&store, now, 700000u, false,
                                           &attempted));
        CHECK(attempted && store.dirty);
        attempts++;
        expected_delay *= 2u;
        if (expected_delay > PSP_PROFILE_STORE_MAXIMUM_RETRY_US)
            expected_delay = PSP_PROFILE_STORE_MAXIMUM_RETRY_US;
    }
    /* Thirteen attempts in seven and a half minutes, where retrying every
       debounce period made about six hundred. */
    CHECK(attempts == 13u && now - t > UINT64_C(440000000));
    /* A new edit does not restart retrying at the debounce. */
    psp_profile_store_mark_dirty(&store, now + 1000u);
    CHECK(psp_profile_store_flush_due(&store, now + 701000u, 700000u, false,
                                      &attempted));
    CHECK(!attempted && store.dirty);
    /* The stick is back: the scheduled retry saves and the backoff ends. */
    store.path = path;
    now += expected_delay;
    CHECK(psp_profile_store_flush_due(&store, now, 700000u, false,
                                      &attempted));
    CHECK(attempted && !store.dirty && store.retry_delay_us == 0);
    tilefinch_settings_set_ui_scale(profile, 1);
    psp_profile_store_mark_dirty(&store, now + 1u);
    CHECK(psp_profile_store_flush_due(&store, now + 700001u, 700000u, false,
                                      &attempted));
    CHECK(attempted && !store.dirty);

    browser_profile_destroy(loaded);
    loaded = browser_profile_create(&budget);
    CHECK(loaded != NULL);
    CHECK(tilefinch_settings_load(loaded, path));
    CHECK(tilefinch_settings_ui_scale(loaded) == 1);
    browser_profile_destroy(loaded);
    /* A primary boot could not read blocks the store's saves until a
       retry finds it gone; the backup this run loaded from stays. */
    CHECK(tilefinch_settings_save(profile, path) && chmod(path, 0) == 0);
    loaded = browser_profile_create(&budget);
    bool loaded_from_backup = loaded != NULL
        && tilefinch_settings_load(loaded, path);
    PspProfileStore unread;
    psp_profile_store_init(&unread, loaded, path);
    tilefinch_settings_set_ui_scale(loaded, 2);
    psp_profile_store_mark_dirty(&unread, 1u);
    bool refused = loaded_from_backup && !psp_profile_store_flush(&unread)
        && unread.dirty;
    CHECK(chmod(path, 0600) == 0);
    char backup[200];
    snprintf(backup, sizeof(backup), "%s.bak", path);
    CHECK(refused && remove(path) == 0 && psp_profile_store_flush(&unread)
          && !unread.dirty && file_exists(path) && file_exists(backup));
    remove_generations(path);
    browser_profile_destroy(loaded);
    browser_profile_destroy(profile);
    CHECK(budget.current == 0);
    puts("psp-profile-store-tests: all checks passed");
    return 0;
}

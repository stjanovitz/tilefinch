#include "tilefinch/browser_tabs.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CHECK(value) do { \
    if (!(value)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #value); \
        return 1; \
    } \
} while (0)

static bool commit_page(
    NavigationSession *navigation, unsigned index)
{
    static const char html[] =
        "<!doctype html><title>Page</title><p>tab history</p>";
    char url[64];
    snprintf(url, sizeof(url), "https://tabs.test/%u", index);
    uint64_t generation = navigation_begin(navigation);
    return navigation_commit_html(
        navigation, generation, url, html, sizeof(html) - 1u,
        480, NULL, NULL, true);
}

static int test_history_alias_refusal(void)
{
    Budget budget;
    budget_init(&budget, 1024u * 1024u);
    static const char redirector[] = "https://tabs.test/start";
    static const char saved[] = "https://tabs.test/article";
    NavigationSession session = {.budget = &budget, .history_count = 1};
    NavigationEntry entry = {.url = (char *)redirector, .basic_view = true,
                             .scroll_y = 137, .history_document_id = 42};
    entry.effective_url = budget_malloc(&budget, sizeof(saved));
    CHECK(entry.effective_url != NULL);
    memcpy(entry.effective_url, saved, sizeof(saved));
    session.history = &entry;
    session.page.loaded = true;
    session.page.history_document_id = 43;
    snprintf(session.page.document_url, sizeof(session.page.document_url), "%s#chapter", saved);
    budget_inject_failure_after(&budget, 0);
    navigation_bind_history_document(&session);
    budget_clear_failure_injection(&budget);
    CHECK(entry.view_detached && entry.effective_url == NULL && entry.history_document_id == 0
          && entry.basic_view && entry.detached_scroll_y == 137
          && !strcmp(navigation_entry_view_url(&entry), saved));
    snprintf(session.page.document_url, sizeof(session.page.document_url), "%s", redirector);
    navigation_bind_history_document(&session);
    CHECK(entry.view_detached && !strcmp(navigation_entry_view_url(&entry), saved));
    snprintf(session.page.document_url, sizeof(session.page.document_url), "%s", saved);
    navigation_bind_history_document(&session);
    CHECK(!entry.view_detached && !strcmp(navigation_entry_view_url(&entry), saved)
          && entry.basic_view && entry.history_document_id == 43);
    budget_free(&budget, entry.effective_url);
    CHECK(budget.current == 0);
    return 0;
}

int main(void)
{
    CHECK(test_history_alias_refusal() == 0);
    Budget budget;
    budget_init(&budget, 8u * 1024u * 1024u);
    budget_install_lexbor(&budget);
    NavigationSession navigation;
    CHECK(navigation_init(&navigation, &budget, 8));
    for (unsigned index = 0; index < 6; index++)
        CHECK(commit_page(&navigation, index));
    CHECK(navigation.history_count == 6
          && navigation.history_index == 5);
    navigation.history[5].scroll_y = 73;
    navigation.history[5].focus_kind = 2;
    navigation.history[5].focus_index = 4;
    navigation.history[5].focus_identity = UINT64_C(1234567);

    size_t bytes_before_tabs = budget.current;
    for (size_t point = 0; point < 2u; point++) {
        budget_inject_failure_after(&budget, point);
        BrowserTabs *refused = browser_tabs_create(&budget, &navigation);
        budget_clear_failure_injection(&budget);
        CHECK(refused == NULL && budget.current == bytes_before_tabs);
    }
    size_t allocations_before_tabs = budget.allocation_count;
    BrowserTabs *tabs = browser_tabs_create(&budget, &navigation);
    CHECK(tabs != NULL
          && browser_tabs_count(tabs) == 1
          && browser_tabs_active_index(tabs) == 0
          && budget.allocation_count == allocations_before_tabs + 2u
          && browser_tabs_resident_bytes(tabs) < 12u * 1024u
          && browser_tabs_owned_bytes() <= 152u * 1024u);
    const BrowserTabSnapshot *first = browser_tabs_active(tabs);
    CHECK(first != NULL
          && first->history_count == BROWSER_TAB_HISTORY_LIMIT
          && first->history_index == 3
          && strcmp(first->history[0].url, "https://tabs.test/2") == 0
          && strcmp(first->history[3].url, "https://tabs.test/5") == 0
          && first->history[3].scroll_y == 73
          && first->history[3].focus_kind == 2
          && first->history[3].focus_index == 4
          && first->history[3].focus_identity == UINT64_C(1234567));
    size_t capture_allocations = budget.allocation_count;
    size_t capture_bytes = budget.current;
    budget_inject_failure_after(&budget, 0);
    CHECK(browser_tabs_capture_active(tabs, &navigation));
    budget_clear_failure_injection(&budget);
    CHECK(budget.allocation_count == capture_allocations
          && budget.current == capture_bytes);
    char *valid_url = navigation.history[5].url;
    navigation.history[5].url = "";
    CHECK(!browser_tabs_capture_active(tabs, &navigation)
          && strcmp(browser_tabs_active(tabs)->history[3].url,
                    "https://tabs.test/5") == 0);
    navigation.history[5].url = valid_url;
    /* Both the history request and the owning document survive a tab
       round trip; transactional refusal leaves the previous snapshot. */
    navigation.history[5].effective_url = "https://tabs.test/final";
    navigation.history[5].basic_view = true;
    NavigationHistoryRecord records[BROWSER_TAB_HISTORY_LIMIT];
    budget_inject_failure_after(&budget, 0);
    CHECK(!browser_tabs_capture_active(tabs, &navigation));
    budget_clear_failure_injection(&budget);
    CHECK(!first->history[3].basic_view && first->controls == NULL);
    CHECK(browser_tabs_capture_active(tabs, &navigation)
        && browser_tab_history_records(first, records, NULL, NULL)
        && strcmp(first->history[3].url, "https://tabs.test/5") == 0
        && !strcmp(records[3].effective_url, "https://tabs.test/final")
        && first->history[3].basic_view && first->history[3].scroll_y == 73
        && first->history[3].focus_identity == UINT64_C(1234567)
        && strcmp(navigation.history[5].url, "https://tabs.test/5") == 0);
    navigation.history[5].view_detached = true;
    navigation.history[5].detached_view_url = "https://tabs.test/article";
    navigation.history[5].detached_scroll_y = 92;
    navigation.history[5].control_count = 1u;
    CHECK(browser_tabs_capture_active(tabs, &navigation)
        && browser_tab_history_records(first, records, NULL, NULL)
        && !strcmp(records[3].url, "https://tabs.test/5")
        && !strcmp(records[3].effective_url, "https://tabs.test/final")
        && !strcmp(navigation_record_view_url(&records[3]), "https://tabs.test/article")
        && records[3].view_detached && records[3].detached_scroll_y == 92
        && records[3].basic_view && records[3].focus_identity == UINT64_C(1234567)
        && records[3].control_count == 1u);
    navigation.history[5].view_detached = false;
    navigation.history[5].detached_view_url = NULL;
    navigation.history[5].control_count = 0;
    navigation.history[5].effective_url = NULL;
    navigation.history[5].basic_view = false;
    CHECK(browser_tabs_capture_active(tabs, &navigation));
    CHECK(strcmp(browser_tabs_active_find_query(tabs), "") == 0
          && browser_tabs_set_active_find_query(tabs, "portable console")
          && strcmp(browser_tabs_active_find_query(tabs),
                    "portable console") == 0);

    size_t created = 0;
    CHECK(browser_tabs_add(
              tabs, "https://tilefinch.local/home", "New Tab", &created)
          && created == 1
          && browser_tabs_active_index(tabs) == 1
          && strcmp(browser_tabs_active_find_query(tabs), "") == 0);
    CHECK(browser_tabs_add(
              tabs, "https://example.test/", "Example", &created)
          && created == 2
          && browser_tabs_add(
                 tabs, "https://third.test/", "Third", &created)
          && created == 3
          && browser_tabs_add(
                 tabs, "https://fourth.test/", "Fourth", &created)
          && created == 4
          && !browser_tabs_add(
                 tabs, "https://overflow.test/", "Too many", NULL));
    CHECK(browser_tabs_count(tabs) == BROWSER_TAB_LIMIT
          && browser_tabs_resident_bytes(tabs) <= 48u * 1024u);
    CHECK(browser_tabs_select(tabs, 0)
          && browser_tabs_remove(tabs, 1)
          && browser_tabs_count(tabs) == 4
          && browser_tabs_active_index(tabs) == 0);
    char hibernation_path[160];
    snprintf(
        hibernation_path, sizeof(hibernation_path),
        "/tmp/tilefinch-tab-%ld.bin", (long) getpid());
    char session_path[160];
    snprintf(
        session_path, sizeof(session_path),
        "/tmp/tilefinch-tabs-session-%ld.bin", (long) getpid());
    char session_backup[180];
    char session_temporary[180];
    snprintf(
        session_backup, sizeof(session_backup), "%s.bak", session_path);
    snprintf(
        session_temporary, sizeof(session_temporary), "%s.tmp", session_path);
    unlink(session_path);
    unlink(session_backup);
    unlink(session_temporary);
    size_t resident_before = browser_tabs_resident_bytes(tabs);
    CHECK(!browser_tabs_hibernate(
              tabs, 1, "/missing/tilefinch/tab.bin")
          && browser_tabs_tab(tabs, 1) != NULL
          && browser_tabs_hibernate(tabs, 1, hibernation_path)
          && browser_tabs_hibernated(tabs, 1)
          && browser_tabs_tab(tabs, 1) == NULL
          && strcmp(browser_tabs_title(tabs, 1), "Example") == 0
          && browser_tabs_resident_bytes(tabs)
                 + sizeof(BrowserTabSnapshot) == resident_before
          && !browser_tabs_select(tabs, 1)
          && !browser_tabs_hibernate(tabs, 2, hibernation_path));
    CHECK(browser_tabs_save_session(
        tabs, session_path, hibernation_path));
    BrowserTabs *restored = browser_tabs_create(&budget, &navigation);
    CHECK(restored != NULL
          && browser_tabs_restore_session(restored, session_path)
          && browser_tabs_count(restored) == 4
          && browser_tabs_active_index(restored) == 0
          && strcmp(browser_tabs_active_find_query(restored),
                    "portable console") == 0
          && !browser_tabs_hibernated(restored, 1)
          && strcmp(browser_tabs_tab(restored, 1)->history[0].url,
                    "https://example.test/") == 0);
    browser_tabs_destroy(restored);

    /* Every successful publication retains the preceding complete session.
       Recovery from a sole backup must preserve it across the next save, and
       recovery from a corrupt primary must retire that primary before it can
       rotate over the good generation. */
    CHECK(browser_tabs_set_active_find_query(tabs, "new primary")
          && browser_tabs_save_session(tabs, session_path, hibernation_path)
          && access(session_backup, F_OK) == 0);
    BrowserTabs *retry = browser_tabs_create(&budget, &navigation);
    CHECK(retry != NULL);
    budget_inject_failure_after(&budget, 0);
    CHECK(!browser_tabs_restore_session(retry, session_path));
    budget_clear_failure_injection(&budget);
    CHECK(!browser_tabs_save_session(retry, session_path, hibernation_path)
          && access(session_path, F_OK) == 0
          && browser_tabs_restore_session(retry, session_path)
          && strcmp(browser_tabs_active_find_query(retry), "new primary") == 0);
    browser_tabs_destroy(retry);
    CHECK(unlink(session_path) == 0);
    BrowserTabs *backup_restored = browser_tabs_create(&budget, &navigation);
    CHECK(backup_restored != NULL
          && browser_tabs_restore_session(backup_restored, session_path)
          && strcmp(browser_tabs_active_find_query(backup_restored),
                    "portable console") == 0
          && access(session_path, F_OK) != 0
          && browser_tabs_set_active_find_query(
                 backup_restored, "after backup")
          && browser_tabs_save_session(
                 backup_restored, session_path, hibernation_path)
          && access(session_backup, F_OK) == 0);
    FILE *corrupt_session = fopen(session_path, "wb");
    CHECK(corrupt_session != NULL
          && fwrite("broken", 1, 6, corrupt_session) == 6
          && fclose(corrupt_session) == 0);
    BrowserTabs *corrupt_restored = browser_tabs_create(&budget, &navigation);
    CHECK(corrupt_restored != NULL
          && browser_tabs_restore_session(corrupt_restored, session_path)
          && strcmp(browser_tabs_active_find_query(corrupt_restored),
                    "portable console") == 0
          && access(session_path, F_OK) != 0
          && browser_tabs_set_active_find_query(
                 corrupt_restored, "after corrupt primary")
          && browser_tabs_save_session(
                 corrupt_restored, session_path, hibernation_path)
          && access(session_backup, F_OK) == 0);
    /* A refused save reads the unread session again: unreadable or intact
       but never restored keeps refusing; confirmed absent saves again. */
    CHECK(chmod(session_path, 0) == 0);
    BrowserTabs *unread = browser_tabs_create(&budget, &navigation);
    bool unread_refused = unread != NULL
        && !browser_tabs_restore_session(unread, session_path)
        && browser_tabs_session_save_blocked(unread)
        && !browser_tabs_save_session(unread, session_path, hibernation_path)
        && browser_tabs_session_save_blocked(unread);
    CHECK(chmod(session_path, 0600) == 0);
    CHECK(unread_refused && unlink(session_path) == 0
          && unlink(session_backup) == 0
          && browser_tabs_save_session(unread, session_path, hibernation_path)
          && !browser_tabs_session_save_blocked(unread)
          && access(session_path, F_OK) == 0);
    browser_tabs_destroy(unread);
    unread = browser_tabs_create(&budget, &navigation);
    CHECK(unread != NULL && chmod(session_path, 0) == 0);
    unread_refused = !browser_tabs_restore_session(unread, session_path);
    CHECK(chmod(session_path, 0600) == 0);
    CHECK(unread_refused
          && !browser_tabs_save_session(unread, session_path, hibernation_path)
          && !browser_tabs_save_session(unread, session_path, hibernation_path)
          && browser_tabs_session_save_blocked(unread)
          && browser_tabs_restore_session(unread, session_path)
          && !browser_tabs_session_save_blocked(unread));
    browser_tabs_destroy(unread);
    browser_tabs_destroy(corrupt_restored);
    browser_tabs_destroy(backup_restored);
    /* Restore Off removes the fallback and stage as well as the primary.
       A failed deletion still attempts both other names. */
    CHECK(browser_tabs_save_session(tabs, session_path, hibernation_path)
          && access(session_path, F_OK) == 0 && access(session_backup, F_OK) == 0
          && mkdir(session_temporary, 0700) == 0);
    char session_blocker[200];
    snprintf(session_blocker, sizeof(session_blocker), "%s/blocker", session_temporary);
    FILE *occupied = fopen(session_blocker, "wb");
    CHECK(occupied != NULL && fclose(occupied) == 0);
    CHECK(!browser_tabs_clear_session(tabs, session_path)
          && access(session_path, F_OK) != 0
          && access(session_backup, F_OK) != 0
          && !browser_tabs_restore_session(tabs, session_path)
          && access(hibernation_path, F_OK) == 0);
    CHECK(unlink(session_blocker) == 0 && rmdir(session_temporary) == 0);
    FILE *staged = fopen(session_temporary, "wb");
    CHECK(staged != NULL && fclose(staged) == 0
          && browser_tabs_clear_session(tabs, session_path)
          && access(session_temporary, F_OK) != 0
          && browser_tabs_clear_session(tabs, session_path));
    budget_inject_failure_after(&budget, 0);
    CHECK(!browser_tabs_rehydrate(tabs, 1, hibernation_path)
          && browser_tabs_hibernated(tabs, 1));
    budget_clear_failure_injection(&budget);
    CHECK(browser_tabs_rehydrate(tabs, 1, hibernation_path)
          && !browser_tabs_hibernated(tabs, 1)
          && browser_tabs_tab(tabs, 1) != NULL
          && strcmp(browser_tabs_tab(tabs, 1)->history[0].url,
                    "https://example.test/") == 0
          && browser_tabs_resident_bytes(tabs) == resident_before);
    CHECK(browser_tabs_hibernate(tabs, 1, hibernation_path));
    FILE *corrupt = fopen(hibernation_path, "r+b");
    CHECK(corrupt != NULL && fseek(corrupt, -1, SEEK_END) == 0);
    int last_byte = fgetc(corrupt);
    CHECK(last_byte != EOF && fseek(corrupt, -1, SEEK_END) == 0
          && fputc(last_byte ^ 0x5a, corrupt) != EOF
          && fclose(corrupt) == 0
          && !browser_tabs_rehydrate(tabs, 1, hibernation_path)
          && browser_tabs_hibernated(tabs, 1));
    CHECK(browser_tabs_remove(tabs, 1)
          && browser_tabs_count(tabs) == 3
          && browser_tabs_active_index(tabs) == 0);
    for (size_t index = 0; index < browser_tabs_count(tabs); index++)
        CHECK(!browser_tabs_hibernated(tabs, index));
    char long_title[400];
    memset(long_title, 'T', sizeof(long_title));
    long_title[sizeof(long_title) - 1u] = '\0';
    CHECK(browser_tabs_update_active_document(
              tabs, "https://tabs.test/5", long_title)
          && browser_tabs_active(tabs)
                 ->history[browser_tabs_active(tabs)->history_index]
                 .title[NAVIGATION_TITLE_LIMIT - 1u] == '\0');

    size_t count = 0;
    size_t current = 0;
    CHECK(browser_tab_history_records(
              browser_tabs_active(tabs), records, &count, &current)
          && count == 4 && current == 3);
    const NavigationEntry *before = navigation_current(&navigation);
    CHECK(before != NULL);
    char before_url[NAVIGATION_URL_LIMIT];
    snprintf(before_url, sizeof(before_url), "%s", before->url);
    budget_inject_failure_after(&budget, 0);
    CHECK(!navigation_replace_history(
        &navigation, records, count, current));
    budget_clear_failure_injection(&budget);
    CHECK(navigation.history_count == 6
          && strcmp(navigation_current(&navigation)->url, before_url) == 0);
    char oversized_url[NAVIGATION_URL_LIMIT + 1u];
    char oversized_title[NAVIGATION_TITLE_LIMIT + 1u];
    memset(oversized_url, 'u', sizeof(oversized_url));
    memset(oversized_title, 't', sizeof(oversized_title));
    oversized_url[sizeof(oversized_url) - 1u] = '\0';
    oversized_title[sizeof(oversized_title) - 1u] = '\0';
    NavigationHistoryRecord oversized = {
        .url = oversized_url,
        .title = "title"
    };
    CHECK(!navigation_replace_history(&navigation, &oversized, 1, 0)
          && navigation.history_count == 6
          && strcmp(navigation_current(&navigation)->url, before_url) == 0);
    oversized.url = "https://tabs.test/oversized-title";
    oversized.title = oversized_title;
    CHECK(!navigation_replace_history(&navigation, &oversized, 1, 0)
          && navigation.history_count == 6
          && strcmp(navigation_current(&navigation)->url, before_url) == 0);
    CHECK(navigation_replace_history(
              &navigation, records, count, current)
          && navigation.history_count == 4
          && navigation.history_index == 3
          && strcmp(
                 navigation_current(&navigation)->url,
                 "https://tabs.test/5") == 0);

    browser_tabs_destroy(tabs);
    unlink(hibernation_path);
    unlink(session_path);
    unlink(session_backup);
    unlink(session_temporary);
    navigation_destroy(&navigation);
    CHECK(budget_uninstall_lexbor(&budget));
    CHECK(budget.current == 0
          && budget_active_allocations(&budget, NULL) == 0);
    puts("browser-tabs-tests: ok");
    return 0;
}

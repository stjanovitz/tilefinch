#include "tilefinch/session.h"
#include "tilefinch/session_persistence.h"
#include "tilefinch/sha256.h"
#include "../src/tilefinch_test_faults.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CHECK(condition) do {                                                \
    if (!(condition)) {                                                      \
        fprintf(stderr, "SITE STORAGE failed at %s:%d: %s\n",               \
                __FILE__, __LINE__, #condition);                             \
        return 1;                                                            \
    }                                                                        \
} while (0)

#define MIB (1024u * 1024u)

static const char *const game = "https://game.test/play";
static const char *const news = "https://news.test/";

static char directory[128];
static char value[600u * 1024u];

static bool file_exists(const char *name)
{
    char path[256];
    snprintf(path, sizeof(path), "%s/%s", directory, name);
    FILE *file = fopen(path, "rb");
    if (file != NULL) fclose(file);
    return file != NULL;
}

static long file_size(const char *name)
{
    char path[256];
    snprintf(path, sizeof(path), "%s/%s", directory, name);
    FILE *file = fopen(path, "rb");
    if (file == NULL) return -1;
    fseek(file, 0, SEEK_END);
    long size = ftell(file);
    fclose(file);
    return size;
}

/* The always-kept file for an origin: p-<first 128 bits of SHA-256>. */
static bool origin_file_name(const char *origin, char *name, size_t capacity)
{
    uint8_t digest[32];
    if (!tilefinch_sha256_digest((const uint8_t *) origin,
                                 strlen(origin), digest))
        return false;
    static const char hex[] = "0123456789abcdef";
    char tag[33];
    for (size_t i = 0; i < 16u; i++) {
        tag[i * 2u] = hex[digest[i] >> 4];
        tag[i * 2u + 1u] = hex[digest[i] & 0x0fu];
    }
    tag[32] = '\0';
    snprintf(name, capacity, "p-%s", tag);
    return true;
}

static bool always_file(char *name, size_t capacity)
{
    return origin_file_name("https://game.test", name, capacity)
        && file_exists(name);
}

static int test_per_site_allowances(void)
{
    Budget budget;
    budget_init(&budget, 2u * MIB);   /* no room to grow */
    BrowserSession session;
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && session.site_store == NULL);
    /* Each site has its own allowance: the old 16 KiB pool shared by every
       origin would refuse the second site. */
    memset(value, 'a', 20u * 1024u);
    CHECK(browser_session_storage_set(&session, game, true, "k", value,
                                      20u * 1024u)
          && browser_session_storage_set(&session, news, true, "k", value,
                                         20u * 1024u)
          && session.site_store != NULL);
    /* Key and value both count, and sessionStorage shares the allowance. */
    CHECK(!browser_session_storage_set(
              &session, game, false, "s", value,
              BROWSER_SITE_STORAGE_INITIAL_BYTES - 20u * 1024u - 1u)
          && browser_session_storage_set(
                 &session, game, false, "s", value,
                 BROWSER_SITE_STORAGE_INITIAL_BYTES - 20u * 1024u - 2u));
    BrowserSiteStorageInfo info;
    CHECK(browser_session_site_storage_info_for(&session, game, &info)
          && info.tier == BROWSER_SITE_STORAGE_MEMORY
          && info.bytes == BROWSER_SITE_STORAGE_INITIAL_BYTES
          && info.limit_bytes == BROWSER_SITE_STORAGE_INITIAL_BYTES
          && info.item_count == 2);
    /* Unconfigured: no Memory Stick offer is made. */
    CHECK(!browser_session_site_storage_take_request(&session, NULL));
    /* Clearing everything returns the session to one pointer. */
    CHECK(browser_session_clear_site_data(&session, game)
          && browser_session_clear_site_data(&session, news)
          && session.site_store == NULL);
    browser_session_destroy(&session);
    CHECK(budget.current == 0);
    return 0;
}

static int test_memory_storage_refusal_rollback(void)
{
    size_t create_attempts = 0u, replace_attempts = 0u;
    for (unsigned phase = 0; phase < 2u; phase++) {
        size_t *attempts = phase == 0u ? &create_attempts : &replace_attempts;
        for (size_t point = 0;; point++) {
            Budget budget;
            budget_init(&budget, 2u * MIB);
            BrowserSession session;
            CHECK(browser_session_init(&session, &budget, 32u * 1024u));
            if (phase != 0u)
                CHECK(browser_session_storage_set(
                    &session, game, true, "probe", "old", 3u));
            budget_inject_failure_after(
                &budget, point == 0u ? SIZE_MAX : point - 1u);
            bool stored = browser_session_storage_set(
                &session, game, true, "probe",
                phase == 0u ? "new" : "replacement",
                phase == 0u ? 3u : 11u);
            if (point == 0u) {
                CHECK(stored);
                *attempts = SIZE_MAX - budget.failure_injection_countdown;
                CHECK(*attempts > 0u && *attempts < 16u);
            } else {
                CHECK(!stored && budget.injected_failure_count == 1u);
                const char *value_after = NULL;
                size_t length_after = 0u;
                bool found = browser_session_storage_get(
                    &session, game, true, "probe",
                    &value_after, &length_after);
                CHECK(phase == 0u ? !found
                                  : found && length_after == 3u
                                    && memcmp(value_after, "old", 3u) == 0);
            }
            budget_clear_failure_injection(&budget);
            CHECK(browser_session_storage_set(
                &session, game, true, "probe", "replacement", 11u));
            const char *value_after = NULL;
            size_t length_after = 0u;
            CHECK(browser_session_storage_get(
                &session, game, true, "probe",
                &value_after, &length_after)
                && length_after == 11u
                && memcmp(value_after, "replacement", 11u) == 0);
            browser_session_destroy(&session);
            CHECK(budget.current == 0u);
            if (point == *attempts) break;
        }
    }
    return 0;
}

static int test_background_growth(void)
{
    Budget budget;
    budget_init(&budget, 16u * MIB);
    BrowserSession session;
    CHECK(browser_session_init(&session, &budget, 32u * 1024u));
    memset(value, 'g', 300u * 1024u);
    CHECK(browser_session_storage_set(&session, game, true, "save", value,
                                      300u * 1024u));
    BrowserSiteStorageInfo info;
    CHECK(browser_session_site_storage_info_for(&session, game, &info)
          && info.limit_bytes == 512u * 1024u);
    /* The per-site RAM ceiling holds even with memory to spare. */
    CHECK(!browser_session_storage_set(&session, game, true, "more", value,
                                       250u * 1024u));
    /* So does the total across sites. */
    CHECK(browser_session_storage_set(&session, news, true, "a", value,
                                      400u * 1024u)
          && !browser_session_storage_set(
                 &session, "https://third.test/", true, "a", value,
                 400u * 1024u));
    const char *read = NULL;
    size_t length = 0;
    CHECK(browser_session_storage_get(&session, game, true, "save", &read,
                                      &length)
          && length == 300u * 1024u && read[0] == 'g');
    browser_session_destroy(&session);
    CHECK(budget.current == 0);
    return 0;
}

static int test_offer_and_session_grant(void)
{
    Budget budget;
    budget_init(&budget, 2u * MIB);
    BrowserSession session;
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_site_storage_configure(&session, directory));
    memset(value, 'v', 40u * 1024u);
    CHECK(browser_session_storage_set(&session, game, true, "a", value,
                                      20u * 1024u)
          && browser_session_opfs_create(&session, game, "/saves",
                                         BROWSER_OPFS_DIRECTORY)
                 == BROWSER_OPFS_OK
          && browser_session_opfs_create(&session, game, "/saves/slot",
                                         BROWSER_OPFS_FILE)
                 == BROWSER_OPFS_OK
          && browser_session_opfs_write(&session, game, "/saves/slot",
                                        (const unsigned char *) "state", 5)
                 == BROWSER_OPFS_OK
          && browser_session_storage_set(&session, game, false, "tab", "1",
                                         1));
    /* Out of RAM: the write fails and one offer carries the sizes the
       prompt shows. */
    CHECK(!browser_session_storage_set(&session, game, true, "b", value,
                                       40u * 1024u));
    BrowserSiteStorageRequest request;
    size_t current = 20u * 1024u + 1u + 6u + 11u + 5u + 3u + 1u;
    CHECK(browser_session_site_storage_take_request(&session, &request)
          && strcmp(request.origin, "https://game.test") == 0
          && request.current_bytes == current
          && request.needed_bytes == current + 40u * 1024u + 1u
          && request.stick_limit_bytes
                 == BROWSER_SITE_STORAGE_STICK_SITE_BYTES);
    /* Not offered again while the prompt is up. */
    CHECK(!browser_session_storage_set(&session, game, true, "b", value,
                                       40u * 1024u)
          && !browser_session_site_storage_take_request(&session, NULL));
    CHECK(browser_session_site_storage_grant(&session, game, false)
          && file_exists("s-00") && file_exists("session-files"));
    BrowserSiteStorageInfo info;
    CHECK(browser_session_site_storage_info_for(&session, game, &info)
          && info.tier == BROWSER_SITE_STORAGE_STICK_SESSION
          && info.limit_bytes == BROWSER_SITE_STORAGE_STICK_SITE_BYTES
          && info.bytes == current && info.file_bytes > current);
    /* Everything reads back from the Memory Stick, and the write that ran
       out now fits. */
    const char *read = NULL;
    size_t length = 0;
    BrowserOpfsView view;
    CHECK(browser_session_storage_get(&session, game, true, "a", &read,
                                      &length)
          && length == 20u * 1024u && read[0] == 'v' && read[length] == 0
          && browser_session_storage_get(&session, game, false, "tab", &read,
                                         &length)
          && length == 1 && read[0] == '1'
          && browser_session_opfs_stat(&session, game, "/saves/slot", &view)
                 == BROWSER_OPFS_OK
          && view.data == NULL && view.data_length == 5
          && browser_session_opfs_read(&session, game, "/saves/slot", &view)
                 == BROWSER_OPFS_OK
          && memcmp(view.data, "state", 5) == 0
          && browser_session_storage_set(&session, game, true, "b", value,
                                         40u * 1024u)
          && browser_session_storage_length(&session, game, true) == 2);
    /* A stick site takes OPFS files past the RAM per-file limit. */
    CHECK(browser_session_opfs_write(&session, game, "/saves/slot",
                                     (const unsigned char *) value,
                                     100u * 1024u) == BROWSER_OPFS_OK);
    /* The site's RAM is released: another site gets the whole pool. */
    CHECK(browser_session_storage_set(&session, news, true, "n", value,
                                      30u * 1024u));
    browser_session_destroy(&session);
    CHECK(budget.current == 0 && !file_exists("s-00")
          && !file_exists("session-files"));
    return 0;
}

static int test_decline_and_policies(void)
{
    Budget budget;
    budget_init(&budget, 2u * MIB);
    BrowserSession session;
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_site_storage_configure(&session, directory));
    memset(value, 'd', 40u * 1024u);
    CHECK(!browser_session_storage_set(&session, game, true, "a", value,
                                       40u * 1024u)
          && browser_session_site_storage_take_request(&session, NULL));
    browser_session_site_storage_decline(&session, game);
    CHECK(!browser_session_storage_set(&session, game, true, "a", value,
                                       40u * 1024u)
          && !browser_session_site_storage_take_request(&session, NULL));
    /* RAM only: never offered. */
    CHECK(browser_session_site_storage_set_policy(
              &session, news, BROWSER_SITE_STORAGE_MEMORY_ONLY)
          && !browser_session_storage_set(&session, news, true, "a", value,
                                          40u * 1024u)
          && !browser_session_site_storage_take_request(&session, NULL));
    /* Offers switched off globally. */
    browser_session_site_storage_set_offers(&session, false);
    CHECK(!browser_session_storage_set(&session, "https://third.test/",
                                       true, "a", value, 40u * 1024u)
          && !browser_session_site_storage_take_request(&session, NULL));
    browser_session_site_storage_set_offers(&session, true);
    /* A write too big even for the Memory Stick is not offered. */
    CHECK(!browser_session_storage_set(
              &session, "https://fourth.test/", true, "a", value,
              BROWSER_SITE_STORAGE_STICK_VALUE_BYTES + 1u)
          && !browser_session_site_storage_take_request(&session, NULL));
    /* Standing choices are listed for the Storage menu. */
    BrowserSiteStorageInfo info;
    CHECK(browser_session_site_storage_count(&session) == 1
          && browser_session_site_storage_info(&session, 0, &info)
          && strcmp(info.origin, "https://news.test") == 0
          && info.policy == BROWSER_SITE_STORAGE_MEMORY_ONLY);
    browser_session_destroy(&session);
    CHECK(budget.current == 0);
    return 0;
}

static int test_always_survives_reboot(void)
{
    Budget budget;
    budget_init(&budget, 2u * MIB);
    BrowserSession session;
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_site_storage_configure(&session, directory));
    CHECK(browser_session_storage_set(&session, game, true, "level", "7", 1)
          && browser_session_storage_set(&session, game, false, "tab", "x",
                                         1)
          && browser_session_opfs_create(&session, game, "/save",
                                         BROWSER_OPFS_FILE)
                 == BROWSER_OPFS_OK
          && browser_session_opfs_write(&session, game, "/save",
                                        (const unsigned char *) "abc", 3)
                 == BROWSER_OPFS_OK
          && browser_session_site_storage_grant(&session, game, true));
    char name[64];
    CHECK(always_file(name, sizeof(name)));
    /* Later writes and removals are logged. */
    CHECK(browser_session_storage_set(&session, game, true, "level", "8", 1)
          && browser_session_storage_set(&session, game, true, "gone", "1",
                                         1));
    browser_session_storage_remove(&session, game, true, "gone");
    /* "Clear session storage" keeps an always-kept site's files. */
    browser_session_opfs_clear_all(&session);
    browser_session_destroy(&session);
    CHECK(budget.current == 0 && always_file(name, sizeof(name)));

    /* Next boot: registered from the profile, loaded on first use. */
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_site_storage_configure(&session, directory)
          && browser_session_site_storage_set_policy(
                 &session, game, BROWSER_SITE_STORAGE_STICK));
    BrowserSiteStorageInfo info;
    CHECK(browser_session_site_storage_info_for(&session, game, &info)
          && !info.loaded && info.file_bytes == (size_t) file_size(name));
    const char *read = NULL;
    size_t length = 0;
    BrowserOpfsView view;
    CHECK(browser_session_storage_get(&session, game, true, "level", &read,
                                      &length)
          && length == 1 && read[0] == '8'
          && !browser_session_storage_get(&session, game, true, "gone", NULL,
                                          NULL)
          && !browser_session_storage_get(&session, game, false, "tab", NULL,
                                          NULL)
          && browser_session_opfs_read(&session, game, "/save", &view)
                 == BROWSER_OPFS_OK
          && view.data_length == 3 && memcmp(view.data, "abc", 3) == 0);

    /* Switching back to Ask keeps the data until exit, then deletes it. */
    CHECK(browser_session_site_storage_set_policy(
              &session, game, BROWSER_SITE_STORAGE_ASK)
          && !always_file(name, sizeof(name))
          && browser_session_storage_get(&session, game, true, "level",
                                         &read, &length));
    browser_session_destroy(&session);
    CHECK(budget.current == 0 && !file_exists("s-00")
          && !always_file(name, sizeof(name)));
    return 0;
}

static int test_forget_and_clear(void)
{
    Budget budget;
    budget_init(&budget, 2u * MIB);
    BrowserSession session;
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_site_storage_configure(&session, directory)
          && browser_session_storage_set(&session, game, true, "k", "v", 1)
          && browser_session_site_storage_set_policy(
                 &session, game, BROWSER_SITE_STORAGE_STICK));
    char name[64];
    CHECK(always_file(name, sizeof(name))
          && browser_session_site_storage_tier(&session, game)
                 == BROWSER_SITE_STORAGE_STICK_ALWAYS
          && browser_session_site_storage_tier(&session, news)
                 == BROWSER_SITE_STORAGE_MEMORY);
    /* "Clear local storage" covers every site, in RAM and on the stick,
       and leaves the site's other storage and its choice alone. */
    CHECK(browser_session_storage_set(&session, news, true, "r", "1", 1)
          && browser_session_opfs_create(&session, game, "/keep",
                                         BROWSER_OPFS_FILE)
                 == BROWSER_OPFS_OK);
    CHECK(browser_session_storage_clear_all(&session, true));
    CHECK(!browser_session_storage_get(&session, news, true, "r", NULL,
                                       NULL)
          && !browser_session_storage_get(&session, game, true, "k", NULL,
                                          NULL)
          && browser_session_opfs_stat(&session, game, "/keep", NULL)
                 == BROWSER_OPFS_OK
          && browser_session_site_storage_tier(&session, game)
                 == BROWSER_SITE_STORAGE_STICK_ALWAYS);
    /* The removals are logged: a reboot does not bring the key back, even
       when the site is cleared before its first use that boot. */
    CHECK(browser_session_storage_set(&session, game, true, "k", "v", 1));
    browser_session_destroy(&session);
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_site_storage_configure(&session, directory)
          && browser_session_site_storage_set_policy(
                 &session, game, BROWSER_SITE_STORAGE_STICK));
    /* A site whose file cannot be loaded keeps its data, so the clear
       reports failure rather than success. */
    budget_inject_failure_after(&budget, 0);
    bool refused = !browser_session_storage_clear_all(&session, true);
    budget_clear_failure_injection(&budget);
    CHECK(refused
          && browser_session_storage_get(&session, game, true, "k", NULL,
                                         NULL)
          && browser_session_storage_clear_all(&session, true));
    browser_session_destroy(&session);
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_site_storage_configure(&session, directory)
          && browser_session_site_storage_set_policy(
                 &session, game, BROWSER_SITE_STORAGE_STICK)
          && !browser_session_storage_get(&session, game, true, "k", NULL,
                                          NULL)
          && browser_session_opfs_stat(&session, game, "/keep", NULL)
                 == BROWSER_OPFS_OK
          && browser_session_storage_set(&session, game, true, "k", "v",
                                         1));
    /* Clear site data empties the site but keeps the choice. */
    CHECK(browser_session_clear_site_data(&session, game)
          && !always_file(name, sizeof(name))
          && !browser_session_storage_get(&session, game, true, "k", NULL,
                                          NULL)
          && browser_session_storage_set(&session, game, true, "k", "w", 1)
          && always_file(name, sizeof(name)));
    /* Forget deletes the file and the choice. */
    CHECK(browser_session_site_storage_forget(&session, game)
          && !always_file(name, sizeof(name))
          && browser_session_site_storage_count(&session) == 0);
    browser_session_destroy(&session);
    CHECK(budget.current == 0);
    return 0;
}

/* True when any file in the storage directory contains NEEDLE. */
static bool directory_contains(const char *needle)
{
    static const char *const names[] = {
        "s-00", "s-01", "s-02", "session-files"
    };
    char always[64];
    (void) always_file(always, sizeof(always));
    char candidates[8][80];
    size_t count = 0;
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        snprintf(candidates[count++], sizeof(candidates[0]), "%s", names[i]);
    snprintf(candidates[count++], sizeof(candidates[0]), "%s", always);
    snprintf(candidates[count++], sizeof(candidates[0]), "%s.tmp", always);
    snprintf(candidates[count++], sizeof(candidates[0]), "%s.bak", always);
    size_t needle_length = strlen(needle);
    static unsigned char contents[64u * 1024u];
    for (size_t i = 0; i < count; i++) {
        char path[256];
        snprintf(path, sizeof(path), "%s/%s", directory, candidates[i]);
        FILE *file = fopen(path, "rb");
        if (file == NULL) continue;
        size_t length = fread(contents, 1, sizeof(contents), file);
        fclose(file);
        for (size_t at = 0; at + needle_length <= length; at++)
            if (memcmp(contents + at, needle, needle_length) == 0)
                return true;
    }
    return false;
}

/* IS-04: clearing storage on a Memory Stick site removes the values from
   the card, not only from the index. */
static int test_clear_scrubs_stick_values(void)
{
    static const char secret[] = "SECRET-TOKEN-4417";
    static const char other[] = "SESSION-ONLY-9921";
    Budget budget;
    budget_init(&budget, 2u * MIB);
    BrowserSession session;
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_site_storage_configure(&session, directory)
          && browser_session_storage_set(&session, game, true, "token",
                                         secret, sizeof(secret) - 1u)
          && browser_session_storage_set(&session, game, true, "keep", "1",
                                         1)
          && browser_session_site_storage_set_policy(
                 &session, game, BROWSER_SITE_STORAGE_STICK));
    char name[64];
    CHECK(always_file(name, sizeof(name)) && directory_contains(secret));
    /* The user's "Clear local storage". */
    CHECK(browser_session_storage_clear_all(&session, true)
          && !directory_contains(secret)
          && !browser_session_storage_get(&session, game, true, "keep",
                                          NULL, NULL));
    /* The page's localStorage.clear() with another live kind kept. */
    CHECK(browser_session_storage_set(&session, game, true, "token", secret,
                                      sizeof(secret) - 1u)
          && browser_session_storage_set(&session, game, false, "tab", other,
                                         sizeof(other) - 1u)
          && directory_contains(secret)
          && browser_session_storage_clear(&session, game, true)
          && !directory_contains(secret)
          && browser_session_storage_get(&session, game, false, "tab", NULL,
                                         NULL));
    browser_session_destroy(&session);
    /* sessionStorage written to an always-kept log is gone after the next
       load of that log. */
    CHECK(directory_contains(other));
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_site_storage_configure(&session, directory)
          && browser_session_site_storage_set_policy(
                 &session, game, BROWSER_SITE_STORAGE_STICK)
          && !browser_session_storage_get(&session, game, false, "tab", NULL,
                                          NULL)
          && !directory_contains(other));
    CHECK(browser_session_site_storage_forget(&session, game));
    browser_session_destroy(&session);
    CHECK(budget.current == 0 && !always_file(name, sizeof(name)));
    return 0;
}

/* IS-05: a stick record that could not be flushed is reported failed at
   once and costs nothing written after it; a read error at load fails the
   load rather than ending the log there. */
static int test_unflushed_append_is_refused(void)
{
    Budget budget;
    budget_init(&budget, 2u * MIB);
    BrowserSession session;
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_site_storage_configure(&session, directory)
          && browser_session_site_storage_set_policy(
                 &session, game, BROWSER_SITE_STORAGE_STICK)
          && browser_session_storage_set(&session, game, true, "a", "1", 1));
    TilefinchTestFaults *faults = tilefinch_test_faults();
    faults->fail_site_storage_flushes = 1;
    CHECK(!browser_session_storage_set(&session, game, true, "lost", "2", 1)
          && faults->fail_site_storage_flushes == 0
          && !browser_session_storage_get(&session, game, true, "lost", NULL,
                                          NULL));
    CHECK(browser_session_storage_set(&session, game, true, "b", "3", 1)
          && browser_session_storage_set(&session, game, true, "c", "4", 1));
    browser_session_destroy(&session);

    const char *read = NULL;
    size_t length = 0;
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_site_storage_configure(&session, directory)
          && browser_session_site_storage_set_policy(
                 &session, game, BROWSER_SITE_STORAGE_STICK));
    /* A read error on the second record: the load fails and keeps the
       file as it is. */
    faults->fail_site_storage_load_read_at = 2;
    CHECK(!browser_session_storage_get(&session, game, true, "a", NULL,
                                       NULL));
    CHECK(browser_session_storage_get(&session, game, true, "a", &read,
                                      &length)
          && length == 1 && read[0] == '1'
          && browser_session_storage_get(&session, game, true, "b", &read,
                                         &length)
          && length == 1 && read[0] == '3'
          && browser_session_storage_get(&session, game, true, "c", &read,
                                         &length)
          && length == 1 && read[0] == '4'
          && !browser_session_storage_get(&session, game, true, "lost", NULL,
                                          NULL));
    CHECK(browser_session_site_storage_forget(&session, game));
    browser_session_destroy(&session);
    CHECK(budget.current == 0);
    return 0;
}

static int test_torn_tail_and_compaction(void)
{
    Budget budget;
    budget_init(&budget, 4u * MIB);
    BrowserSession session;
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_site_storage_configure(&session, directory)
          && browser_session_site_storage_set_policy(
                 &session, game, BROWSER_SITE_STORAGE_STICK));
    memset(value, 'c', 64u * 1024u);
    /* Rewriting one key leaves dead records; the log is rewritten before
       it grows past twice the dead threshold plus live data. */
    for (int round = 0; round < 40; round++) {
        value[0] = (char) ('A' + round % 26);
        CHECK(browser_session_storage_set(&session, game, true, "big", value,
                                          64u * 1024u));
    }
    CHECK(browser_session_storage_set(&session, game, true, "small", "ok",
                                      2));
    browser_session_destroy(&session);
    char name[64];
    CHECK(always_file(name, sizeof(name)));
    long size = file_size(name);
    CHECK(size > 0 && size < 600L * 1024L);
    /* A crash mid-append leaves a torn record: what came before loads. */
    char path[256];
    snprintf(path, sizeof(path), "%s/%s", directory, name);
    FILE *file = fopen(path, "ab");
    CHECK(file != NULL && fwrite("\x01\x01\x05\x00garbage", 1, 11, file)
                              == 11);
    fclose(file);
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_site_storage_configure(&session, directory)
          && browser_session_site_storage_set_policy(
                 &session, game, BROWSER_SITE_STORAGE_STICK));
    const char *read = NULL;
    size_t length = 0;
    CHECK(browser_session_storage_get(&session, game, true, "big", &read,
                                      &length)
          && length == 64u * 1024u && read[0] == 'A' + 39 % 26
          && browser_session_storage_get(&session, game, true, "small",
                                         &read, &length)
          && length == 2
          /* Rewritten without the torn tail (and any dead records). */
          && file_size(name) <= size
          && file_size(name) >= (long) (64u * 1024u + 2u * 24u + 10u));
    /* New writes land after the good records, and survive a reload. */
    CHECK(browser_session_storage_set(&session, game, true, "after", "1",
                                      1));
    browser_session_destroy(&session);
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_site_storage_configure(&session, directory)
          && browser_session_site_storage_set_policy(
                 &session, game, BROWSER_SITE_STORAGE_STICK)
          && browser_session_storage_get(&session, game, true, "after",
                                         &read, &length)
          && browser_session_site_storage_forget(&session, game));
    browser_session_destroy(&session);
    CHECK(budget.current == 0);
    return 0;
}

/* A page that rewrites all of its data once must not leave the log at
   twice its live size: found on a device, where 24 rewritten 64 KiB chunks
   left 3.1 MB for 1.5 MB of data. */
static int test_full_rewrite_compacts(void)
{
    Budget budget;
    budget_init(&budget, 4u * MIB);
    BrowserSession session;
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_site_storage_configure(&session, directory)
          && browser_session_site_storage_set_policy(
                 &session, game, BROWSER_SITE_STORAGE_STICK));
    char key[16];
    for (int pass = 0; pass < 2; pass++) {
        for (int chunk = 0; chunk < 24; chunk++) {
            memset(value, 'a' + (chunk + pass) % 26, 64u * 1024u);
            snprintf(key, sizeof(key), "chunk%d", chunk);
            CHECK(browser_session_storage_set(&session, game, true, key,
                                              value, 64u * 1024u));
        }
    }
    char name[64];
    CHECK(always_file(name, sizeof(name)));
    long live = 24L * (64L * 1024L + 6L + 24L);
    CHECK(file_size(name) < live + live / 4);
    browser_session_destroy(&session);
    /* The same at load: a log written by a build that never compacted. */
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_site_storage_configure(&session, directory)
          && browser_session_site_storage_set_policy(
                 &session, game, BROWSER_SITE_STORAGE_STICK));
    const char *read = NULL;
    size_t length = 0;
    CHECK(browser_session_storage_get(&session, game, true, "chunk23", &read,
                                      &length)
          && length == 64u * 1024u && read[0] == 'a' + 24 % 26
          && file_size(name) < live + live / 4
          && browser_session_site_storage_forget(&session, game));
    browser_session_destroy(&session);
    CHECK(budget.current == 0);
    return 0;
}

/* Overwrites every chunk until a compaction has run (the armed fault
   is consumed); false if none did. */
static bool rewrite_until_compaction(BrowserSession *session, bool *armed)
{
    char key[16];
    for (int pass = 0; pass < 3 && *armed; pass++) {
        for (int chunk = 0; chunk < 24 && *armed; chunk++) {
            memset(value, 'a' + (chunk + pass) % 26, 64u * 1024u);
            snprintf(key, sizeof(key), "chunk%d", chunk);
            if (!browser_session_storage_set(session, game, true, key,
                                             value, 64u * 1024u))
                return false;
        }
    }
    return !*armed;
}

static bool chunks_readable(BrowserSession *session)
{
    char key[16];
    for (int chunk = 0; chunk < 24; chunk++) {
        const char *read = NULL;
        size_t length = 0;
        snprintf(key, sizeof(key), "chunk%d", chunk);
        if (!browser_session_storage_get(session, game, true, key, &read,
                                         &length)
            || length != 64u * 1024u) return false;
    }
    return true;
}

/* Writes a copy of the site file from under name to, with one byte
   flipped: at at, or (at < 0) in the second record's key. */
static bool damaged_copy(const char *from, const char *to, long at)
{
    char path[256];
    snprintf(path, sizeof(path), "%s/%s", directory, from);
    FILE *file = fopen(path, "rb");
    if (file == NULL) return false;
    static unsigned char bytes[4u * MIB];
    size_t length = fread(bytes, 1, sizeof(bytes), file);
    fclose(file);
    if (at < 0) {
        int seen = 0;
        for (size_t i = 0; i + 5 <= length && at < 0; i++)
            if (memcmp(bytes + i, "chunk", 5) == 0 && ++seen == 2)
                at = (long) i;
    }
    if (at < 0 || (size_t) at >= length) return false;
    bytes[at] ^= 0x5a;
    snprintf(path, sizeof(path), "%s/%s", directory, to);
    file = fopen(path, "wb");
    if (file == NULL) return false;
    bool written = fwrite(bytes, 1, length, file) == length;
    return fclose(file) == 0 && written;
}

/* After a crash mid-swap, a rewritten log beside the backup is adopted
   only if every record and value in it checks out; one with an intact
   header but a damaged record or value gives way to the backup. */
static int test_swap_recovery_checks_contents(void)
{
    Budget budget;
    budget_init(&budget, 4u * MIB);
    BrowserSession session;
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_site_storage_configure(&session, directory)
          && browser_session_site_storage_set_policy(
                 &session, game, BROWSER_SITE_STORAGE_STICK));
    TilefinchTestFaults *faults = tilefinch_test_faults();
    char name[64], backup[80];
    (void) always_file(name, sizeof(name));
    snprintf(backup, sizeof(backup), "%s.bak", name);
    for (int round = 0; round < 2; round++) {
        faults->replace_file_crash_after_backup = true;
        CHECK(rewrite_until_compaction(
            &session, &faults->replace_file_crash_after_backup));
        browser_session_destroy(&session);
        /* The log's name holds the backup's records with one damaged: a
           record's key, then a byte of the last (live) record's value. */
        long size = file_size(backup);
        CHECK(!file_exists(name) && size > 0
              && damaged_copy(backup, name, round == 0 ? -1 : size - 1000));
        CHECK(browser_session_init(&session, &budget, 32u * 1024u)
              && browser_session_site_storage_configure(&session, directory)
              && browser_session_site_storage_set_policy(
                     &session, game, BROWSER_SITE_STORAGE_STICK)
              && chunks_readable(&session)
              && file_exists(name) && !file_exists(backup));
    }
    CHECK(browser_session_site_storage_forget(&session, game));
    browser_session_destroy(&session);
    CHECK(budget.current == 0);
    return 0;
}

/* A compaction swaps the rewritten log in without ever leaving the site
   without a complete one: a power loss right after the original moved
   aside loses nothing at the next boot, and a failed swap puts the
   original back so this session keeps reading it. */
static int test_compaction_swap_is_crash_safe(void)
{
    Budget budget;
    budget_init(&budget, 4u * MIB);
    BrowserSession session;
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_site_storage_configure(&session, directory)
          && browser_session_site_storage_set_policy(
                 &session, game, BROWSER_SITE_STORAGE_STICK));
    TilefinchTestFaults *faults = tilefinch_test_faults();
    faults->replace_file_crash_after_backup = true;
    CHECK(rewrite_until_compaction(
        &session, &faults->replace_file_crash_after_backup));
    char name[64], other[80];
    (void) always_file(name, sizeof(name));
    /* "Power loss": the original is only the backup now. */
    snprintf(other, sizeof(other), "%s.bak", name);
    CHECK(!file_exists(name) && file_exists(other));
    /* A damaged log beside the backup does not cost the backup: only a
       log whose header holds replaces it. */
    char damaged_path[256];
    snprintf(damaged_path, sizeof(damaged_path), "%s/%s", directory, name);
    FILE *damaged = fopen(damaged_path, "wb");
    CHECK(damaged != NULL && fputs("damaged", damaged) >= 0
          && fclose(damaged) == 0);
    browser_session_destroy(&session);
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_site_storage_configure(&session, directory)
          && browser_session_site_storage_set_policy(
                 &session, game, BROWSER_SITE_STORAGE_STICK)
          && chunks_readable(&session)
          && file_exists(name) && !file_exists(other));
    snprintf(other, sizeof(other), "%s.tmp", name);
    CHECK(!file_exists(other));

    /* The swap's rename fails: the original is restored and read on. */
    faults->replace_file_fail_install = true;
    CHECK(rewrite_until_compaction(
        &session, &faults->replace_file_fail_install));
    CHECK(file_exists(name) && !file_exists(other)
          && chunks_readable(&session)
          && browser_session_storage_set(&session, game, true, "after",
                                         "x", 1));
    browser_session_destroy(&session);
    const char *read = NULL;
    size_t length = 0;
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_site_storage_configure(&session, directory)
          && browser_session_site_storage_set_policy(
                 &session, game, BROWSER_SITE_STORAGE_STICK)
          && chunks_readable(&session)
          && browser_session_storage_get(&session, game, true, "after",
                                         &read, &length)
          && length == 1
          && browser_session_site_storage_forget(&session, game));
    browser_session_destroy(&session);
    CHECK(budget.current == 0);
    return 0;
}

/* A removal the Memory Stick refuses to log is reported and not applied,
   so it cannot silently come back at the next boot. */
static int test_failed_removal_is_not_applied(void)
{
    Budget budget;
    budget_init(&budget, 4u * MIB);
    BrowserSession session;
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_site_storage_configure(&session, directory)
          && browser_session_site_storage_set_policy(
                 &session, game, BROWSER_SITE_STORAGE_STICK)
          && browser_session_storage_set(&session, game, true, "keep",
                                         "value", 5)
          && browser_session_storage_set(&session, game, true, "other",
                                         "v", 1));
    TilefinchTestFaults *faults = tilefinch_test_faults();
    const char *read = NULL;
    size_t length = 0;
    faults->fail_site_storage_appends = 1;
    CHECK(!browser_session_storage_remove(&session, game, true, "keep")
          && browser_session_storage_get(&session, game, true, "keep",
                                         &read, &length)
          && length == 5);
    faults->fail_site_storage_appends = 2;
    CHECK(!browser_session_storage_clear(&session, game, true)
          && browser_session_storage_get(&session, game, true, "keep",
                                         &read, &length)
          && browser_session_storage_get(&session, game, true, "other",
                                         &read, &length));
    browser_session_destroy(&session);
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_site_storage_configure(&session, directory)
          && browser_session_site_storage_set_policy(
                 &session, game, BROWSER_SITE_STORAGE_STICK)
          && browser_session_storage_get(&session, game, true, "keep",
                                         &read, &length)
          && length == 5
          && browser_session_storage_remove(&session, game, true, "keep")
          && !browser_session_storage_get(&session, game, true, "keep",
                                          &read, &length));
    browser_session_destroy(&session);
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_site_storage_configure(&session, directory)
          && browser_session_site_storage_set_policy(
                 &session, game, BROWSER_SITE_STORAGE_STICK)
          && !browser_session_storage_get(&session, game, true, "keep",
                                          &read, &length)
          && browser_session_site_storage_forget(&session, game));
    browser_session_destroy(&session);
    CHECK(budget.current == 0 && faults->fail_site_storage_appends == 0);
    return 0;
}

static int test_snapshot_skips_stick_sites(void)
{
    Budget budget;
    budget_init(&budget, 4u * MIB);
    BrowserSession session;
    char snapshot[192];
    snprintf(snapshot, sizeof(snapshot), "%s/local.bin", directory);
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_site_storage_configure(&session, directory)
          && browser_session_storage_set(&session, news, true, "ram", "1", 1)
          && browser_session_storage_set(&session, game, true, "stick", "2",
                                         1)
          && browser_session_site_storage_set_policy(
                 &session, game, BROWSER_SITE_STORAGE_STICK)
          && browser_session_persistence_save(
                 &session, snapshot, BROWSER_SESSION_PERSIST_LOCAL_STORAGE,
                 NULL) == BROWSER_SESSION_PERSISTENCE_OK);
    browser_session_destroy(&session);
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_site_storage_configure(&session, directory)
          && browser_session_site_storage_set_policy(
                 &session, game, BROWSER_SITE_STORAGE_STICK)
          && browser_session_persistence_load(
                 &session, snapshot, BROWSER_SESSION_PERSIST_LOCAL_STORAGE,
                 NULL) == BROWSER_SESSION_PERSISTENCE_OK);
    const char *read = NULL;
    size_t length = 0;
    CHECK(browser_session_storage_get(&session, news, true, "ram", &read,
                                      &length)
          && browser_session_storage_get(&session, game, true, "stick",
                                         &read, &length)
          && length == 1 && read[0] == '2'
          && browser_session_storage_length(&session, game, true) == 1
          && browser_session_site_storage_forget(&session, game));
    browser_session_destroy(&session);
    browser_session_persistence_remove(snapshot);
    CHECK(budget.current == 0);
    return 0;
}

static int test_captive_portal_is_ram_only(void)
{
    Budget budget;
    budget_init(&budget, 2u * MIB);
    BrowserSession session;
    memset(value, 'p', 40u * 1024u);
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_site_storage_configure(&session, directory)
          && browser_session_storage_set(&session, game, true, "k", "v", 1)
          && browser_session_captive_portal_begin(&session,
                                                  "http://portal.test/")
          && !browser_session_storage_get(&session, game, true, "k", NULL,
                                          NULL)
          && !browser_session_storage_set(&session, "http://portal.test/",
                                          true, "big", value, 40u * 1024u)
          && !browser_session_site_storage_take_request(&session, NULL));
    browser_session_captive_portal_end(&session);
    CHECK(browser_session_storage_get(&session, game, true, "k", NULL,
                                      NULL));
    browser_session_destroy(&session);
    CHECK(budget.current == 0);
    return 0;
}

static int test_boot_cleanup(void)
{
    char path[256];
    snprintf(path, sizeof(path), "%s/s-03", directory);
    FILE *file = fopen(path, "wb");
    CHECK(file != NULL);
    fclose(file);
    /* Without the marker nothing is scanned or removed. */
    browser_site_storage_remove_session_files(directory);
    CHECK(file_exists("s-03"));
    snprintf(path, sizeof(path), "%s/session-files", directory);
    file = fopen(path, "wb");
    CHECK(file != NULL);
    fclose(file);
    browser_site_storage_remove_session_files(directory);
    CHECK(!file_exists("s-03") && !file_exists("session-files"));
    return 0;
}

static bool read_log(const char *name, unsigned char *bytes, size_t capacity,
                     size_t *length)
{
    char path[256];
    snprintf(path, sizeof(path), "%s/%s", directory, name);
    FILE *file = fopen(path, "rb");
    if (file == NULL) return false;
    *length = fread(bytes, 1, capacity, file);
    bool okay = !ferror(file) && fgetc(file) == EOF;
    return fclose(file) == 0 && okay;
}

static bool write_log(const char *name, const unsigned char *bytes,
                      size_t length)
{
    char path[256];
    snprintf(path, sizeof(path), "%s/%s", directory, name);
    FILE *file = fopen(path, "wb");
    if (file == NULL) return false;
    bool okay = fwrite(bytes, 1, length, file) == length;
    return fclose(file) == 0 && okay;
}

static bool log_unchanged(const char *name, const unsigned char *bytes,
                          size_t length)
{
    static unsigned char current[64u * 1024u];
    size_t current_length = 0;
    return read_log(name, current, sizeof(current), &current_length)
        && current_length == length && memcmp(current, bytes, length) == 0;
}

static void remove_log(const char *name)
{
    char path[256];
    snprintf(path, sizeof(path), "%s/%s", directory, name);
    remove(path);
}

static int test_previous_storage(unsigned action)
{
    Budget budget;
    budget_init(&budget, 2u * MIB);
    BrowserSession session;
    CHECK(browser_session_init(&session, &budget, 32768)
          && browser_session_site_storage_configure(&session, directory)
          && browser_session_site_storage_set_policy(&session, game, BROWSER_SITE_STORAGE_STICK)
          && browser_session_storage_set(&session, game, true, "key", "saved", 5));
    browser_session_destroy(&session);
    /* Persistent basename shipped for https://game.test. */
    const char *legacy = "p-1c80e4794d544156";
    const char *backup = "p-1c80e4794d544156.bak";
    const char *temp = "p-1c80e4794d544156.tmp";
    unsigned char bytes[256];
    size_t length = 0;
    char name[64], path[256];
    CHECK(always_file(name, sizeof(name)) && read_log(name, bytes, sizeof(bytes), &length));
    snprintf(path, sizeof(path), "%s/%s", directory, name);
    CHECK(unlink(path) == 0);
    if (action != 0) CHECK(write_log(legacy, bytes, length));
    if (action != 1) {
        CHECK(write_log(backup, bytes, length) && write_log(temp, bytes, length - 1));
    }
    CHECK(browser_session_init(&session, &budget, 32768)
          && browser_session_site_storage_configure(&session, directory)
          && browser_session_site_storage_set_policy(&session, game, BROWSER_SITE_STORAGE_STICK));
    if (action == 2) {
        CHECK(browser_session_site_storage_forget(&session, game));
    } else {
        if (action == 1) {
            tilefinch_test_faults()->fail_site_storage_open_at = 1;
            CHECK(!browser_session_storage_set(&session, game, true, "other", "x", 1));
            CHECK(file_exists(legacy) && !file_exists(name));
        }
        const char *read = NULL;
        size_t size = 0;
        CHECK(browser_session_storage_get(&session, game, true, "key", &read, &size)
              && size == 5 && !memcmp(read, "saved", 5) && file_exists(name));
        CHECK(browser_session_site_storage_forget(&session, game));
    }
    CHECK(!file_exists(legacy) && !file_exists(backup) && !file_exists(temp));
    browser_session_destroy(&session);
    CHECK(budget.current == 0);
    return 0;
}

/* IS-06 and IS-17: an always-kept log a later release wrote, or one that
   names another origin under the same hashed name, is never removed,
   truncated or replaced on this site's behalf. */
static int test_newer_and_foreign_logs_are_kept(void)
{
    Budget budget;
    budget_init(&budget, 2u * MIB);
    BrowserSession session;
    char name[64], backup[80];
    static unsigned char log[64u * 1024u], older[64u * 1024u];
    size_t log_length = 0, older_length = 0;

    /* A newer format beside a valid .bak of this release. */
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_site_storage_configure(&session, directory)
          && browser_session_storage_set(&session, game, true, "k", "v", 1)
          && browser_session_site_storage_set_policy(
                 &session, game, BROWSER_SITE_STORAGE_STICK));
    browser_session_destroy(&session);
    CHECK(always_file(name, sizeof(name))
          && read_log(name, log, sizeof(log), &log_length)
          && log_length > 8u);
    snprintf(backup, sizeof(backup), "%s.bak", name);
    memcpy(older, log, log_length);
    older_length = log_length;
    CHECK(write_log(backup, older, older_length));
    log[4] = 3u;
    CHECK(write_log(name, log, log_length));
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_site_storage_configure(&session, directory)
          && browser_session_site_storage_set_policy(
                 &session, game, BROWSER_SITE_STORAGE_STICK)
          && !browser_session_storage_get(&session, game, true, "k", NULL,
                                          NULL));
    (void) browser_session_storage_set(&session, game, true, "k", "x", 1);
    CHECK(log_unchanged(name, log, log_length)
          && log_unchanged(backup, older, older_length));
    browser_session_destroy(&session);
    CHECK(log_unchanged(name, log, log_length)
          && log_unchanged(backup, older, older_length));
    remove_log(name);
    remove_log(backup);

    /* Another origin's log under game.test's name (a hash collision). */
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_site_storage_configure(&session, directory)
          && browser_session_storage_set(&session, news, true, "n", "1", 1)
          && browser_session_site_storage_set_policy(
                 &session, news, BROWSER_SITE_STORAGE_STICK));
    browser_session_destroy(&session);
    char news_name[64];
    CHECK(origin_file_name("https://news.test", news_name, sizeof(news_name)));
    CHECK(read_log(news_name, log, sizeof(log), &log_length));
    remove_log(news_name);
    CHECK(write_log(name, log, log_length));
    /* First use after a boot: the load refuses and keeps the file. */
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_site_storage_configure(&session, directory)
          && browser_session_site_storage_set_policy(
                 &session, game, BROWSER_SITE_STORAGE_STICK)
          && !browser_session_storage_get(&session, game, true, "n", NULL,
                                          NULL));
    (void) browser_session_storage_set(&session, game, true, "k", "x", 1);
    (void) browser_session_site_storage_forget(&session, game);
    CHECK(log_unchanged(name, log, log_length));
    browser_session_destroy(&session);
    /* A RAM site moved to the stick does not create its log over it. */
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_site_storage_configure(&session, directory)
          && browser_session_storage_set(&session, game, true, "k", "v", 1));
    (void) browser_session_site_storage_set_policy(
        &session, game, BROWSER_SITE_STORAGE_STICK);
    (void) browser_session_storage_clear_all(&session, true);
    (void) browser_session_site_storage_forget(&session, game);
    CHECK(log_unchanged(name, log, log_length));
    browser_session_destroy(&session);
    CHECK(log_unchanged(name, log, log_length) && budget.current == 0);
    remove_log(name);
    return 0;
}

static int test_length_delimited_storage_keys(void)
{
    static const char binary[] = "id\0tail";
    static const size_t key_len = sizeof(binary) - 1u;
    Budget budget;
    budget_init(&budget, 2u * MIB);
    BrowserSession session;
    char name[64], snapshot[256];
    unsigned char header[16];
    size_t length = 0;
    FILE *file;
    const char *stored = NULL;
    const char *listed = NULL;
    snprintf(snapshot, sizeof(snapshot), "%s/binary-keys", directory);
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_storage_set(&session, game, true, "id", "a", 1)
          && browser_session_storage_set_bytes(
              &session, game, true, binary, key_len, "b", 1)
          && browser_session_storage_set(&session, game, true, "", "c", 1)
          && browser_session_persistence_save(
              &session, snapshot, BROWSER_SESSION_PERSIST_LOCAL_STORAGE,
              NULL) == BROWSER_SESSION_PERSISTENCE_OK);
    browser_session_destroy(&session);
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_persistence_load(
              &session, snapshot, BROWSER_SESSION_PERSIST_LOCAL_STORAGE,
              NULL) == BROWSER_SESSION_PERSISTENCE_OK
          && browser_session_storage_get(&session, game, true, "id", &stored,
                                         NULL) && strcmp(stored, "a") == 0
          && browser_session_storage_get(&session, game, true, "", &stored,
                                         NULL) && strcmp(stored, "c") == 0
          && browser_session_storage_get_bytes(
              &session, game, true, binary, key_len, &stored, NULL)
          && strcmp(stored, "b") == 0);
    CHECK(remove(snapshot) == 0
          && browser_session_storage_remove_bytes(
              &session, game, true, binary, key_len)
          && browser_session_storage_remove(&session, game, true, "")
          && browser_session_site_storage_configure(&session, directory)
          && browser_session_site_storage_set_policy(
              &session, game, BROWSER_SITE_STORAGE_STICK)
          && always_file(name, sizeof(name)));
    char log_path[256];
    snprintf(log_path, sizeof(log_path), "%s/%s", directory, name);
    file = fopen(log_path, "rb");
    CHECK(file != NULL && fread(header, 1, sizeof(header), file) == sizeof(header)
          && fclose(file) == 0 && header[4] == 1u);
    CHECK(browser_session_storage_set_bytes(
              &session, game, true, binary, key_len, "b", 1)
          && browser_session_storage_set(&session, game, true, "", "c", 1));
    browser_session_destroy(&session);
    file = fopen(log_path, "rb");
    CHECK(file != NULL && fread(header, 1, sizeof(header), file) == sizeof(header)
          && fclose(file) == 0 && header[4] == 2u);
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_site_storage_configure(&session, directory)
          && browser_session_site_storage_set_policy(
              &session, game, BROWSER_SITE_STORAGE_STICK)
          && browser_session_storage_key_bytes(
              &session, game, true, 1, &listed, &length)
          && length == key_len && memcmp(listed, binary, key_len) == 0
          && browser_session_storage_get(&session, game, true, "", &stored,
                                         NULL) && strcmp(stored, "c") == 0
          && browser_session_storage_get_bytes(
              &session, game, true, binary, key_len, &stored, NULL)
          && strcmp(stored, "b") == 0
          && browser_session_storage_remove_bytes(
              &session, game, true, binary, key_len)
          && browser_session_storage_get(&session, game, true, "id", &stored,
                                         NULL) && strcmp(stored, "a") == 0
          && !browser_session_storage_get_bytes(
              &session, game, true, binary, key_len, NULL, NULL)
          && browser_session_site_storage_forget(&session, game));
    browser_session_destroy(&session);
    CHECK(budget.current == 0 && !always_file(name, sizeof(name)));
    return 0;
}

static bool log_version(const char *log_path, unsigned char *version)
{
    unsigned char header[16];
    FILE *file = fopen(log_path, "rb");
    bool ok = file != NULL
        && fread(header, 1, sizeof(header), file) == sizeof(header);
    if (file != NULL && fclose(file) != 0) ok = false;
    if (ok) *version = header[4];
    return ok;
}

/* An empty sessionStorage key needs log version 2 only while its record is
   in the log. The reload drops that dead record, and the log must go back
   to version 1 so 0.1.52 still reads the site's localStorage. */
static int test_session_key_does_not_keep_version_two(void)
{
    Budget budget;
    budget_init(&budget, 2u * MIB);
    BrowserSession session;
    char name[64], log_path[256];
    unsigned char version = 0;
    const char *stored = NULL;
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_site_storage_configure(&session, directory)
          && browser_session_site_storage_set_policy(
              &session, game, BROWSER_SITE_STORAGE_STICK)
          && browser_session_storage_set(&session, game, true, "id", "a", 1)
          && always_file(name, sizeof(name)));
    snprintf(log_path, sizeof(log_path), "%s/%s", directory, name);
    CHECK(log_version(log_path, &version) && version == 1u);
    CHECK(browser_session_storage_set(&session, game, false, "", "s", 1)
          && log_version(log_path, &version) && version == 2u);
    /* Clearing it rewrites the log without that key. */
    CHECK(browser_session_storage_clear(&session, game, false)
          && log_version(log_path, &version) && version == 1u
          && browser_session_storage_set(&session, game, false, "", "s", 1)
          && log_version(log_path, &version) && version == 2u);
    browser_session_destroy(&session);
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_site_storage_configure(&session, directory)
          && browser_session_site_storage_set_policy(
              &session, game, BROWSER_SITE_STORAGE_STICK)
          && browser_session_storage_get(&session, game, true, "id", &stored,
                                         NULL) && strcmp(stored, "a") == 0
          && !browser_session_storage_get(&session, game, false, "", NULL,
                                          NULL)
          && log_version(log_path, &version) && version == 1u);
    /* A localStorage key that needs version 2 keeps it across a reload. */
    CHECK(browser_session_storage_set(&session, game, true, "", "c", 1)
          && log_version(log_path, &version) && version == 2u);
    browser_session_destroy(&session);
    CHECK(browser_session_init(&session, &budget, 32u * 1024u)
          && browser_session_site_storage_configure(&session, directory)
          && browser_session_site_storage_set_policy(
              &session, game, BROWSER_SITE_STORAGE_STICK)
          && browser_session_storage_get(&session, game, true, "", &stored,
                                         NULL) && strcmp(stored, "c") == 0
          && browser_session_storage_set(&session, game, false, "x", "s", 1)
          && browser_session_storage_clear(&session, game, false)
          && log_version(log_path, &version) && version == 2u
          && browser_session_site_storage_forget(&session, game));
    browser_session_destroy(&session);
    CHECK(budget.current == 0 && !always_file(name, sizeof(name)));
    return 0;
}

static int test_opfs_writer_locks_are_shared_and_owned(void)
{
    Budget budget;
    BrowserSession session;
    budget_init(&budget, 2u * MIB);
    CHECK(browser_session_init(&session, &budget, 32u * 1024u));
    const char *path = "/shared";
    CHECK(browser_session_opfs_create(&session, game, path, BROWSER_OPFS_FILE)
          == BROWSER_OPFS_OK
          && browser_session_opfs_create(&session, news, path, BROWSER_OPFS_FILE)
             == BROWSER_OPFS_OK);
    unsigned first_realm = 1, next_realm = 2;
    uint64_t first = 0, second = 0;
    CHECK(browser_session_opfs_lock(&session, game, path, &first_realm, false, &first)
             == BROWSER_OPFS_OK
          && first != 0
          && browser_session_opfs_lock(&session, game, path, &next_realm, false, &second)
             == BROWSER_OPFS_LOCKED
          && browser_session_opfs_remove(&session, news, path, false)
             == BROWSER_OPFS_OK);
    browser_session_opfs_unlock(&session, &next_realm, first);
    CHECK(browser_session_opfs_remove(&session, game, path, false)
          == BROWSER_OPFS_LOCKED);
    browser_session_opfs_unlock(&session, &first_realm, 0);
    CHECK(browser_session_opfs_lock(&session, game, path, &next_realm, false, &second)
          == BROWSER_OPFS_OK && second != first);
    browser_session_opfs_unlock(&session, &first_realm, first);
    CHECK(browser_session_opfs_remove(&session, game, path, false)
          == BROWSER_OPFS_LOCKED);
    browser_session_destroy(&session);
    CHECK(budget.current == 0);
    return 0;
}

static bool opfs_holds(BrowserSession *session, const char *path,
                       const char *expected)
{
    BrowserOpfsView view;
    size_t length = strlen(expected);
    return browser_session_opfs_read(session, game, path, &view)
               == BROWSER_OPFS_OK
           && view.data_length == length
           && (length == 0 || memcmp(view.data, expected, length) == 0);
}

static int test_storage_unavailable(void)
{
    Budget budget;
    budget_init(&budget, 2u * MIB);
    BrowserSession s;
    TilefinchTestFaults *faults = tilefinch_test_faults();
    for (int i = 0; i <= 4; i++) {
        CHECK(browser_session_init(&s, &budget, 32768)
              && browser_session_site_storage_configure(&s, directory)
              && browser_session_site_storage_set_policy(&s, game, BROWSER_SITE_STORAGE_STICK));
        if (!i) {
            CHECK(browser_session_storage_set(&s, game, true, "key", "a", 1)
                  && browser_session_opfs_create(&s, game, "/save", BROWSER_OPFS_FILE) == BROWSER_OPFS_OK
                  && browser_session_opfs_write(&s, game, "/save",
                         (const unsigned char *) "saveddata", 9) == BROWSER_OPFS_OK);
        } else {
            if (i <= 2) {
                faults->fail_site_storage_open_at = i;
                CHECK(!browser_session_storage_set(&s, game, true, "new", "b", 1));
            } else if (i == 3) {
                faults->fail_site_storage_load_read_at = 2;
                CHECK(!browser_session_storage_clear(&s, game, true));
                faults->fail_site_storage_load_read_at = 2;
                CHECK(!browser_session_storage_remove(&s, game, true, "key"));
                faults->fail_site_storage_load_read_at = 2;
                CHECK(browser_session_opfs_stat(&s, game, "/save", NULL) == BROWSER_OPFS_UNAVAILABLE);
                faults->fail_site_storage_load_read_at = 2;
                CHECK(browser_session_opfs_create(&s, game, "/save", BROWSER_OPFS_FILE)
                      == BROWSER_OPFS_UNAVAILABLE);
            }
            CHECK(browser_session_opfs_create(&s, game, "/save", BROWSER_OPFS_FILE) == BROWSER_OPFS_OK
                  && opfs_holds(&s, "/save", "saveddata")
                  && browser_session_storage_get(&s, game, true, "key", NULL, NULL));
        }
        if (i == 4) {
            faults->fail_site_compactions = 100;
            unsigned writes = 0;
            while (writes < 60 && browser_session_storage_set(
                       &s, game, true, "large", value, 256u * 1024u)) writes++;
            CHECK(writes >= 3 && writes < 60 && faults->fail_site_compactions >= 95);
            faults->fail_site_compactions = 0;
            bool recovered = false;
            for (unsigned retry = 0; retry < 32 && !recovered; retry++)
                recovered = browser_session_storage_set(&s, game, true, "large", value, 256u * 1024u);
            CHECK(recovered && opfs_holds(&s, "/save", "saveddata"));
            CHECK(browser_session_site_storage_forget(&s, game));
        }
        browser_session_destroy(&s);
        CHECK(!budget.current);
    }
    return 0;
}

static uint64_t opfs_generation(BrowserSession *session, const char *path)
{
    BrowserOpfsView view;
    return browser_session_opfs_stat(session, game, path, &view)
               == BROWSER_OPFS_OK ? view.generation : 0;
}

/* A shared writer commits only through its own live lease: the token, owner,
   origin, path and the generation it locked must all match. A commit moves
   every other shared lease on that entry to the new generation, while a
   write outside the lease or a clear-and-recreate makes them stale. Shared
   and exclusive leases exclude each other in both directions. */
static int test_opfs_commit_shared(void)
{
    Budget budget;
    BrowserSession session;
    budget_init(&budget, 2u * MIB);
    CHECK(browser_session_init(&session, &budget, 32u * 1024u));
    const char *path = "/doc";
    CHECK(browser_session_opfs_create(&session, game, path, BROWSER_OPFS_FILE)
              == BROWSER_OPFS_OK
          && browser_session_opfs_create(&session, game, "/other",
                                         BROWSER_OPFS_FILE) == BROWSER_OPFS_OK
          && browser_session_opfs_create(&session, news, path, BROWSER_OPFS_FILE)
              == BROWSER_OPFS_OK
          && browser_session_opfs_write(&session, game, path,
                 (const unsigned char *) "v0", 2) == BROWSER_OPFS_OK);
    unsigned first_realm = 1, next_realm = 2, other_realm = 3;
    uint64_t first = 0, second = 0, refused = 0;
    CHECK(browser_session_opfs_lock(&session, game, path, &first_realm, true,
                                    &first) == BROWSER_OPFS_OK
          && browser_session_opfs_lock(&session, game, path, &next_realm, true,
                                       &second) == BROWSER_OPFS_OK
          && first != 0 && second != 0 && first != second
          && browser_session_opfs_lock(&session, game, path, &other_realm,
                                       false, &refused) == BROWSER_OPFS_LOCKED);

    const unsigned char *bytes = (const unsigned char *) "v1";
    CHECK(browser_session_opfs_commit_shared(&session, game, path, &next_realm,
                                             first, bytes, 2) == BROWSER_OPFS_STALE
          && browser_session_opfs_commit_shared(&session, game, path,
                 &first_realm, 0, bytes, 2) == BROWSER_OPFS_STALE
          && browser_session_opfs_commit_shared(&session, game, path, NULL,
                 first, bytes, 2) == BROWSER_OPFS_STALE
          && browser_session_opfs_commit_shared(&session, game, path,
                 &first_realm, first + second, bytes, 2) == BROWSER_OPFS_STALE
          && browser_session_opfs_commit_shared(&session, game, "/other",
                 &first_realm, first, bytes, 2) == BROWSER_OPFS_STALE
          && browser_session_opfs_commit_shared(&session, news, path,
                 &first_realm, first, bytes, 2) == BROWSER_OPFS_STALE
          && opfs_holds(&session, path, "v0"));

    const uint64_t locked = opfs_generation(&session, path);
    CHECK(locked != 0
          && browser_session_opfs_commit_shared(&session, game, path,
                 &first_realm, first, bytes, 2) == BROWSER_OPFS_OK
          && opfs_holds(&session, path, "v1"));
    const uint64_t committed = opfs_generation(&session, path);
    CHECK(committed != 0 && committed != locked
          && browser_session_opfs_commit_shared(&session, game, path,
                 &next_realm, second, (const unsigned char *) "v2", 2)
              == BROWSER_OPFS_OK
          && opfs_holds(&session, path, "v2")
          && opfs_generation(&session, path) != committed
          && browser_session_opfs_commit_shared(&session, game, path,
                 &first_realm, first, (const unsigned char *) "v3", 2)
              == BROWSER_OPFS_OK);

    /* A write outside the lease replaces the snapshot both writers hold. */
    CHECK(browser_session_opfs_write(&session, game, path,
              (const unsigned char *) "outside", 7) == BROWSER_OPFS_OK
          && browser_session_opfs_commit_shared(&session, game, path,
                 &first_realm, first, bytes, 2) == BROWSER_OPFS_STALE
          && browser_session_opfs_commit_shared(&session, game, path,
                 &next_realm, second, bytes, 2) == BROWSER_OPFS_STALE
          && opfs_holds(&session, path, "outside"));
    browser_session_opfs_unlock(&session, &first_realm, 0);
    browser_session_opfs_unlock(&session, &next_realm, 0);

    /* An exclusive lease refuses shared ones and never commits as shared. */
    uint64_t exclusive = 0;
    CHECK(browser_session_opfs_lock(&session, game, path, &other_realm, false,
                                    &exclusive) == BROWSER_OPFS_OK
          && browser_session_opfs_lock(&session, game, path, &first_realm,
                                       true, &refused) == BROWSER_OPFS_LOCKED
          && browser_session_opfs_commit_shared(&session, game, path,
                 &other_realm, exclusive, bytes, 2) == BROWSER_OPFS_STALE
          && opfs_holds(&session, path, "outside"));
    browser_session_opfs_unlock(&session, &other_realm, exclusive);

    /* Clearing site data leaves the lease pointing at a file that is gone;
       a file recreated at the same path is not the one it locked. */
    CHECK(browser_session_opfs_lock(&session, game, path, &first_realm, true,
                                    &first) == BROWSER_OPFS_OK
          && browser_session_opfs_clear_all(&session)
          && browser_session_opfs_commit_shared(&session, game, path,
                 &first_realm, first, bytes, 2) == BROWSER_OPFS_NOT_FOUND
          && browser_session_opfs_create(&session, game, path, BROWSER_OPFS_FILE)
              == BROWSER_OPFS_OK
          && browser_session_opfs_commit_shared(&session, game, path,
                 &first_realm, first, bytes, 2) == BROWSER_OPFS_STALE
          && opfs_holds(&session, path, ""));
    browser_session_opfs_unlock(&session, &first_realm, 0);
    browser_session_destroy(&session);
    CHECK(budget.current == 0);
    return 0;
}

static int test_retirement_unlink_refusal(unsigned action)
{
    for (unsigned failure = 1; failure <= 3; failure++) {
        Budget budget; budget_init(&budget, 2u * MIB);
        BrowserSession session;
        CHECK(browser_session_init(&session, &budget, 32768)
              && browser_session_site_storage_configure(&session, directory)
              && browser_session_site_storage_set_policy(
                     &session, game, BROWSER_SITE_STORAGE_STICK)
              && browser_session_storage_set(&session, game, true, "keep", "value", 5));
        char name[64], temporary[80], backup[80];
        unsigned char bytes[256]; size_t length = 0;
        CHECK(always_file(name, sizeof(name))
              && read_log(name, bytes, sizeof(bytes), &length));
        snprintf(temporary, sizeof(temporary), "%s.tmp", name);
        snprintf(backup, sizeof(backup), "%s.bak", name);
        CHECK(write_log(temporary, bytes, length) && write_log(backup, bytes, length));
        tilefinch_test_faults()->fail_site_storage_remove_at = failure;
        bool removed = action == 0 ? browser_session_site_storage_forget(&session, game)
            : action == 1 ? browser_session_clear_site_data(&session, game)
            : browser_session_storage_clear_all(&session, true);
        CHECK(!removed && tilefinch_test_faults()->fail_site_storage_remove_at == 0);
        /* A failed whole-site retirement must keep both the record and its
           primary file usable. A localStorage clear has logged tombstones. */
        CHECK(file_exists(name));
        if (action != 2) {
            const char *read = NULL; size_t size = 0;
            CHECK(browser_session_storage_get(&session, game, true, "keep", &read, &size)
                  && size == 5 && !memcmp(read, "value", 5));
        } else {
            /* Even before the retry, a restart must not recover the older
               copy's values over the primary's committed removals. */
            browser_session_destroy(&session);
            CHECK(browser_session_init(&session, &budget, 32768)
                  && browser_session_site_storage_configure(&session, directory)
                  && browser_session_site_storage_set_policy(
                         &session, game, BROWSER_SITE_STORAGE_STICK)
                  && !browser_session_storage_get(&session, game, true, "keep", NULL, NULL));
        }
        CHECK(action == 0 ? browser_session_site_storage_forget(&session, game)
            : action == 1 ? browser_session_clear_site_data(&session, game)
            : browser_session_storage_clear_all(&session, true));
        CHECK(!file_exists(name) && !file_exists(temporary) && !file_exists(backup));
        browser_session_destroy(&session);
        CHECK(browser_session_init(&session, &budget, 32768)
              && browser_session_site_storage_configure(&session, directory)
              && browser_session_site_storage_set_policy(
                     &session, game, BROWSER_SITE_STORAGE_STICK)
              && !browser_session_storage_get(&session, game, true, "keep", NULL, NULL)
              && browser_session_site_storage_forget(&session, game));
        browser_session_destroy(&session);
        CHECK(budget.current == 0);
    }
    return 0;
}

static int test_session_cleanup_retry_marker(void)
{
    static const unsigned char data[] = "synthetic session data";
    CHECK(write_log("s-00", data, sizeof(data))
          && write_log("session-files", data, sizeof(data)));
    tilefinch_test_faults()->fail_site_storage_remove_at = 1;
    browser_site_storage_remove_session_files(directory);
    CHECK(tilefinch_test_faults()->fail_site_storage_remove_at == 0
          && file_exists("s-00") && file_exists("session-files"));
    browser_site_storage_remove_session_files(directory);
    CHECK(!file_exists("s-00") && !file_exists("session-files"));
    return 0;
}

static int test_session_marker_admission(void)
{
    for (unsigned persistent = 0; persistent < 2; persistent++) {
        Budget budget; budget_init(&budget, 2u * MIB);
        BrowserSession session;
        CHECK(browser_session_init(&session, &budget, 32768)
              && browser_session_site_storage_configure(&session, directory)
              && browser_session_storage_set(&session, game, true, "keep", "value", 5));
        if (persistent)
            CHECK(browser_session_site_storage_set_policy(
                      &session, game, BROWSER_SITE_STORAGE_STICK));
        char marker[256];
        snprintf(marker, sizeof(marker), "%s/session-files", directory);
        /* A real open failure, without changing permissions or host state. */
        CHECK(mkdir(marker, 0700) == 0);
        bool admitted = persistent ? browser_session_site_storage_set_policy(
            &session, game, BROWSER_SITE_STORAGE_ASK)
            : browser_session_site_storage_grant(&session, game, false);
        CHECK(!admitted && !file_exists("s-00"));
        BrowserSiteStorageInfo info;
        const char *read = NULL; size_t length = 0;
        CHECK(browser_session_site_storage_info_for(&session, game, &info)
              && info.tier == (persistent ? BROWSER_SITE_STORAGE_STICK_ALWAYS
                                         : BROWSER_SITE_STORAGE_MEMORY)
              && browser_session_storage_get(&session, game, true, "keep", &read, &length)
              && length == 5 && !memcmp(read, "value", 5));
        CHECK(rmdir(marker) == 0);
        CHECK(persistent ? browser_session_site_storage_set_policy(
            &session, game, BROWSER_SITE_STORAGE_ASK)
            : browser_session_site_storage_grant(&session, game, false));
        CHECK(file_exists("session-files") && file_exists("s-00"));
        browser_session_destroy(&session);
        CHECK(budget.current == 0 && !file_exists("session-files") && !file_exists("s-00"));
    }
    return 0;
}

int main(int argc, char **argv)
{
    snprintf(directory, sizeof(directory),
             "/tmp/tilefinch-site-storage-XXXXXX");
    if (mkdtemp(directory) == NULL) return 1;
    if (argc == 2) {
        int failed = !strcmp(argv[1], "forget-refusal") ? test_retirement_unlink_refusal(0)
            : !strcmp(argv[1], "old-recovery") ? test_previous_storage(0)
            : !strcmp(argv[1], "old-unavailable") ? test_previous_storage(1)
            : !strcmp(argv[1], "old-forget") ? test_previous_storage(2)
            : !strcmp(argv[1], "clear-site-refusal") ? test_retirement_unlink_refusal(1)
            : !strcmp(argv[1], "clear-local-refusal") ? test_retirement_unlink_refusal(2)
            : !strcmp(argv[1], "cleanup-marker") ? test_session_cleanup_retry_marker()
            : !strcmp(argv[1], "marker-admission") ? test_session_marker_admission()
            : !strcmp(argv[1], "opfs-commit-shared") ? test_opfs_commit_shared() : 1;
        rmdir(directory);
        return failed;
    }
    int failed = test_per_site_allowances()
        || test_storage_unavailable()
        || test_memory_storage_refusal_rollback()
        || test_background_growth()
        || test_offer_and_session_grant()
        || test_decline_and_policies()
        || test_always_survives_reboot()
        || test_previous_storage(0)
        || test_previous_storage(1)
        || test_previous_storage(2)
        || test_forget_and_clear()
        || test_retirement_unlink_refusal(0)
        || test_retirement_unlink_refusal(1)
        || test_retirement_unlink_refusal(2)
        || test_session_cleanup_retry_marker()
        || test_session_marker_admission()
        || test_clear_scrubs_stick_values()
        || test_unflushed_append_is_refused()
        || test_newer_and_foreign_logs_are_kept()
        || test_length_delimited_storage_keys()
        || test_session_key_does_not_keep_version_two()
        || test_opfs_writer_locks_are_shared_and_owned()
        || test_opfs_commit_shared()
        || test_torn_tail_and_compaction()
        || test_full_rewrite_compacts()
        || test_compaction_swap_is_crash_safe()
        || test_swap_recovery_checks_contents()
        || test_failed_removal_is_not_applied()
        || test_snapshot_skips_stick_sites()
        || test_captive_portal_is_ram_only()
        || test_boot_cleanup();
    rmdir(directory);
    if (failed) return 1;
    puts("session-site-storage-tests status=PASS");
    return 0;
}

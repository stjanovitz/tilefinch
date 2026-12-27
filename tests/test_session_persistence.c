#include "tilefinch/session_persistence.h"
#include "tilefinch/platform.h"
#include "../src/tilefinch_test_faults.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define CHECK(condition) do {                                                \
    if (!(condition)) {                                                      \
        fprintf(stderr, "PERSISTENCE CHECK failed at %s:%d: %s\n",         \
                __FILE__, __LINE__, #condition);                             \
        return 1;                                                            \
    }                                                                        \
} while (0)

static const char persistence_path[] =
    "/tmp/tilefinch-session-persistence-test.bin";
static const char refusal_path[] =
    "/tmp/tilefinch-session-persistence-refusal-test.bin";

static uint32_t test_hash_update(uint32_t hash, const void *data,
                                 size_t length)
{
    const unsigned char *bytes = data;
    for (size_t i = 0; i < length; i++)
        hash = (hash ^ bytes[i]) * UINT32_C(16777619);
    return hash;
}

static void test_put_u32(unsigned char output[4], uint32_t value)
{
    output[0] = (unsigned char) value;
    output[1] = (unsigned char) (value >> 8);
    output[2] = (unsigned char) (value >> 16);
    output[3] = (unsigned char) (value >> 24);
}

static bool forge_cached_etag_control(const char *path)
{
    static const unsigned char needle[] = "\"css-v1\"";
    FILE *file = fopen(path, "rb");
    if (file == NULL || fseek(file, 0, SEEK_END) != 0) {
        if (file != NULL) fclose(file);
        return false;
    }
    long signed_length = ftell(file);
    if (signed_length < 36 || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return false;
    }
    size_t length = (size_t) signed_length;
    unsigned char *bytes = malloc(length);
    if (bytes == NULL || fread(bytes, 1, length, file) != length
        || fclose(file) != 0) {
        free(bytes);
        return false;
    }
    size_t found = SIZE_MAX;
    for (size_t at = 36; at + sizeof(needle) - 1u <= length; at++) {
        if (memcmp(bytes + at, needle, sizeof(needle) - 1u) == 0) {
            found = at;
            break;
        }
    }
    if (found == SIZE_MAX) {
        free(bytes);
        return false;
    }
    bytes[found + 1u] = '\n';
    uint32_t hash = test_hash_update(
        UINT32_C(2166136261), bytes + 36, length - 36u);
    test_put_u32(bytes + 24, hash);
    file = fopen(path, "wb");
    bool ok = false;
    if (file != NULL) {
        ok = fwrite(bytes, 1, length, file) == length;
        if (fclose(file) != 0) ok = false;
    }
    free(bytes);
    return ok;
}

static bool write_truncated_blob_file(const char *path)
{
    static const unsigned char magic[8] = {
        'T', 'F', 'S', 'E', 'S', 'S', 1, 0
    };
    static const char url[] = "https://truncated.test/body";
    unsigned char bytes[36u + 8u + 4u + sizeof(url) - 1u + 4u] = {0};
    memcpy(bytes, magic, sizeof(magic));
    test_put_u32(bytes + 8, 1);
    test_put_u32(bytes + 12, 36);
    test_put_u32(bytes + 16, BROWSER_SESSION_PERSIST_CACHE);
    test_put_u32(bytes + 20, sizeof(bytes) - 36u);
    test_put_u32(bytes + 28, 1);
    size_t at = 36;
    test_put_u32(bytes + at, 1);
    at += 4;
    test_put_u32(bytes + at, sizeof(bytes) - 44u);
    at += 4;
    test_put_u32(bytes + at, sizeof(url) - 1u);
    at += 4;
    memcpy(bytes + at, url, sizeof(url) - 1u);
    at += sizeof(url) - 1u;
    test_put_u32(bytes + at, 4u * 1024u * 1024u);
    uint32_t hash = test_hash_update(
        UINT32_C(2166136261), bytes + 36, sizeof(bytes) - 36u);
    test_put_u32(bytes + 24, hash);
    FILE *file = fopen(path, "wb");
    bool ok = file != NULL
        && fwrite(bytes, 1, sizeof(bytes), file) == sizeof(bytes);
    if (file != NULL && fclose(file) != 0) ok = false;
    return ok;
}

static bool flip_file_byte(const char *path, size_t offset)
{
    FILE *file = fopen(path, "r+b");
    if (file == NULL || fseek(file, (long) offset, SEEK_SET) != 0) {
        if (file != NULL) fclose(file);
        return false;
    }
    int byte = fgetc(file);
    bool ok = byte != EOF && fseek(file, -1, SEEK_CUR) == 0
        && fputc(byte ^ 0x80, file) != EOF;
    if (fclose(file) != 0) ok = false;
    return ok;
}

static bool file_contains(const char *path, const char *needle)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL || fseek(file, 0, SEEK_END) != 0) {
        if (file != NULL) fclose(file);
        return false;
    }
    long signed_length = ftell(file);
    if (signed_length < 0 || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return false;
    }
    size_t length = (size_t) signed_length;
    unsigned char *bytes = malloc(length == 0 ? 1u : length);
    bool found = false;
    if (bytes != NULL && fread(bytes, 1, length, file) == length) {
        size_t needle_length = strlen(needle);
        for (size_t at = 0; at + needle_length <= length; at++) {
            if (memcmp(bytes + at, needle, needle_length) == 0) {
                found = true;
                break;
            }
        }
    }
    free(bytes);
    fclose(file);
    return found;
}

static bool write_text(const char *path, const char *text)
{
    FILE *file = fopen(path, "wb");
    if (file == NULL) return false;
    bool ok = fputs(text, file) >= 0;
    return fclose(file) == 0 && ok;
}

static bool exists(const char *path)
{
    FILE *file = fopen(path, "rb");
    if (file != NULL) fclose(file);
    return file != NULL;
}

/* The shared FAT publication helper, with rename refusing to replace an
   existing file as the PSP's does. With a backup, every step leaves a
   complete generation; without one, the destination is replaced. */
static int test_replace_file_on_fat(void)
{
    char path[256], temporary[256], backup[256];
    snprintf(path, sizeof(path), "%s.replace", persistence_path);
    snprintf(temporary, sizeof(temporary), "%s.replace.tmp", persistence_path);
    snprintf(backup, sizeof(backup), "%s.replace.bak", persistence_path);
    (void) remove(path);
    (void) remove(backup);
    TilefinchTestFaults *faults = tilefinch_test_faults();
    faults->replace_file_no_replace = true;
    /* First generation: nothing to rotate. */
    CHECK(write_text(temporary, "one")
          && tilefinch_platform_replace_file(temporary, path, backup)
          && file_contains(path, "one") && !exists(temporary)
          && !exists(backup));
    CHECK(write_text(temporary, "two")
          && tilefinch_platform_replace_file(temporary, path, backup)
          && file_contains(path, "two") && file_contains(backup, "one"));
    /* FAT refuses to replace the older backup: only it is removed. */
    CHECK(write_text(temporary, "three")
          && tilefinch_platform_replace_file(temporary, path, backup)
          && file_contains(path, "three") && file_contains(backup, "two"));
    CHECK(!tilefinch_platform_replace_file_no_copy(temporary, path)
          && file_contains(path, "three"));
    CHECK(!tilefinch_platform_replace_file(path, path, backup)
          && file_contains(path, "three") && file_contains(backup, "two"));
    /* No staged generation: neither the live file nor its verified backup
       is expendable. This applies to FAT and to replacing rename. */
    for (unsigned fat = 0; fat <= 1; fat++) {
        faults->replace_file_no_replace = fat != 0;
        CHECK(!tilefinch_platform_replace_file(temporary, path, backup)
              && file_contains(path, "three") && file_contains(backup, "two"));
    }
    for (unsigned keep = 0; keep <= 1; keep++) {
        faults->replace_file_rename_io_error = true;
        CHECK(write_text(temporary, "staged")
              && !tilefinch_platform_replace_file(temporary, path, keep ? backup : NULL)
              && file_contains(path, "three") && file_contains(backup, "two")
              && file_contains(temporary, "staged"));
    }
    FILE *incomplete = fopen(temporary, "wb");
    CHECK(incomplete != NULL && fputs("prefix", incomplete) >= 0);
    CHECK(!tilefinch_platform_finish_file(incomplete, false, temporary, path, backup)
          && !exists(temporary) && file_contains(path, "three") && file_contains(backup, "two"));
    CHECK(write_text(temporary, "partial"));
    FILE *failed = fopen(temporary, "rb");
    CHECK(failed != NULL && fputc('!', failed) == EOF && ferror(failed));
    CHECK(!tilefinch_platform_finish_file(failed, true, temporary, path, backup)
          && !exists(temporary) && file_contains(path, "three") && file_contains(backup, "two"));
    /* A failed install moves the previous file back. */
    faults->replace_file_fail_install = true;
    CHECK(write_text(temporary, "four")
          && !tilefinch_platform_replace_file(temporary, path, backup)
          && !faults->replace_file_fail_install
          && file_contains(path, "three") && file_contains(temporary, "four"));
    /* A power loss after the rotation leaves the backup and the rewrite. */
    faults->replace_file_crash_after_backup = true;
    CHECK(!tilefinch_platform_replace_file(temporary, path, backup)
          && !exists(path) && file_contains(backup, "three")
          && file_contains(temporary, "four"));
    CHECK(tilefinch_platform_replace_file(temporary, path, backup)
          && file_contains(path, "four"));
    /* Without a backup the destination is replaced in place. */
    CHECK(write_text(temporary, "five")
          && tilefinch_platform_replace_file(temporary, path, NULL)
          && file_contains(path, "five") && !exists(temporary)
          && file_contains(backup, "three"));
    /* A missing temporary file fails without touching anything. */
    CHECK(!tilefinch_platform_replace_file(temporary, path, NULL)
          && file_contains(path, "five"));
    /* IS-12: a failed second rename puts the destination back, so one
       complete generation remains however the caller treats TEMPORARY. */
    char aside[288];
    snprintf(aside, sizeof(aside), "%s.old", path);
    faults->replace_file_fail_install = true;
    CHECK(write_text(temporary, "five-b")
          && !tilefinch_platform_replace_file(temporary, path, NULL)
          && !faults->replace_file_fail_install
          && file_contains(path, "five") && file_contains(temporary, "five-b")
          && !exists(aside));
    CHECK(remove(temporary) == 0 && file_contains(path, "five"));
    /* A leftover aside copy from a power cut is cleared by the next one. */
    CHECK(write_text(aside, "stale") && write_text(temporary, "five-c")
          && tilefinch_platform_replace_file(temporary, path, NULL)
          && file_contains(path, "five-c") && !exists(aside));
    faults->replace_file_no_replace = false;
    CHECK(write_text(temporary, "six")
          && tilefinch_platform_replace_file(temporary, path, NULL)
          && file_contains(path, "six"));
    (void) remove(path);
    (void) remove(backup);
    return 0;
}

static BrowserCacheEntry *find_cache(BrowserSession *session,
                                     const char *url)
{
    for (size_t i = 0; i < BROWSER_CACHE_ENTRIES; i++) {
        BrowserCacheEntry *entry = &session->cache[i];
        if (entry->data != NULL && strcmp(entry->url, url) == 0)
            return entry;
    }
    return NULL;
}

static BrowserSessionPersistenceStatus pump_load(
    BrowserSessionPersistenceLoad *load, size_t bytes_per_pump,
    size_t *pump_count)
{
    BrowserSessionPersistenceStatus status =
        BROWSER_SESSION_PERSISTENCE_INVALID_ARGUMENT;
    BrowserSessionPersistenceLoadProgress progress =
        BROWSER_SESSION_PERSISTENCE_LOAD_PENDING;
    size_t pumps = 0;
    while (progress == BROWSER_SESSION_PERSISTENCE_LOAD_PENDING
           && pumps++ < 100000u) {
        progress = browser_session_persistence_load_pump(
            load, bytes_per_pump, &status);
    }
    if (pump_count != NULL) *pump_count = pumps;
    return progress == BROWSER_SESSION_PERSISTENCE_LOAD_COMPLETE
        ? BROWSER_SESSION_PERSISTENCE_OK : status;
}

static bool populate(BrowserSession *session)
{
    static const unsigned char css[] = "body{color:#123}";
    static const unsigned char image[] = {0x89, 'P', 'N', 'G'};
    const char *css_url = "https://static.test/site.css";
    const char *image_url = "https://static.test/icon.png";
    const unsigned char *ignored = NULL;
    size_t ignored_length = 0;
    return browser_session_cache_put_http(
               session, css_url, css, sizeof(css) - 1u,
               "\"css-v1\"", "Mon, 27 Jul 2026 00:00:00 GMT",
               "text/css", "max-age=3600", "Accept-Encoding",
               UINT64_C(9000000000000))
        && browser_session_cache_set_response_provenance(
               session, css_url, "https://cdn.test/site.css",
               "strict-origin")
        && browser_session_cache_put_http(
               session, image_url, image, sizeof(image),
               "\"image-v1\"", NULL, "image/png", "immutable", NULL,
               UINT64_C(9000000000000))
        /* Make CSS newer than the image so lowering the cap has a stable
           observable LRU victim after persistence. */
        && browser_session_cache_get(
               session, css_url, &ignored, &ignored_length)
        && ignored_length == sizeof(css) - 1u
        && browser_session_cookie_set_http(
               session, "https://www.wikipedia.org/",
               "durable=yes; Path=/; Secure; HttpOnly; Max-Age=3600")
        && browser_session_cookie_set_http(
               session, "https://www.wikipedia.org/",
               "session_only=no; Path=/; Secure")
        && browser_session_storage_set(
               session, "https://www.wikipedia.org/", true,
               "theme", "dark", 4)
        && browser_session_storage_set(
               session, "https://www.wikipedia.org/", false,
               "tab", "source-only", 11)
        && browser_session_opfs_create(
               session, "https://www.wikipedia.org/", "/private",
               BROWSER_OPFS_DIRECTORY) == BROWSER_OPFS_OK
        && browser_session_opfs_create(
               session, "https://www.wikipedia.org/", "/private/state",
               BROWSER_OPFS_FILE) == BROWSER_OPFS_OK
        && browser_session_opfs_write(
               session, "https://www.wikipedia.org/", "/private/state",
               (const unsigned char *) "opfs-secret", 11)
               == BROWSER_OPFS_OK;
}

static int test_round_trip_and_clear(void)
{
    Budget budget;
    budget_init(&budget, 16u * 1024u * 1024u);
    BrowserSession source, target;
    CHECK(browser_session_init(&source, &budget, 4u * 1024u * 1024u)
          && browser_session_init(&target, &budget, 4u * 1024u * 1024u)
          && populate(&source));
    static const unsigned char protected_css[] = "body{color:secret}";
    unsigned char *protected_copy = budget_malloc(
        &budget, sizeof(protected_css) - 1u);
    CHECK(protected_copy != NULL);
    memcpy(protected_copy, protected_css, sizeof(protected_css) - 1u);
    BrowserSharedBody *protected_body = browser_shared_body_take(
        &budget, protected_copy, sizeof(protected_css) - 1u);
    TilefinchRequestContext protected_context = {
        .target_url = "https://cdn.test/private.css",
        .initiator_url = "https://page-a.test/article",
        .top_level_url = "https://page-a.test/article",
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_STYLE
    };
    TilefinchResourceGrant protected_grant = {
        .destination = TILEFINCH_DESTINATION_STYLE,
        .mode = TILEFINCH_REQUEST_MODE_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .corp = TILEFINCH_CORP_CROSS_ORIGIN,
        .cors_validated = true
    };
    CHECK(protected_body != NULL
          && browser_session_cache_put_http_shared_resource(
                 &source, protected_context.target_url, protected_body,
                 NULL, NULL, "text/css", "max-age=3600", NULL, 1,
                 &protected_context, &protected_grant));
    browser_shared_body_release(protected_body);
    CHECK(browser_session_storage_set(
              &target, "https://old.test/", true, "old", "gone", 4)
          && browser_session_storage_set(
              &target, "https://www.wikipedia.org/", false,
              "tab", "target-session", 14));

    BrowserSessionPersistenceLimits limits;
    browser_session_persistence_limits_default(&limits);
    CHECK(browser_session_persistence_save(
              &source, persistence_path, BROWSER_SESSION_PERSIST_ALL,
              &limits) == BROWSER_SESSION_PERSISTENCE_OK);

    /* A one-byte pump exercises every scalar/field continuation. Nothing is
       visible in the target until the final checksum commits the staging
       session. */
    BrowserSession incremental;
    CHECK(browser_session_init(
              &incremental, &budget, 4u * 1024u * 1024u)
          && browser_session_cache_put(
              &incremental, "https://sentinel.test/old",
              (const unsigned char *) "old", 3));
    BrowserSessionPersistenceLoad *incremental_load =
        browser_session_persistence_load_begin(
            &incremental, persistence_path, BROWSER_SESSION_PERSIST_ALL,
            &limits);
    BrowserSessionPersistenceStatus incremental_status =
        BROWSER_SESSION_PERSISTENCE_INVALID_ARGUMENT;
    CHECK(incremental_load != NULL
          && browser_session_persistence_load_pump(
                 incremental_load, 1, &incremental_status)
                 == BROWSER_SESSION_PERSISTENCE_LOAD_PENDING
          && find_cache(
                 &incremental, "https://sentinel.test/old") != NULL);
    size_t incremental_pumps = 0;
    CHECK(pump_load(incremental_load, 1, &incremental_pumps)
              == BROWSER_SESSION_PERSISTENCE_OK
          && incremental_pumps > 32
          && find_cache(
                 &incremental, "https://sentinel.test/old") == NULL
          && find_cache(
                 &incremental, "https://static.test/site.css") != NULL
          && browser_session_storage_get(
                 &incremental, "https://www.wikipedia.org/", true,
                 "theme", NULL, NULL));
    browser_session_persistence_load_destroy(incremental_load);
    browser_session_destroy(&incremental);

    BrowserOpfsView opfs_view = {0};
    CHECK(!file_contains(persistence_path, "durable=yes")
          && !file_contains(persistence_path, "session_only=no")
          && !file_contains(persistence_path, "source-only")
          && !file_contains(persistence_path, "opfs-secret")
          && browser_session_persistence_load(
              &target, persistence_path, BROWSER_SESSION_PERSIST_CACHE,
              &limits) == BROWSER_SESSION_PERSISTENCE_OK
          && browser_session_storage_get(
              &target, "https://old.test/", true, "old", NULL, NULL)
          && browser_session_persistence_load(
              &target, persistence_path,
              BROWSER_SESSION_PERSIST_LOCAL_STORAGE,
              &limits) == BROWSER_SESSION_PERSISTENCE_OK
          && browser_session_opfs_stat(
                 &target, "https://www.wikipedia.org/", "/private/state",
                 &opfs_view) == BROWSER_OPFS_NOT_FOUND);

    BrowserCacheEntry *css = find_cache(
        &target, "https://static.test/site.css");
    BrowserCacheEntry *image = find_cache(
        &target, "https://static.test/icon.png");
    CHECK(css != NULL && image != NULL
          && css->length == sizeof("body{color:#123}") - 1u
          && strcmp(css->etag, "\"css-v1\"") == 0
          && strcmp(css->content_type, "text/css") == 0
          && css->response_url_known
          && css->response_referrer_policy_known
          && strcmp(browser_cache_entry_response_url(css),
                    "https://cdn.test/site.css") == 0
          && strcmp(css->response_referrer_policy, "strict-origin") == 0);
    const BrowserCacheEntry *protected_match = NULL;
    CHECK(browser_session_cache_lookup(
              &target, protected_context.target_url) == NULL
          && browser_session_cache_match_resource(
                 &target, protected_context.target_url,
                 &protected_context, 1, &protected_match)
                 == BROWSER_CACHE_MISS
          && protected_match == NULL);
    const BrowserCacheEntry *matched = NULL;
    /* The saved monotonic deadline was very high. It must not turn into a
       falsely fresh response after this process/reboot boundary. */
    CHECK(browser_session_cache_match_http(
              &target, "https://static.test/site.css", 1, &matched)
              == BROWSER_CACHE_STALE
          && matched == css);

    const char *value = NULL;
    size_t value_length = 0;
    char cookies[256];
    CHECK(browser_session_storage_get(
              &target, "https://www.wikipedia.org/", true,
              "theme", &value, &value_length)
          && value_length == 4 && memcmp(value, "dark", 4) == 0
          && !browser_session_storage_get(
              &target, "https://old.test/", true, "old", NULL, NULL)
          && browser_session_storage_get(
              &target, "https://www.wikipedia.org/", false,
              "tab", &value, &value_length)
          && value_length == 14
          && memcmp(value, "target-session", 14) == 0
          && browser_session_cookie_header(
              &target, "https://www.wikipedia.org/", cookies,
              sizeof(cookies))
          && cookies[0] == '\0');

    size_t css_length = css->length;
    CHECK(browser_session_cache_set_maximum_bytes(&target, css_length)
          && find_cache(&target, "https://static.test/site.css") != NULL
          && find_cache(&target, "https://static.test/icon.png") == NULL
          && !browser_session_cache_set_maximum_bytes(&target, 0)
          && !browser_session_cache_set_maximum_bytes(
                 &target, budget.limit + 1u));
    CHECK(browser_session_cookie_set_http(
        &target, "https://www.wikipedia.org/",
        "clear-me=yes; Path=/; Secure"));
    CHECK(browser_session_persistence_clear(
              &target, BROWSER_SESSION_PERSIST_ALL)
              == BROWSER_SESSION_PERSISTENCE_OK);
    browser_session_cookie_clear(&target);
    CHECK(target.cache_bytes == 0 && target.cookie_bytes == 0
          && browser_session_storage_length(
                 &target, "https://www.wikipedia.org/", true) == 0
          && browser_session_storage_length(
                 &target, "https://www.wikipedia.org/", false) == 1);
    CHECK(browser_session_persistence_remove(persistence_path)
              == BROWSER_SESSION_PERSISTENCE_OK
          && browser_session_persistence_load(
              &target, persistence_path,
              BROWSER_SESSION_PERSIST_LOCAL_STORAGE, &limits)
                 == BROWSER_SESSION_PERSISTENCE_NOT_FOUND);

    browser_session_destroy(&target);
    browser_session_destroy(&source);
    CHECK(browser_session_persistence_remove(persistence_path)
              == BROWSER_SESSION_PERSISTENCE_OK
          && budget.current == 0 && budget.external_reserved == 0);
    return 0;
}

static int test_transaction_limits_and_backup(void)
{
    Budget budget;
    budget_init(&budget, 16u * 1024u * 1024u);
    BrowserSession source, target;
    CHECK(browser_session_init(&source, &budget, 4u * 1024u * 1024u)
          && browser_session_init(&target, &budget, 4u * 1024u * 1024u)
          && populate(&source)
          && browser_session_cache_put(
              &target, "https://sentinel.test/keep",
              (const unsigned char *) "keep", 4)
          && browser_session_storage_set(
              &target, "https://sentinel.test/", true,
              "keep", "yes", 3));
    BrowserSessionPersistenceLimits limits;
    browser_session_persistence_limits_default(&limits);
    CHECK(browser_session_persistence_save(
              &source, persistence_path, BROWSER_SESSION_PERSIST_ALL,
              &limits) == BROWSER_SESSION_PERSISTENCE_OK);

    /* The checksum protects accidental damage, not a deliberately edited
       Memory Stick file. Restored validators must still be safe to copy into
       conditional HTTP request headers, and rejection is transactional. */
    CHECK(forge_cached_etag_control(persistence_path)
          && browser_session_persistence_load(
              &target, persistence_path, BROWSER_SESSION_PERSIST_ALL,
              &limits) == BROWSER_SESSION_PERSISTENCE_CORRUPT
          && find_cache(&target, "https://sentinel.test/keep") != NULL
          && browser_session_storage_get(
              &target, "https://sentinel.test/", true,
              "keep", NULL, NULL)
          && browser_session_persistence_save(
              &source, persistence_path, BROWSER_SESSION_PERSIST_ALL,
              &limits) == BROWSER_SESSION_PERSISTENCE_OK);

    FILE *file = fopen(persistence_path, "r+b");
    CHECK(file != NULL && fseek(file, 41, SEEK_SET) == 0);
    int byte = fgetc(file);
    CHECK(byte != EOF && fseek(file, -1, SEEK_CUR) == 0
          && fputc(byte ^ 0x40, file) != EOF && fclose(file) == 0);
    CHECK(browser_session_persistence_load(
              &target, persistence_path, BROWSER_SESSION_PERSIST_ALL,
              &limits) == BROWSER_SESSION_PERSISTENCE_CORRUPT
          && find_cache(&target, "https://sentinel.test/keep") != NULL
          && browser_session_storage_get(
              &target, "https://sentinel.test/", true,
              "keep", NULL, NULL));

    file = fopen(persistence_path, "wb");
    CHECK(file != NULL && fwrite("TFSESS", 1, 6, file) == 6
          && fclose(file) == 0
          && browser_session_persistence_load(
              &target, persistence_path, BROWSER_SESSION_PERSIST_ALL,
              &limits) == BROWSER_SESSION_PERSISTENCE_CORRUPT
          && find_cache(&target, "https://sentinel.test/keep") != NULL
          && browser_session_storage_get(
              &target, "https://sentinel.test/", true,
              "keep", NULL, NULL));

    /* Restore a valid primary, then force the first allocation in load to
       fail. The existing state remains intact. */
    CHECK(browser_session_persistence_save(
              &source, persistence_path, BROWSER_SESSION_PERSIST_ALL,
              &limits) == BROWSER_SESSION_PERSISTENCE_OK);
    /* The synthetic primary preceding that save was corrupt. A second normal
       save rotates the now-valid primary into the retained backup. */
    CHECK(browser_session_persistence_save(
              &source, persistence_path, BROWSER_SESSION_PERSIST_ALL,
              &limits) == BROWSER_SESSION_PERSISTENCE_OK);
    budget_inject_failure_after(&budget, 0);
    CHECK(browser_session_persistence_load(
              &target, persistence_path, BROWSER_SESSION_PERSIST_ALL,
              &limits) == BROWSER_SESSION_PERSISTENCE_OUT_OF_MEMORY);
    budget_clear_failure_injection(&budget);
    CHECK(find_cache(&target, "https://sentinel.test/keep") != NULL);

    BrowserSessionPersistenceLimits small = limits;
    small.maximum_cache_entries = 1;
    CHECK(browser_session_persistence_save(
              &source, persistence_path, BROWSER_SESSION_PERSIST_CACHE,
              &small) == BROWSER_SESSION_PERSISTENCE_OK);
    BrowserSession one_entry;
    CHECK(browser_session_init(
              &one_entry, &budget, 4u * 1024u * 1024u)
          && browser_session_persistence_load(
              &one_entry, persistence_path,
              BROWSER_SESSION_PERSIST_CACHE, &small)
                 == BROWSER_SESSION_PERSISTENCE_OK
          && find_cache(
                 &one_entry, "https://static.test/site.css") != NULL
          && find_cache(
                 &one_entry, "https://static.test/icon.png") == NULL);
    browser_session_destroy(&one_entry);

    /* Every replacement retains the preceding complete generation at .bak.
       A torn/corrupt primary therefore recovers without trusting partial data. */
    char backup[sizeof(persistence_path) + 4u];
    snprintf(backup, sizeof(backup), "%s.bak", persistence_path);
    file = fopen(backup, "rb");
    CHECK(file != NULL && fclose(file) == 0);
    file = fopen(persistence_path, "wb");
    CHECK(file != NULL && fwrite("bad", 1, 3, file) == 3
          && fclose(file) == 0);
    BrowserSession recovered;
    CHECK(browser_session_init(
              &recovered, &budget, 4u * 1024u * 1024u)
          && browser_session_persistence_load(
              &recovered, persistence_path,
              BROWSER_SESSION_PERSIST_CACHE, &limits)
                 == BROWSER_SESSION_PERSISTENCE_OK
          && find_cache(
                 &recovered, "https://static.test/site.css") != NULL);

    file = fopen(persistence_path, "wb");
    CHECK(file != NULL && fwrite("bad", 1, 3, file) == 3
          && fclose(file) == 0);
    BrowserSession recovered_incremental;
    CHECK(browser_session_init(
              &recovered_incremental, &budget, 4u * 1024u * 1024u));
    BrowserSessionPersistenceLoad *recovery_load =
        browser_session_persistence_load_begin(
            &recovered_incremental, persistence_path,
            BROWSER_SESSION_PERSIST_CACHE, &limits);
    CHECK(recovery_load != NULL
          && pump_load(recovery_load, 3, NULL)
                 == BROWSER_SESSION_PERSISTENCE_OK
          && find_cache(
                 &recovered_incremental,
                 "https://static.test/site.css") != NULL);
    browser_session_persistence_load_destroy(recovery_load);
    browser_session_destroy(&recovered_incremental);

    browser_session_destroy(&recovered);
    browser_session_destroy(&target);
    browser_session_destroy(&source);
    CHECK(browser_session_persistence_remove(persistence_path)
              == BROWSER_SESSION_PERSISTENCE_OK
          && budget.current == 0 && budget.external_reserved == 0);
    return 0;
}

static int test_smaller_live_cache_and_truncated_input(void)
{
    Budget budget;
    budget_init(&budget, 8u * 1024u * 1024u);
    BrowserSession source, target;
    CHECK(browser_session_init(
              &source, &budget, 1024u * 1024u)
          && browser_session_init(
              &target, &budget, 256u * 1024u));
    const size_t body_bytes = 160u * 1024u;
    unsigned char *body = malloc(body_bytes);
    CHECK(body != NULL);
    memset(body, 0x5a, body_bytes);
    CHECK(browser_session_cache_put(
              &source, "https://cache.test/oldest", body, body_bytes)
          && browser_session_cache_put(
              &source, "https://cache.test/newer", body, body_bytes));
    const unsigned char *ignored = NULL;
    size_t ignored_length = 0;
    /* Make the first URL newest; serialized order must not be slot order. */
    CHECK(browser_session_cache_get(
        &source, "https://cache.test/oldest", &ignored, &ignored_length));
    free(body);
    BrowserSessionPersistenceLimits limits;
    browser_session_persistence_limits_default(&limits);
    limits.maximum_cache_bytes = 1024u * 1024u;
    CHECK(browser_session_persistence_save(
              &source, persistence_path, BROWSER_SESSION_PERSIST_CACHE,
              &limits) == BROWSER_SESSION_PERSISTENCE_OK
          && browser_session_persistence_load(
              &target, persistence_path, BROWSER_SESSION_PERSIST_CACHE,
              &limits) == BROWSER_SESSION_PERSISTENCE_OK
          && target.cache_bytes <= target.maximum_cache_bytes
          && find_cache(&target, "https://cache.test/oldest") != NULL
          && find_cache(&target, "https://cache.test/newer") == NULL);
    const BrowserCacheEntry *matched = NULL;
    CHECK(browser_session_cache_match_http(
              &target, "https://cache.test/oldest", UINT64_MAX, &matched)
              == BROWSER_CACHE_STALE
          && matched != NULL);
    browser_session_destroy(&target);
    browser_session_destroy(&source);
    CHECK(browser_session_persistence_remove(persistence_path)
              == BROWSER_SESSION_PERSISTENCE_OK
          && budget.current == 0 && budget.external_reserved == 0);

    /*
     * A larger live LRU need not fit its independent disk ceiling. Snapshot
     * selection retains the newest bodies that fit, then a still-smaller live
     * restore retains the hottest tail of that selected set.
     */
    Budget tier_budget;
    budget_init(&tier_budget, 8u * 1024u * 1024u);
    BrowserSession tier_source, disk_restore, small_restore;
    CHECK(browser_session_init(
              &tier_source, &tier_budget, 4u * 1024u * 1024u)
          && browser_session_init(
              &disk_restore, &tier_budget, 4u * 1024u * 1024u)
          && browser_session_init(
              &small_restore, &tier_budget, 512u * 1024u));
    const size_t tier_body_bytes = 400u * 1024u;
    unsigned char *tier_body = malloc(tier_body_bytes);
    CHECK(tier_body != NULL);
    memset(tier_body, 0x3c, tier_body_bytes);
    CHECK(browser_session_cache_put(
              &tier_source, "https://tier.test/oldest",
              tier_body, tier_body_bytes)
          && browser_session_cache_put(
              &tier_source, "https://tier.test/middle",
              tier_body, tier_body_bytes)
          && browser_session_cache_put(
              &tier_source, "https://tier.test/newest",
              tier_body, tier_body_bytes));
    free(tier_body);
    BrowserSessionPersistenceLimits disk_limit;
    browser_session_persistence_limits_default(&disk_limit);
    disk_limit.maximum_cache_bytes = 1024u * 1024u;
    CHECK(browser_session_persistence_save(
              &tier_source, persistence_path,
              BROWSER_SESSION_PERSIST_CACHE, &disk_limit)
                 == BROWSER_SESSION_PERSISTENCE_OK
          && browser_session_persistence_load(
              &disk_restore, persistence_path,
              BROWSER_SESSION_PERSIST_CACHE, &disk_limit)
                 == BROWSER_SESSION_PERSISTENCE_OK
          && find_cache(
                 &disk_restore, "https://tier.test/oldest") == NULL
          && find_cache(
                 &disk_restore, "https://tier.test/middle") != NULL
          && find_cache(
                 &disk_restore, "https://tier.test/newest") != NULL
          && browser_session_persistence_load(
              &small_restore, persistence_path,
              BROWSER_SESSION_PERSIST_CACHE, &disk_limit)
                 == BROWSER_SESSION_PERSISTENCE_OK
          && find_cache(
                 &small_restore, "https://tier.test/middle") == NULL
          && find_cache(
                 &small_restore, "https://tier.test/newest") != NULL);
    browser_session_destroy(&small_restore);
    browser_session_destroy(&disk_restore);
    browser_session_destroy(&tier_source);
    CHECK(browser_session_persistence_remove(persistence_path)
              == BROWSER_SESSION_PERSISTENCE_OK
          && tier_budget.current == 0
          && tier_budget.external_reserved == 0);

    /*
     * A declared body larger than the remaining file is corruption before it
     * is an allocation request. A 2 MiB Budget could not satisfy the forged
     * 4 MiB length, so OUT_OF_MEMORY here would expose the old ordering bug.
     */
    Budget small_budget;
    budget_init(&small_budget, 2u * 1024u * 1024u);
    BrowserSession sentinel;
    CHECK(browser_session_init(
              &sentinel, &small_budget, 256u * 1024u)
          && browser_session_cache_put(
              &sentinel, "https://sentinel.test/keep",
              (const unsigned char *) "ok", 2)
          && write_truncated_blob_file(persistence_path)
          && browser_session_persistence_load(
              &sentinel, persistence_path, BROWSER_SESSION_PERSIST_CACHE,
              NULL) == BROWSER_SESSION_PERSISTENCE_CORRUPT
          && find_cache(
              &sentinel, "https://sentinel.test/keep") != NULL);
    browser_session_destroy(&sentinel);
    CHECK(browser_session_persistence_remove(persistence_path)
              == BROWSER_SESSION_PERSISTENCE_OK
          && small_budget.current == 0
          && small_budget.external_reserved == 0);
    return 0;
}

static int test_oversized_live_body_streams_without_allocation(void)
{
    static const char large_url[] = "https://skip.test/large";
    static const char small_url[] = "https://skip.test/small";
    const size_t large_body_bytes = 768u * 1024u;

    Budget source_budget;
    budget_init(&source_budget, 4u * 1024u * 1024u);
    BrowserSession source;
    CHECK(browser_session_init(
              &source, &source_budget, 2u * 1024u * 1024u));
    unsigned char *large_body = malloc(large_body_bytes);
    CHECK(large_body != NULL);
    memset(large_body, 0xa7, large_body_bytes);
    CHECK(browser_session_cache_put(
              &source, large_url, large_body, large_body_bytes)
          && browser_session_cache_put(
              &source, small_url,
              (const unsigned char *) "small", 5));
    free(large_body);

    BrowserSessionPersistenceLimits limits;
    browser_session_persistence_limits_default(&limits);
    limits.maximum_cache_bytes = 1024u * 1024u;
    CHECK(browser_session_persistence_remove(persistence_path)
              == BROWSER_SESSION_PERSISTENCE_OK
          && browser_session_persistence_save(
              &source, persistence_path, BROWSER_SESSION_PERSIST_CACHE,
              &limits) == BROWSER_SESSION_PERSISTENCE_OK);
    browser_session_destroy(&source);
    CHECK(source_budget.current == 0
          && source_budget.external_reserved == 0);

    /*
     * Leave room for the transactional BrowserSession and a modest amount of
     * metadata, but not for the 768 KiB body. A loader that allocates the
     * disk-sized body before applying the 256 KiB live cap fails this gate.
     */
    Budget target_budget;
    budget_init(&target_budget, 4u * 1024u * 1024u);
    BrowserSession target;
    CHECK(browser_session_init(
              &target, &target_budget, 256u * 1024u));
    size_t baseline = target_budget.current;
    size_t load_allowance = sizeof(BrowserSession)
        + target.accounting_bytes + 128u * 1024u;
    CHECK(load_allowance <= target_budget.limit - baseline);
    target_budget.limit = baseline + load_allowance;
    target_budget.peak = baseline;
    CHECK(browser_session_persistence_load(
              &target, persistence_path, BROWSER_SESSION_PERSIST_CACHE,
              &limits) == BROWSER_SESSION_PERSISTENCE_OK
          && target_budget.failure_count == 0
          && target_budget.peak <= baseline + load_allowance
          && find_cache(&target, large_url) == NULL
          && find_cache(&target, small_url) != NULL);

    /*
     * Skipping is still a real read: damage inside the discarded body must
     * alter the whole-file hash and leave the already-live session untouched.
     * The large entry is serialized first because it was inserted first.
     */
    size_t large_body_offset = 36u + 8u + 4u
        + strlen(large_url) + 4u;
    CHECK(flip_file_byte(persistence_path, large_body_offset)
          && browser_session_persistence_load(
              &target, persistence_path, BROWSER_SESSION_PERSIST_CACHE,
              &limits) == BROWSER_SESSION_PERSISTENCE_CORRUPT
          && find_cache(&target, large_url) == NULL
          && find_cache(&target, small_url) != NULL);

    browser_session_destroy(&target);
    CHECK(browser_session_persistence_remove(persistence_path)
              == BROWSER_SESSION_PERSISTENCE_OK
          && target_budget.current == 0
          && target_budget.external_reserved == 0);
    return 0;
}

/* Earlier versions kept some characters of an address as they were written.
   Such a record is passed over; the rest of the file still loads. */
static int test_earlier_spelling_is_passed_over(void)
{
    static const char plain[] = "https://names.test/a?q=-x-";
    static const char other[] = "https://names.test/b";
    static const char earlier[] = "https://names.test/a?q='x'";
    Budget budget;
    budget_init(&budget, 4u * 1024u * 1024u);
    BrowserSession source, target;
    CHECK(browser_session_init(&source, &budget, 256u * 1024u)
          && browser_session_init(&target, &budget, 256u * 1024u)
          && browser_session_cache_put(&source, plain,
                                       (const unsigned char *) "one", 3)
          && browser_session_cache_put(&source, other,
                                       (const unsigned char *) "two", 3));
    BrowserCacheEntry *entry = find_cache(&source, plain);
    CHECK(entry != NULL);
    memcpy(entry->url, earlier, sizeof(earlier));
    BrowserSessionPersistenceLimits limits;
    browser_session_persistence_limits_default(&limits);
    CHECK(browser_session_persistence_save(
              &source, persistence_path, BROWSER_SESSION_PERSIST_CACHE,
              &limits) == BROWSER_SESSION_PERSISTENCE_OK
          && browser_session_persistence_load(
              &target, persistence_path, BROWSER_SESSION_PERSIST_CACHE,
              &limits) == BROWSER_SESSION_PERSISTENCE_OK
          && find_cache(&target, earlier) == NULL
          && find_cache(&target, other) != NULL);
    browser_session_destroy(&source);
    browser_session_destroy(&target);
    CHECK(browser_session_persistence_remove(persistence_path)
              == BROWSER_SESSION_PERSISTENCE_OK
          && budget.current == 0 && budget.external_reserved == 0);
    return 0;
}

static int test_storage_load_budget_refusal_preserves_target(void)
{
    static const char origin[] = "https://storage.test/";
    Budget source_budget;
    budget_init(&source_budget, 2u * 1024u * 1024u);
    BrowserSession source;
    CHECK(browser_session_init(&source, &source_budget, 64u * 1024u)
        && browser_session_storage_set(
            &source, origin, true, "theme", "new", 3u)
        && browser_session_persistence_save(
            &source, refusal_path, BROWSER_SESSION_PERSIST_LOCAL_STORAGE,
            NULL) == BROWSER_SESSION_PERSISTENCE_OK);
    browser_session_destroy(&source);
    CHECK(source_budget.current == 0u);

    size_t attempts = 0u;
    for (size_t point = 0u;; point++) {
        Budget budget;
        budget_init(&budget, 2u * 1024u * 1024u);
        BrowserSession target;
        CHECK(browser_session_init(&target, &budget, 64u * 1024u)
            && browser_session_storage_set(
                &target, origin, true, "sentinel", "old", 3u));
        budget_inject_failure_after(
            &budget, point == 0u ? SIZE_MAX : point - 1u);
        BrowserSessionPersistenceStatus status =
            browser_session_persistence_load(
                &target, refusal_path,
                BROWSER_SESSION_PERSIST_LOCAL_STORAGE, NULL);
        if (point == 0u) {
            attempts = SIZE_MAX - budget.failure_injection_countdown;
            CHECK(status == BROWSER_SESSION_PERSISTENCE_OK
                && attempts > 2u && attempts < 128u);
        } else {
            CHECK(budget.injected_failure_count == 1u);
        }
        budget_clear_failure_injection(&budget);
        if (status != BROWSER_SESSION_PERSISTENCE_OK) {
            const char *value = NULL;
            size_t length = 0u;
            CHECK(status == BROWSER_SESSION_PERSISTENCE_OUT_OF_MEMORY
                && browser_session_storage_get(
                    &target, origin, true, "sentinel", &value, &length)
                && length == 3u && memcmp(value, "old", 3u) == 0
                && !browser_session_storage_get(
                    &target, origin, true, "theme", NULL, NULL));
            CHECK(browser_session_persistence_load(
                &target, refusal_path,
                BROWSER_SESSION_PERSIST_LOCAL_STORAGE, NULL)
                == BROWSER_SESSION_PERSISTENCE_OK);
        }
        const char *value = NULL;
        size_t length = 0u;
        CHECK(browser_session_storage_get(
            &target, origin, true, "theme", &value, &length)
            && length == 3u && memcmp(value, "new", 3u) == 0);
        browser_session_destroy(&target);
        CHECK(budget.current == 0u);
        if (point == attempts) break;
    }
    CHECK(browser_session_persistence_remove(refusal_path)
        == BROWSER_SESSION_PERSISTENCE_OK);
    return 0;
}

static int test_restore_pauses_across_portal_partition(void)
{
    Budget budget;
    budget_init(&budget, 8u * 1024u * 1024u);
    BrowserSession source, target;
    CHECK(browser_session_init(&source, &budget, 1024u)
          && browser_session_init(&target, &budget, 1024u));
    CHECK(browser_session_persistence_remove(persistence_path)
          == BROWSER_SESSION_PERSISTENCE_OK);
    CHECK(browser_session_storage_set(&source, "https://ordinary.example/", true,
                                     "ordinary", "saved", 5u));
    CHECK(browser_session_storage_set(&target, "https://ordinary.example/", true,
                                     "incumbent", "kept", 4u));
    BrowserSessionPersistenceLimits limits;
    browser_session_persistence_limits_default(&limits);
    CHECK(browser_session_persistence_save(&source, persistence_path,
        BROWSER_SESSION_PERSIST_LOCAL_STORAGE, &limits) == BROWSER_SESSION_PERSISTENCE_OK);
    BrowserSessionPersistenceLoad *load = browser_session_persistence_load_begin(
        &target, persistence_path, BROWSER_SESSION_PERSIST_LOCAL_STORAGE, &limits);
    CHECK(load != NULL);
    BrowserSessionPersistenceStatus status;
    CHECK(browser_session_persistence_load_pump(load, 1u, &status)
          == BROWSER_SESSION_PERSISTENCE_LOAD_PENDING);
    CHECK(browser_session_captive_portal_begin(&target, "http://portal.example/sign-in"));
    for (unsigned pump = 0; pump < 4u; pump++) {
        CHECK(browser_session_persistence_load_pump(load, 65536u, &status)
              == BROWSER_SESSION_PERSISTENCE_LOAD_PENDING
              && status == BROWSER_SESSION_PERSISTENCE_OK);
        CHECK(!browser_session_storage_get(&target, "https://ordinary.example/", true,
                                          "ordinary", NULL, NULL));
    }
    CHECK(browser_session_persistence_load_begin(&target, persistence_path,
        BROWSER_SESSION_PERSIST_LOCAL_STORAGE, &limits) == NULL);
    CHECK(browser_session_persistence_load(&target, persistence_path,
        BROWSER_SESSION_PERSIST_LOCAL_STORAGE, &limits)
        == BROWSER_SESSION_PERSISTENCE_INVALID_ARGUMENT);
    browser_session_captive_portal_end(&target);
    CHECK(browser_session_storage_get(&target, "https://ordinary.example/", true,
                                     "incumbent", NULL, NULL));
    CHECK(pump_load(load, 16u, NULL) == BROWSER_SESSION_PERSISTENCE_OK);
    CHECK(browser_session_captive_portal_begin(&target, "http://portal.example/sign-in"));
    CHECK(browser_session_persistence_load_pump(load, 16u, &status)
          == BROWSER_SESSION_PERSISTENCE_LOAD_COMPLETE
          && status == BROWSER_SESSION_PERSISTENCE_OK);
    browser_session_persistence_load_destroy(load);
    browser_session_captive_portal_end(&target);
    CHECK(browser_session_storage_get(&target, "https://ordinary.example/", true,
                                     "ordinary", NULL, NULL));
    load = browser_session_persistence_load_begin(&target, persistence_path,
        BROWSER_SESSION_PERSIST_LOCAL_STORAGE, &limits);
    CHECK(load != NULL && browser_session_captive_portal_begin(
        &target, "http://portal.example/sign-in"));
    browser_session_persistence_load_destroy(load);
    browser_session_captive_portal_end(&target);
    CHECK(browser_session_storage_get(&target, "https://ordinary.example/", true,
                                     "ordinary", NULL, NULL));
    browser_session_destroy(&target);
    browser_session_destroy(&source);
    CHECK(browser_session_persistence_remove(persistence_path)
          == BROWSER_SESSION_PERSISTENCE_OK && budget.current == 0);
    return 0;
}

/* IS-03: a localStorage restore that fails for any reason but "nothing
   there" or "both generations corrupt" leaves a snapshot the session never
   read; the exit save must not rotate the live store over it. */
static int test_unread_restore_is_reported(void)
{
    static const char origin[] = "https://unread.test/";
    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);
    BrowserSession source;
    CHECK(browser_session_init(&source, &budget, 64u * 1024u)
        && browser_session_storage_set(
            &source, origin, true, "token", "kept", 4u)
        && browser_session_persistence_save(
            &source, refusal_path, BROWSER_SESSION_PERSIST_LOCAL_STORAGE,
            NULL) == BROWSER_SESSION_PERSISTENCE_OK);
    browser_session_destroy(&source);

    BrowserSession target;
    CHECK(browser_session_init(&target, &budget, 64u * 1024u));
    budget_inject_failure_after(&budget, 0u);
    BrowserSessionPersistenceStatus status = browser_session_persistence_load(
        &target, refusal_path, BROWSER_SESSION_PERSIST_LOCAL_STORAGE, NULL);
    budget_clear_failure_injection(&budget);
    CHECK(status == BROWSER_SESSION_PERSISTENCE_OUT_OF_MEMORY
        && browser_session_persistence_load_left_unread(status));
    /* The primary is still there and still holds the value. */
    CHECK(browser_session_persistence_load(
              &target, refusal_path, BROWSER_SESSION_PERSIST_LOCAL_STORAGE,
              NULL) == BROWSER_SESSION_PERSISTENCE_OK);
    const char *value = NULL;
    size_t length = 0u;
    CHECK(browser_session_storage_get(
              &target, origin, true, "token", &value, &length)
          && length == 4u && memcmp(value, "kept", 4u) == 0);
    browser_session_destroy(&target);

    BrowserSessionPersistenceLimits tiny;
    browser_session_persistence_limits_default(&tiny);
    tiny.maximum_local_storage_entries = 0u;
    CHECK(browser_session_init(&target, &budget, 64u * 1024u));
    status = browser_session_persistence_load(
        &target, refusal_path, BROWSER_SESSION_PERSIST_LOCAL_STORAGE, &tiny);
    CHECK(status != BROWSER_SESSION_PERSISTENCE_OK
        && browser_session_persistence_load_left_unread(status));
    browser_session_destroy(&target);
    CHECK(budget.current == 0u);

    CHECK(!browser_session_persistence_load_left_unread(
              BROWSER_SESSION_PERSISTENCE_OK)
          && !browser_session_persistence_load_left_unread(
                 BROWSER_SESSION_PERSISTENCE_NOT_FOUND)
          && !browser_session_persistence_load_left_unread(
                 BROWSER_SESSION_PERSISTENCE_CORRUPT)
          && browser_session_persistence_load_left_unread(
                 BROWSER_SESSION_PERSISTENCE_IO_ERROR));
    CHECK(browser_session_persistence_remove(refusal_path)
        == BROWSER_SESSION_PERSISTENCE_OK);
    return 0;
}

static bool newer_read(const char *path, unsigned char *data, size_t capacity,
                       size_t *length)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) return false;
    *length = fread(data, 1, capacity, file);
    bool okay = !ferror(file) && fgetc(file) == EOF;
    return fclose(file) == 0 && okay;
}

static bool newer_write(const char *path, const unsigned char *data,
                        size_t length)
{
    FILE *file = fopen(path, "wb");
    if (file == NULL) return false;
    bool okay = fwrite(data, 1, length, file) == length;
    return fclose(file) == 0 && okay;
}

static bool newer_same(const char *path, const unsigned char *data,
                       size_t length)
{
    static unsigned char current[16384];
    size_t current_length = 0;
    return newer_read(path, current, sizeof(current), &current_length)
        && current_length == length && memcmp(current, data, length) == 0;
}

/* IS-06: a snapshot a later release wrote (format version + 1) is reported
   as such, the loader does not fall back past it to .bak, and a save does
   not rotate it away; the same holds for a newer .bak behind a damaged or
   missing primary. */
static int test_newer_format_is_left_alone(void)
{
    static const char origin[] = "https://newer.test/";
    char backup[256];
    snprintf(backup, sizeof(backup), "%s.bak", refusal_path);
    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);
    for (unsigned newer_backup = 0; newer_backup < 5; newer_backup++) {
        BrowserSession source;
        CHECK(browser_session_init(&source, &budget, 64u * 1024u)
            && browser_session_storage_set(
                &source, origin, true, "token", "old", 3u)
            && browser_session_persistence_save(
                &source, refusal_path, BROWSER_SESSION_PERSIST_LOCAL_STORAGE,
                NULL) == BROWSER_SESSION_PERSISTENCE_OK
            && browser_session_storage_set(
                &source, origin, true, "token", "new", 3u)
            && browser_session_persistence_save(
                &source, refusal_path, BROWSER_SESSION_PERSIST_LOCAL_STORAGE,
                NULL) == BROWSER_SESSION_PERSISTENCE_OK);
        static unsigned char primary[8192], older[8192];
        size_t primary_length = 0, older_length = 0;
        CHECK(newer_read(refusal_path, primary, sizeof(primary),
                         &primary_length)
              && newer_read(backup, older, sizeof(older), &older_length)
              && primary_length > 12u && older_length > 12u);
        const char *newer_path = refusal_path;
        unsigned char *newer = primary;
        size_t newer_length = primary_length;
        if (newer_backup != 0) {
            /* The newer generation is .bak: the primary is gone (1), has a
               damaged header (2), has a damaged payload (3), or is intact (4). */
            newer_path = backup;
            newer = older;
            newer_length = older_length;
            if (newer_backup == 1) CHECK(remove(refusal_path) == 0);
            else if (newer_backup == 2)
                CHECK(newer_write(refusal_path, (const unsigned char *) "broken", 6));
            else if (newer_backup == 3)
                CHECK(flip_file_byte(refusal_path, primary_length - 1u));
        }
        newer[8] = 3u; /* format version: the payload hash does not cover it */
        CHECK(newer_write(newer_path, newer, newer_length));

        BrowserSession target;
        CHECK(browser_session_init(&target, &budget, 64u * 1024u));
        BrowserSessionPersistenceStatus status =
            browser_session_persistence_load(
                &target, refusal_path, BROWSER_SESSION_PERSIST_LOCAL_STORAGE,
                NULL);
        if (newer_backup == 4) {
            const char *token;
            size_t length;
            CHECK(status == BROWSER_SESSION_PERSISTENCE_OK
                  && browser_session_storage_get(&target, origin, true, "token", &token, &length)
                  && length == 3u && !memcmp(token, "new", length));
        } else CHECK(status == BROWSER_SESSION_PERSISTENCE_NEWER_FORMAT
              && browser_session_persistence_load_left_unread(status)
              && strcmp(browser_session_persistence_status_name(status),
                        "newer-format") == 0
              && !browser_session_storage_get(
                     &target, origin, true, "token", NULL, NULL));
        CHECK(newer_same(newer_path, newer, newer_length));
        if (newer_backup == 0) CHECK(newer_same(backup, older, older_length));
        CHECK(browser_session_storage_set(
                  &target, origin, true, "token", "mine", 4u)
              && browser_session_persistence_save(
                     &target, refusal_path,
                     BROWSER_SESSION_PERSIST_LOCAL_STORAGE, NULL)
                 == BROWSER_SESSION_PERSISTENCE_NEWER_FORMAT);
        CHECK(newer_same(newer_path, newer, newer_length));
        if (newer_backup == 0) CHECK(newer_same(backup, older, older_length));
        browser_session_destroy(&target);
        browser_session_destroy(&source);
        CHECK(browser_session_persistence_remove(refusal_path)
              == BROWSER_SESSION_PERSISTENCE_OK);
    }
    CHECK(budget.current == 0u);
    return 0;
}

static int test_unreadable_snapshot_is_not_rotated(void)
{
    const char url[] = "https://unreadable.test/";
    char backup[256];
    snprintf(backup, sizeof(backup), "%s.bak", refusal_path);
    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);
    BrowserSession session;
    CHECK(browser_session_init(&session, &budget, 65536));
    CHECK(browser_session_persistence_remove(refusal_path) == BROWSER_SESSION_PERSISTENCE_OK);
    CHECK(browser_session_storage_set(&session, url, true, "token", "one", 3u)
          && browser_session_persistence_save(&session, refusal_path,
                  BROWSER_SESSION_PERSIST_LOCAL_STORAGE, NULL) == BROWSER_SESSION_PERSISTENCE_OK
          && browser_session_storage_set(&session, url, true, "token", "two", 3u)
          && browser_session_persistence_save(&session, refusal_path,
                  BROWSER_SESSION_PERSIST_LOCAL_STORAGE, NULL) == BROWSER_SESSION_PERSISTENCE_OK);
    unsigned char primary[8192], older[8192];
    size_t primary_length, older_length;
    CHECK(newer_read(refusal_path, primary, sizeof(primary), &primary_length)
          && newer_read(backup, older, sizeof(older), &older_length));
    CHECK(browser_session_storage_set(&session, url, true, "token", "three", 5u));
    for (unsigned blocked = 0; blocked < 2; blocked++) {
        const char *unreadable = blocked ? backup : refusal_path;
        CHECK(chmod(unreadable, 0000) == 0);
        FILE *can_read = fopen(unreadable, "rb");
        if (can_read != NULL) {
            /* Administrator/root runs may bypass the mode bits. */
            fclose(can_read);
            CHECK(chmod(unreadable, 0600) == 0);
            continue;
        }
        BrowserSessionPersistenceStatus status = browser_session_persistence_save(
            &session, refusal_path, BROWSER_SESSION_PERSIST_LOCAL_STORAGE, NULL);
        CHECK(chmod(unreadable, 0600) == 0);
        CHECK(status == BROWSER_SESSION_PERSISTENCE_IO_ERROR
              && newer_same(refusal_path, primary, primary_length)
              && newer_same(backup, older, older_length));
    }
    browser_session_destroy(&session);
    CHECK(browser_session_persistence_remove(refusal_path) == BROWSER_SESSION_PERSISTENCE_OK
          && !budget.current);
    return 0;
}

/* IS-16: the exit save's free-space preflight sizes each file from what it
   would hold, so the planned size must be the size the save writes. */
static int test_planned_bytes_match_save(void)
{
    static const char origin[] = "https://planned.test/";
    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);
    BrowserSession session;
    CHECK(browser_session_init(&session, &budget, 64u * 1024u));
    uint64_t planned = 0;
    CHECK(browser_session_persistence_planned_bytes(
              &session, BROWSER_SESSION_PERSIST_LOCAL_STORAGE, NULL, &planned)
          == BROWSER_SESSION_PERSISTENCE_OK && planned != 0);
    uint64_t empty = planned;
    CHECK(browser_session_storage_set(
              &session, origin, true, "token", "a few bytes", 11u)
          && browser_session_persistence_planned_bytes(
                 &session, BROWSER_SESSION_PERSIST_LOCAL_STORAGE, NULL,
                 &planned) == BROWSER_SESSION_PERSISTENCE_OK
          && planned > empty && planned < 4096u);
    CHECK(browser_session_persistence_save(
              &session, refusal_path, BROWSER_SESSION_PERSIST_LOCAL_STORAGE,
              NULL) == BROWSER_SESSION_PERSISTENCE_OK);
    FILE *file = fopen(refusal_path, "rb");
    CHECK(file != NULL && fseek(file, 0, SEEK_END) == 0);
    long size = ftell(file);
    CHECK(fclose(file) == 0 && size > 0 && (uint64_t) size == planned);
    CHECK(browser_session_persistence_planned_bytes(
              &session, 0, NULL, &planned)
          == BROWSER_SESSION_PERSISTENCE_INVALID_ARGUMENT && planned == 0);
    browser_session_destroy(&session);
    CHECK(browser_session_persistence_remove(refusal_path)
          == BROWSER_SESSION_PERSISTENCE_OK && budget.current == 0u);
    return 0;
}

/* A separate writer and reader for the real short-write/restart journey. */
static int session_generation(const char *path, const char *step, const char *generation)
{
    Budget budget; budget_init(&budget, 4u*1024u*1024u);
    BrowserSession session; CHECK(browser_session_init(&session,&budget,65536));
    BrowserSessionPersistenceLimits limits; browser_session_persistence_limits_default(&limits);
    const char url[] = "https://notes.test/page";
    unsigned char bytes[9000]; memset(bytes,*generation,sizeof(bytes));
    if (!strcmp(step,"read")) {
        const unsigned char *body; const char *value; size_t len;
        CHECK(browser_session_persistence_load(&session,path,BROWSER_SESSION_PERSIST_ALL,&limits)
              == BROWSER_SESSION_PERSISTENCE_OK
              && browser_session_cache_get(&session,url,&body,&len) && len == sizeof(bytes)
              && !memcmp(body,bytes,len) && browser_session_storage_get(&session,url,true,"draft",&value,&len)
              && len == strlen(generation) && !memcmp(value,generation,len));
    } else {
        CHECK(browser_session_storage_set(&session,url,true,"draft",generation,strlen(generation))
              && browser_session_cache_put(&session,url,bytes,sizeof(bytes)));
        BrowserSessionPersistenceStatus result =
            browser_session_persistence_save(&session,path,BROWSER_SESSION_PERSIST_ALL,&limits);
        CHECK(result == (!strcmp(step,"refuse") ? BROWSER_SESSION_PERSISTENCE_IO_ERROR
                                               : BROWSER_SESSION_PERSISTENCE_OK));
    }
    browser_session_destroy(&session); CHECK(!budget.current);
    return 0;
}

static int test_unrestored_exit_preserves_previous_snapshot(void)
{
    const char *path = refusal_path;
    char backup[256];
    snprintf(backup, sizeof(backup), "%s.bak", path);
    CHECK(browser_session_persistence_remove(path) == BROWSER_SESSION_PERSISTENCE_OK
          && session_generation(path, "save", "good") == 0
          && session_generation(path, "save", "damaged") == 0
          && flip_file_byte(path, 36u));
    unsigned char original[16384];
    size_t length;
    CHECK(newer_read(backup, original, sizeof(original), &length));

    /* The browser booted with site data disabled and then enabled it. An
       unhydrated exit must not let a failed rotation consume the only good
       generation. Arm the real replacement failure if a save is attempted. */
    TilefinchTestFaults *faults = tilefinch_test_faults();
    faults->replace_file_fail_install = true;
    bool attempted = browser_session_persistence_can_save(path, true);
    if (attempted) CHECK(session_generation(path, "refuse", "new") == 0);
    bool install_untouched = faults->replace_file_fail_install;
    faults->replace_file_fail_install = false;
    CHECK(!attempted && install_untouched && newer_same(backup, original, length));
    CHECK(session_generation(path, "read", "good") == 0);
    CHECK(!exists(path) && !browser_session_persistence_can_save(path, true)
          && browser_session_persistence_can_save(path, false));
    CHECK(browser_session_persistence_remove(path) == BROWSER_SESSION_PERSISTENCE_OK
          && browser_session_persistence_can_save(path, true)
          && session_generation(path, "save", "new") == 0
          && session_generation(path, "read", "new") == 0
          && browser_session_persistence_remove(path) == BROWSER_SESSION_PERSISTENCE_OK);
    return 0;
}

static int test_restore_keeps_primary_published_between_pumps(void)
{
    unsigned lost = 0;
    for (unsigned corrupt = 0; corrupt < 2; corrupt++) {
        (void) browser_session_persistence_remove(persistence_path);
        CHECK(session_generation(persistence_path, "save", "backup") == 0
              && session_generation(persistence_path, "save", "old") == 0);
        CHECK(corrupt ? flip_file_byte(persistence_path, 0u)
                      : remove(persistence_path) == 0);
        Budget budget;
        budget_init(&budget, 4u * 1024u * 1024u);
        BrowserSession reader;
        CHECK(browser_session_init(&reader, &budget, 65536));
        BrowserSessionPersistenceLoad *load = browser_session_persistence_load_begin(
            &reader, persistence_path, BROWSER_SESSION_PERSIST_ALL, NULL);
        CHECK(load != NULL);
        BrowserSessionPersistenceStatus status;
        /* This consumes the corrupt header, if any, and leaves the old
           backup open partway through parsing its 9000-byte response. */
        CHECK(browser_session_persistence_load_pump(load, 256u, &status)
              == BROWSER_SESSION_PERSISTENCE_LOAD_PENDING
              && status == BROWSER_SESSION_PERSISTENCE_OK);
        CHECK(session_generation(persistence_path, "save", "new") == 0);
        CHECK(pump_load(load, 4096u, NULL) == BROWSER_SESSION_PERSISTENCE_OK);
        browser_session_persistence_load_destroy(load);
        const char *draft;
        size_t length;
        CHECK(browser_session_storage_get(&reader, "https://notes.test/page",
                  true, "draft", &draft, &length)
              && length == sizeof("backup") - 1u
              && !memcmp(draft, "backup", length));
        browser_session_destroy(&reader);
        CHECK(!budget.current);
        if (session_generation(persistence_path, "read", "new") != 0) {
            fprintf(stderr, "%s primary: lost publication during restore\n",
                    corrupt ? "Corrupt" : "Missing");
            lost++;
        }
    }
    CHECK(browser_session_persistence_remove(persistence_path)
          == BROWSER_SESSION_PERSISTENCE_OK);
    CHECK(!lost);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 7 && !strcmp(argv[1], "--generation")) {
        TilefinchTestFaults *faults = tilefinch_test_faults();
        CHECK(!strcmp(argv[5], "native") || !strcmp(argv[5], "fat"));
        faults->replace_file_no_replace = !strcmp(argv[5], "fat");
        static const char *const cuts[] = {
            "none", "before-rotation", "after-retiring-backup",
            "after-rotation", "after-install"
        };
        size_t cut = 0;
        while (cut < sizeof(cuts) / sizeof(*cuts) && strcmp(argv[6], cuts[cut]))
            cut++;
        CHECK(cut < sizeof(cuts) / sizeof(*cuts));
        faults->replace_file_process_cut = (TilefinchReplaceProcessCut) cut;
        return session_generation(argv[2], argv[3], argv[4]);
    }
    if (argc == 5 && !strcmp(argv[1],"--generation"))
        return session_generation(argv[2],argv[3],argv[4]);
    CHECK(test_restore_pauses_across_portal_partition() == 0);
    (void) browser_session_persistence_remove(persistence_path);
    (void) browser_session_persistence_remove(refusal_path);
    CHECK(test_replace_file_on_fat() == 0);
    CHECK(test_round_trip_and_clear() == 0);
    CHECK(test_transaction_limits_and_backup() == 0);
    CHECK(test_smaller_live_cache_and_truncated_input() == 0);
    CHECK(test_oversized_live_body_streams_without_allocation() == 0);
    CHECK(test_earlier_spelling_is_passed_over() == 0);
    CHECK(test_storage_load_budget_refusal_preserves_target() == 0);
    CHECK(test_unread_restore_is_reported() == 0);
    CHECK(test_newer_format_is_left_alone() == 0);
    CHECK(test_unreadable_snapshot_is_not_rotated() == 0);
    CHECK(test_planned_bytes_match_save() == 0);
    CHECK(test_restore_keeps_primary_published_between_pumps() == 0);
    CHECK(test_unrestored_exit_preserves_previous_snapshot() == 0);
    puts("session persistence: bounded transactional round-trip passed");
    return 0;
}

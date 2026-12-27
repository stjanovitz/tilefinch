/* The persistent compiled-script tier (src/session_script_disk.c): classic
   and module bytecode kept across browser restarts. A "restart" is a fresh
   BrowserSession (nothing in RAM) on the same directory.

   Every directory is a fresh one under TILEFINCH_TEST_SCRATCH_DIR (CTest
   sets it inside the build tree; a manual run may point it at any host
   directory). Nothing here can reach a Memory Stick: the tier refuses a
   device path on host builds, and the test checks that it does. */
#include "tilefinch/document.h"
#include "tilefinch/js_runtime.h"
#include "tilefinch/navigation.h"
#include "tilefinch/session.h"
#include "tilefinch/session_persistence.h"
#include "tilefinch/url.h"
#include "tilefinch/viewport.h"
#include "tilefinch/platform.h"

#include <dirent.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

#include <lexbor/dom/interfaces/node.h>

#include "script_test_support.h"
#include "../src/tilefinch_test_faults.h"

#define MIB (1024u * 1024u)
#define KIB 1024u

#define CHECK(condition) do {                                                \
    if (!(condition)) {                                                      \
        fprintf(stderr, "check failed at %s:%d: %s\n",                     \
                __FILE__, __LINE__, #condition);                             \
        return 1;                                                            \
    }                                                                        \
} while (0)

static char scratch_root[512];
static unsigned directory_serial;

/* ---- directories ---- */

static bool make_scratch_root(void)
{
    return script_test_make_scratch_root(scratch_root, sizeof(scratch_root),
                                         "script-disk");
}

static void fresh_directory(char *out, size_t capacity)
{
    snprintf(out, capacity, "%s/cache-%u", scratch_root, ++directory_serial);
}

/* Files in `directory` whose name ends with `suffix` (NULL: all); the first
   one's path goes to `first`. */
static size_t count_files(const char *directory, const char *suffix,
                          char *first, size_t capacity)
{
    size_t count = 0;
    DIR *dir = opendir(directory);
    if (dir == NULL) return 0;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (entry->d_name[0] == '.') continue;
        size_t length = strlen(entry->d_name);
        if (suffix != NULL
            && (length < strlen(suffix)
                || strcmp(entry->d_name + length - strlen(suffix), suffix)
                       != 0)) continue;
        if (count++ == 0 && first != NULL)
            snprintf(first, capacity, "%s/%s", directory, entry->d_name);
    }
    closedir(dir);
    return count;
}

static bool exists(const char *path)
{
    struct stat info;
    return stat(path, &info) == 0;
}

static long file_size(const char *path)
{
    struct stat info;
    return stat(path, &info) == 0 ? (long) info.st_size : -1;
}

static unsigned idle(BrowserSession *session, unsigned limit)
{
    unsigned turns = 0;
    while (turns < limit && browser_session_script_disk_maintenance(session))
        turns++;
    return turns;
}

/* Reads a whole file, lets `edit` change it, recomputes the CRC-32 trailer
   (so only the edit, not a checksum mismatch, is what a reader sees), and
   writes it back. */
static bool rewrite_file(const char *path, void (*edit)(unsigned char *,
                                                        size_t),
                         bool fix_trailer)
{
    long size = file_size(path);
    if (size < 8) return false;
    unsigned char *data = malloc((size_t) size);
    FILE *file = fopen(path, "rb");
    bool ok = data != NULL && file != NULL
        && fread(data, 1, (size_t) size, file) == (size_t) size;
    if (file != NULL) fclose(file);
    if (ok) {
        edit(data, (size_t) size);
        if (fix_trailer) {
            uint32_t crc = (uint32_t) crc32(0L, data, (uInt) (size - 4));
            data[size - 4] = (unsigned char) crc;
            data[size - 3] = (unsigned char) (crc >> 8);
            data[size - 2] = (unsigned char) (crc >> 16);
            data[size - 1] = (unsigned char) (crc >> 24);
        }
        file = fopen(path, "wb");
        ok = file != NULL
            && fwrite(data, 1, (size_t) size, file) == (size_t) size;
        if (file != NULL) ok = fclose(file) == 0 && ok;
    }
    free(data);
    return ok;
}

static void edit_abi(unsigned char *data, size_t length)
{
    (void) length;
    data[8] ^= 0x5au; /* the pack header's bytecode ABI */
}

static void edit_damage(unsigned char *data, size_t length)
{
    data[length / 2u] ^= 0xffu;
}

/* ---- a page with one external classic script ---- */

static const char page_url[] = "https://site.test/";

typedef ScriptPageFixture PageFixture;

static bool page_open(PageFixture *fixture)
{
    return script_page_fixture_open(
        fixture, "<script src=/app.js></script>", 0);
}

static bool page_close(PageFixture *fixture)
{
    return script_page_fixture_close(fixture);
}

/* A browser start: a fresh session on `directory` (NULL: tier off). */
static bool session_start(PageFixture *fixture, BrowserSession *session,
                          const char *directory, bool write)
{
    if (!browser_session_init(session, &fixture->budget, 640u * KIB))
        return false;
    fixture->options.session = session;
    return directory == NULL
        || browser_session_script_disk_configure(session, directory, write,
                                                 0);
}

/* About `minimum` bytes of lazily compiled functions and a summary naming
   `tag`. Caller frees. */
static char *make_script(const char *tag, size_t minimum)
{
    size_t capacity = minimum + 256u;
    char *source = malloc(capacity);
    if (source == NULL) return NULL;
    size_t length = 0;
    for (unsigned i = 0; length + 192u < minimum; i++) {
        length += (size_t) snprintf(
            source + length, capacity - length,
            "function f%u(a){var b=a*%u,c='%s';for(var i=0;i<b;i++){"
            "c+=String.fromCharCode(65+i%%26)}if(c.length>b){return c}"
            "return [a,b,c].join(',')+'/'+typeof a}\n", i, i, tag);
    }
    snprintf(source + length, capacity - length,
             "globalThis.pocSummary='RAN:%s:'+f1(2).length;", tag);
    return source;
}

/* One visit: a fresh realm evaluates `source` from `url`, then the page's
   idle turns store what the load queued (the persistent tier is not run:
   callers do that with idle()). */
static bool visit(PageFixture *fixture, const char *url, const char *source,
                  bool no_store, ScriptResult *result)
{
    memset(result, 0, sizeof(*result));
    ScriptRuntime *runtime = script_runtime_create_configured(
        &fixture->document, &fixture->budget, 8u * MIB, 8000, page_url,
        &fixture->options, result);
    if (runtime == NULL) return false;
    bool ok = script_runtime_evaluate_external_classic_cached(
        runtime, fixture->script, source, strlen(source), url, url,
        no_store, result);
    for (unsigned turn = 0; turn < 1000u
         && script_runtime_store_pending_bytecode(runtime, result); turn++) {}
    script_runtime_destroy(runtime);
    return ok;
}

static bool ran(const ScriptResult *result, const char *tag)
{
    char expected[64];
    snprintf(expected, sizeof(expected), "RAN:%s:", tag);
    if (strncmp(result->summary, expected, strlen(expected)) == 0)
        return true;
    fprintf(stderr, "summary=%s (wanted %s...) error=%s\n", result->summary,
            expected, result->error);
    return false;
}

/* ---- tests ---- */

/* The tier off (the default) or read-only writes nothing at all. */
static int test_off_writes_nothing(void)
{
    PageFixture fixture;
    CHECK(page_open(&fixture));
    char directory[600];
    fresh_directory(directory, sizeof(directory));
    char *source = make_script("off", 24u * KIB);
    CHECK(source != NULL);
    BrowserSession session;
    /* Off: no directory configured. */
    CHECK(session_start(&fixture, &session, NULL, false));
    ScriptResult result;
    CHECK(visit(&fixture, "https://site.test/app.js", source, false,
                &result) && ran(&result, "off"));
    CHECK(!browser_session_script_disk_enabled(&session)
          && idle(&session, 100) == 0 && !exists(directory));
    browser_session_destroy(&session);
    /* Read-only (boot.cfg module_cache_write=0): reads, never writes. */
    CHECK(session_start(&fixture, &session, directory, false));
    CHECK(visit(&fixture, "https://site.test/app.js", source, false,
                &result) && ran(&result, "off"));
    (void) idle(&session, 100);
    CHECK(!exists(directory));
    browser_session_destroy(&session);
    free(source);
    CHECK(page_close(&fixture));
    return 0;
}

/* On: the load writes nothing; idle turns write the pack in slices of at
   most BROWSER_SCRIPT_DISK_WRITE_SLICE; a restarted browser restores the
   script from it without compiling, with identical behaviour. */
static int test_idle_write_and_restart_restore(void)
{
    PageFixture fixture;
    CHECK(page_open(&fixture));
    char directory[600];
    fresh_directory(directory, sizeof(directory));
    static const char url[] = "https://site.test/app.js";
    char *source = make_script("app", 96u * KIB);
    CHECK(source != NULL);
    BrowserSession session;
    CHECK(session_start(&fixture, &session, directory, true));
    ScriptResult first;
    CHECK(visit(&fixture, url, source, false, &first) && ran(&first, "app")
          && first.external_script_bytecode_cache_stores == 1);
    /* Nothing on disk before an idle turn. */
    CHECK(count_files(directory, ".tfsc", NULL, 0) == 0);
    /* The first idle turns load the (absent) index and sweep; then the
       pack is written a slice at a time: after one write slice it is still
       a temporary file. */
    unsigned turns = 0;
    while (turns < 50u && count_files(directory, ".tmp", NULL, 0) == 0
           && browser_session_script_disk_maintenance(&session)) turns++;
    CHECK(count_files(directory, ".tmp", NULL, 0) == 1
          && count_files(directory, ".tfsc", NULL, 0) == 0);
    CHECK(idle(&session, 1000) > 1);
    char pack[700];
    CHECK(count_files(directory, ".tfsc", pack, sizeof(pack)) == 1
          && count_files(directory, ".tmp", NULL, 0) == 0
          && exists(directory) && file_size(pack) > 32 * 1024);
    BrowserScriptDiskStats stats;
    browser_session_script_disk_stats(&session, &stats);
    CHECK(stats.writes == 1 && stats.index_writes == 1 && stats.files == 1
          && stats.bytes == (uint64_t) file_size(pack));
    browser_session_destroy(&session);

    /* Restart. */
    CHECK(session_start(&fixture, &session, directory, true));
    ScriptResult second;
    CHECK(visit(&fixture, url, source, false, &second)
          && ran(&second, "app"));
    if (second.script_bytecode_disk_hits != 1)
        fprintf(stderr, "restart: hits=%zu disk=%zu misses=%zu\n",
                second.external_script_bytecode_cache_hits,
                second.script_bytecode_disk_hits,
                second.external_script_bytecode_cache_misses);
    CHECK(second.script_bytecode_disk_hits == 1
          && second.external_script_bytecode_cache_hits == 1
          && second.external_script_bytecode_cache_misses == 0
          && second.host_compile_attempts + 1 == first.host_compile_attempts
          && strcmp(second.summary, first.summary) == 0);
    browser_session_script_disk_stats(&session, &stats);
    CHECK(stats.index_reads == 1 && stats.reads == 1 && stats.promoted == 1
          && stats.rejects == 0);
    /* Already on disk: the restored record is not written again. */
    CHECK(idle(&session, 1000) <= 2u);
    browser_session_script_disk_stats(&session, &stats);
    CHECK(stats.writes == 0);
    /* A script the index does not name costs no read. */
    ScriptResult other;
    CHECK(visit(&fixture, "https://site.test/other.js", source, false,
                &other) && ran(&other, "app"));
    browser_session_script_disk_stats(&session, &stats);
    CHECK(other.script_bytecode_disk_hits == 0 && stats.reads == 1
          && stats.index_misses >= 1);
    browser_session_destroy(&session);
    free(source);
    CHECK(page_close(&fixture));
    script_test_remove_tree(directory);
    return 0;
}

/* A pack from another bytecode ABI (or engine build) is ignored and
   removed: the script compiles. A damaged pack likewise. */
static int test_abi_mismatch_and_damage_fall_back(void)
{
    PageFixture fixture;
    CHECK(page_open(&fixture));
    static const char url[] = "https://site.test/app.js";
    char *source = make_script("abi", 32u * KIB);
    CHECK(source != NULL);
    void (*edits[2])(unsigned char *, size_t) = {edit_abi, edit_damage};
    for (int round = 0; round < 2; round++) {
        char directory[600];
        fresh_directory(directory, sizeof(directory));
        BrowserSession session;
        CHECK(session_start(&fixture, &session, directory, true));
        ScriptResult result;
        CHECK(visit(&fixture, url, source, false, &result)
              && ran(&result, "abi"));
        (void) idle(&session, 1000);
        browser_session_destroy(&session);
        char pack[700];
        CHECK(count_files(directory, ".tfsc", pack, sizeof(pack)) == 1);
        /* The ABI edit keeps the checksum valid; damage does not. */
        CHECK(rewrite_file(pack, edits[round], round == 0));

        CHECK(session_start(&fixture, &session, directory, true));
        CHECK(visit(&fixture, url, source, false, &result)
              && ran(&result, "abi"));
        BrowserScriptDiskStats stats;
        browser_session_script_disk_stats(&session, &stats);
        CHECK(result.script_bytecode_disk_hits == 0
              && result.external_script_bytecode_cache_misses == 1
              && stats.reads == 1 && stats.rejects == 1
              && !exists(pack));
        /* The fresh compile is written again at idle and restores. */
        (void) idle(&session, 1000);
        browser_session_destroy(&session);
        CHECK(count_files(directory, ".tfsc", NULL, 0) == 1);
        CHECK(session_start(&fixture, &session, directory, true));
        CHECK(visit(&fixture, url, source, false, &result)
              && ran(&result, "abi")
              && result.script_bytecode_disk_hits == 1);
        browser_session_destroy(&session);
        script_test_remove_tree(directory);
    }
    free(source);
    CHECK(page_close(&fixture));
    return 0;
}

/* Another engine build's packs, temporary files, retired per-module files
   and orphans are swept by a writing session; unrelated files are kept. */
static int test_sweep_removes_foreign_files(void)
{
    char directory[600];
    fresh_directory(directory, sizeof(directory));
    CHECK(mkdir(directory, 0777) == 0);
    static const char *names[] = {
        "zzzzzzzz-00112233445566778899aabbccddeeff.tfsc",
        "zzzzzzzz-00112233445566778899aabbccddeeff.tfmb",
        "zzzzzzzz-00112233445566778899aabbccddeeff.tfsc.tmp",
        "index.tfsi.tmp",
        "notes.txt"
    };
    char path[800];
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        snprintf(path, sizeof(path), "%s/%s", directory, names[i]);
        FILE *file = fopen(path, "wb");
        CHECK(file != NULL && fputs("x", file) >= 0 && fclose(file) == 0);
    }
    Budget budget;
    budget_init(&budget, 4u * MIB);
    BrowserSession session;
    CHECK(browser_session_init(&session, &budget, 64u * KIB)
          && browser_session_script_disk_configure(&session, directory, true,
                                                   0));
    (void) idle(&session, 100);
    CHECK(count_files(directory, NULL, NULL, 0) == 1);
    snprintf(path, sizeof(path), "%s/notes.txt", directory);
    CHECK(exists(path));
    browser_session_destroy(&session);
    CHECK(budget.current == 0);
    script_test_remove_tree(directory);
    return 0;
}

/* no-store responses and captive sign-ins never reach the card. */
static int test_no_store_and_captive_never_written(void)
{
    PageFixture fixture;
    CHECK(page_open(&fixture));
    char directory[600];
    fresh_directory(directory, sizeof(directory));
    char *source = make_script("ns", 24u * KIB);
    CHECK(source != NULL);
    BrowserSession session;
    CHECK(session_start(&fixture, &session, directory, true));
    ScriptResult result;
    CHECK(visit(&fixture, "https://site.test/private.js", source, true,
                &result) && ran(&result, "ns"));
    (void) idle(&session, 1000);
    CHECK(count_files(directory, ".tfsc", NULL, 0) == 0);

    /* A captive sign-in: nothing is stored, nothing written. */
    CHECK(browser_session_captive_portal_begin(&session,
                                               "http://portal.test/"));
    CHECK(visit(&fixture, "https://site.test/portal.js", source, false,
                &result) && ran(&result, "ns")
          && result.external_script_bytecode_cache_stores == 0);
    (void) idle(&session, 1000);
    CHECK(count_files(directory, ".tfsc", NULL, 0) == 0);
    browser_session_captive_portal_end(&session);

    /* Records stored before a sign-in wait for it to end. */
    CHECK(visit(&fixture, "https://site.test/app.js", source, false, &result)
          && result.external_script_bytecode_cache_stores == 1);
    CHECK(browser_session_captive_portal_begin(&session,
                                               "http://portal.test/"));
    (void) idle(&session, 1000);
    CHECK(count_files(directory, ".tfsc", NULL, 0) == 0);
    browser_session_captive_portal_end(&session);
    /* ...and site data disallowed writes nothing either. */
    session.site_data_allowed = false;
    (void) idle(&session, 1000);
    CHECK(count_files(directory, ".tfsc", NULL, 0) == 0);
    session.site_data_allowed = true;
    (void) idle(&session, 1000);
    CHECK(count_files(directory, ".tfsc", NULL, 0) == 1);
    browser_session_destroy(&session);
    free(source);
    CHECK(page_close(&fixture));
    script_test_remove_tree(directory);
    return 0;
}

/* Clearing the cache empties the directory; a site's data clear removes
   that site's packs (and RAM records) only. */
static int test_clears_remove_files(void)
{
    PageFixture fixture;
    CHECK(page_open(&fixture));
    char directory[600];
    fresh_directory(directory, sizeof(directory));
    char *source = make_script("clr", 24u * KIB);
    CHECK(source != NULL);
    BrowserSession session;
    CHECK(session_start(&fixture, &session, directory, true));
    ScriptResult result;
    CHECK(visit(&fixture, "https://cdn.test/a.js", source, false, &result));
    ScriptRuntimeOptions saved = fixture.options;
    fixture.options.top_level_url = "https://other.test/";
    CHECK(visit(&fixture, "https://cdn.test/a.js", source, false, &result));
    fixture.options = saved;
    (void) idle(&session, 1000);
    CHECK(count_files(directory, ".tfsc", NULL, 0) == 2);

    CHECK(browser_session_clear_site_data(&session, "https://other.test/x"));
    CHECK(count_files(directory, ".tfsc", NULL, 0) == 1
          && browser_session_script_bytecode_entries(
                 &session, BROWSER_SCRIPT_BYTECODE_CLASSIC) == 1);
    uint64_t bytes = 0;
    size_t files = 0;
    CHECK(browser_session_script_disk_usage(&session, &bytes, &files)
          && files == 1 && bytes != 0);
    /* The remaining site still restores after a restart... */
    browser_session_destroy(&session);
    CHECK(session_start(&fixture, &session, directory, true));
    CHECK(visit(&fixture, "https://cdn.test/a.js", source, false, &result)
          && result.script_bytecode_disk_hits == 1);
    /* ...until the cache is cleared. */
    CHECK(browser_session_persistence_clear(
              &session, BROWSER_SESSION_PERSIST_CACHE)
          == BROWSER_SESSION_PERSISTENCE_OK);
    CHECK(count_files(directory, NULL, NULL, 0) == 0
          && browser_session_script_disk_usage(&session, &bytes, &files)
          && files == 0 && bytes == 0);
    browser_session_destroy(&session);
    CHECK(session_start(&fixture, &session, directory, true));
    CHECK(visit(&fixture, "https://cdn.test/a.js", source, false, &result)
          && result.script_bytecode_disk_hits == 0
          && result.external_script_bytecode_cache_misses == 1);
    browser_session_destroy(&session);
    free(source);
    CHECK(page_close(&fixture));
    script_test_remove_tree(directory);
    return 0;
}

/* "Clear data for this site" while the site's page is open: a compile the
   page queued for idle storage before the clear is dropped, so neither the
   RAM table nor the tier gets the site's script back. A read-only tier,
   which cannot remove the site's packs, stops reading them. */
static int test_site_clear_reaches_queue_and_read_only_tier(void)
{
    PageFixture fixture;
    CHECK(page_open(&fixture));
    char directory[600];
    fresh_directory(directory, sizeof(directory));
    char *source = make_script("sit", 24u * KIB);
    CHECK(source != NULL);
    static const char url[] = "https://cdn.test/site.js";
    BrowserSession session;
    CHECK(session_start(&fixture, &session, directory, true));
    ScriptResult result;
    memset(&result, 0, sizeof(result));
    ScriptRuntime *runtime = script_runtime_create_configured(
        &fixture.document, &fixture.budget, 8u * MIB, 8000, page_url,
        &fixture.options, &result);
    CHECK(runtime != NULL);
    CHECK(script_runtime_evaluate_external_classic_cached(
              runtime, fixture.script, source, strlen(source), url, url,
              false, &result)
          && ran(&result, "sit")
          && script_runtime_pending_bytecode_count(runtime) == 1);
    CHECK(browser_session_clear_site_data(&session, page_url));
    for (unsigned turn = 0; turn < 1000u
         && script_runtime_store_pending_bytecode(runtime, &result); turn++) {}
    (void) idle(&session, 1000);
    CHECK(result.external_script_bytecode_cache_stores == 0
          && result.external_script_bytecode_deferred_dropped == 1
          && browser_session_script_bytecode_entries(
                 &session, BROWSER_SCRIPT_BYTECODE_CLASSIC) == 0
          && count_files(directory, ".tfsc", NULL, 0) == 0);
    script_runtime_destroy(runtime);

    /* Written by a later visit, then cleared through a read-only tier. */
    CHECK(visit(&fixture, url, source, false, &result)
          && result.external_script_bytecode_cache_stores == 1);
    (void) idle(&session, 1000);
    CHECK(count_files(directory, ".tfsc", NULL, 0) == 1);
    browser_session_destroy(&session);
    CHECK(session_start(&fixture, &session, directory, false));
    CHECK(browser_session_clear_site_data(&session, page_url));
    CHECK(visit(&fixture, url, source, false, &result) && ran(&result, "sit")
          && result.script_bytecode_disk_hits == 0
          && result.external_script_bytecode_cache_misses == 1);
    browser_session_destroy(&session);
    free(source);
    CHECK(page_close(&fixture));
    script_test_remove_tree(directory);
    return 0;
}

/* Session-level: one RAM record per group with `bytes` of stand-in
   bytecode (the tier copies bytes; it never interprets them). */
static bool put_group(BrowserSession *session, unsigned index, size_t bytes,
                      uint32_t generation)
{
    static unsigned char bytecode[64u * 1024u];
    char url[64], source[64];
    snprintf(url, sizeof(url), "https://site.test/g%u.js", index);
    snprintf(source, sizeof(source), "var g%u=1;", index);
    memset(bytecode, (int) index, sizeof(bytecode));
    BrowserScriptBytecodeKey key = {
        .module_name = url, .response_url = url,
        .partition_key = "https://site.test",
        .source = (const unsigned char *) source,
        .source_length = strlen(source)
    };
    return bytes <= sizeof(bytecode)
        && browser_session_script_bytecode_put(
               session, BROWSER_SCRIPT_BYTECODE_CLASSIC, &key, generation,
               bytecode, bytes);
}

static bool group_on_disk(BrowserSession *session, unsigned index,
                          uint32_t generation)
{
    char url[64], source[64];
    snprintf(url, sizeof(url), "https://site.test/g%u.js", index);
    snprintf(source, sizeof(source), "var g%u=1;", index);
    BrowserScriptBytecodeKey key = {
        .module_name = url, .response_url = url,
        .partition_key = "https://site.test",
        .source = (const unsigned char *) source,
        .source_length = strlen(source)
    };
    return browser_session_script_disk_promote(
        session, BROWSER_SCRIPT_BYTECODE_CLASSIC, &key, generation);
}

/* The size ceiling holds, and the least recently used pack goes first: a
   pack read since it was written outlives an older unread one. */
typedef struct {
    bool cancel;
    size_t calls, last_read, largest_read;
} CacheReadProbe;

static bool cache_read_cooperate(void *opaque, const char *phase, size_t done)
{
    CacheReadProbe *probe = opaque;
    if (strcmp(phase, "script-cache-read") != 0) return true;
    probe->calls++;
    size_t delta = done - probe->last_read;
    if (delta > probe->largest_read) probe->largest_read = delta;
    probe->last_read = done;
    return !probe->cancel;
}

static int test_sliced_restore_retries_cancel(void)
{
    char directory[600];
    fresh_directory(directory, sizeof(directory));
    Budget budget;
    budget_init(&budget, 8u * MIB);
    BrowserSession session;
    CHECK(browser_session_init(&session, &budget, 64u * KIB)
        && browser_session_script_disk_configure(&session, directory, true, 0));
    uint32_t generation = browser_session_module_bytecode_generation(&session);
    CHECK(put_group(&session, 0, 64u * KIB, generation));
    (void) idle(&session, 1000);
    browser_session_destroy(&session);
    CHECK(browser_session_init(&session, &budget, 64u * KIB)
        && browser_session_script_disk_configure(&session, directory, true, 0));
    generation = browser_session_module_bytecode_generation(&session);
    /* Index allocation refusal must not become a permanently empty index,
       nor let idle maintenance delete the existing pack. */
    size_t limit = budget.limit;
    budget.limit = budget.current;
    bool pressure_miss = group_on_disk(&session, 0, generation);
    (void) idle(&session, 2);
    budget.limit = limit;
    CHECK(!pressure_miss && count_files(directory, ".tfsc", NULL, 0) == 1);
    CacheReadProbe probe = {.cancel = true};
    TilefinchPlatformServices services = {
        .context = &probe, .cooperate = cache_read_cooperate
    };
    tilefinch_platform_set_services(&services);
    bool first = group_on_disk(&session, 0, generation);
    probe = (CacheReadProbe) {0};
    bool retried = group_on_disk(&session, 0, generation);
    tilefinch_platform_set_services(NULL);
    CHECK(!first && retried && probe.calls >= 4
        && probe.largest_read <= BROWSER_SCRIPT_DISK_WRITE_SLICE);
    browser_session_destroy(&session);
    CHECK(budget.current == 0);
    script_test_remove_tree(directory);
    return 0;
}

static int test_index_and_pack_budget_refusals_retry(void)
{
    char directory[600];
    fresh_directory(directory, sizeof(directory));
    Budget budget;
    budget_init(&budget, 8u * MIB);
    BrowserSession session;
    CHECK(browser_session_init(&session, &budget, 64u * KIB)
        && browser_session_script_disk_configure(&session, directory, true, 0));
    CHECK(put_group(&session, 0, 64u * KIB,
                    browser_session_module_bytecode_generation(&session)));
    (void) idle(&session, 1000);
    browser_session_destroy(&session);
    CHECK(budget.current == 0u
          && count_files(directory, ".tfsc", NULL, 0) == 1u);

    CHECK(browser_session_init(&session, &budget, 64u * KIB)
        && browser_session_script_disk_configure(&session, directory, true, 0));
    size_t failures = budget.injected_failure_count;
    budget_inject_failure_after(&budget, 0u);
    CHECK(!browser_session_script_disk_usage(&session, NULL, NULL)
          && budget.injected_failure_count == failures + 1u);
    budget_clear_failure_injection(&budget);
    size_t files = 0;
    CHECK(browser_session_script_disk_usage(&session, NULL, &files)
          && files == 1u);

    uint32_t generation = browser_session_module_bytecode_generation(&session);
    failures = budget.injected_failure_count;
    budget_inject_failure_after(&budget, 0u);
    CHECK(!group_on_disk(&session, 0, generation)
          && budget.injected_failure_count == failures + 1u);
    budget_clear_failure_injection(&budget);
    CHECK(group_on_disk(&session, 0, generation));
    browser_session_destroy(&session);
    CHECK(budget.current == 0u);
    script_test_remove_tree(directory);
    return 0;
}

static int test_index_write_budget_refusal_retries(void)
{
    char directory[600];
    fresh_directory(directory, sizeof(directory));
    Budget budget;
    budget_init(&budget, 8u * MIB);
    BrowserSession session;
    CHECK(browser_session_init(&session, &budget, 64u * KIB)
        && browser_session_script_disk_configure(&session, directory, true, 0));
    uint32_t generation = browser_session_module_bytecode_generation(&session);
    CHECK(put_group(&session, 0, 64u * KIB, generation));
    budget_inject_failure_after(&budget, 0u);
    for (unsigned turn = 0u; turn < 1000u
         && budget.injected_failure_count == 0u; turn++)
        CHECK(browser_session_script_disk_maintenance(&session));
    CHECK(budget.injected_failure_count == 1u);
    budget_clear_failure_injection(&budget);
    BrowserScriptDiskStats stats = {0};
    browser_session_script_disk_stats(&session, &stats);
    CHECK(stats.writes == 1u && stats.index_writes == 0u
        && stats.write_failures == 1u);
    (void) idle(&session, 1000u);
    browser_session_script_disk_stats(&session, &stats);
    CHECK(stats.index_writes == 1u && stats.files == 1u);
    browser_session_destroy(&session);
    CHECK(budget.current == 0u);

    CHECK(browser_session_init(&session, &budget, 64u * KIB)
        && browser_session_script_disk_configure(&session, directory, false, 0)
        && group_on_disk(&session, 0, generation));
    browser_session_destroy(&session);
    CHECK(budget.current == 0u);
    script_test_remove_tree(directory);
    return 0;
}

static int test_restore_io_failure_is_generation_bounded(void)
{
    char directory[600];
    fresh_directory(directory, sizeof(directory));
    Budget budget;
    budget_init(&budget, 8u * MIB);
    BrowserSession session;
    CHECK(browser_session_init(&session, &budget, 64u * KIB)
        && browser_session_script_disk_configure(&session, directory, true, 0));
    uint32_t generation = browser_session_module_bytecode_generation(&session);
    CHECK(put_group(&session, 0, 64u * KIB, generation));
    (void) idle(&session, 1000);
    browser_session_destroy(&session);
    CHECK(browser_session_init(&session, &budget, 64u * KIB)
        && browser_session_script_disk_configure(&session, directory, true, 0));
    generation = browser_session_module_bytecode_generation(&session);
    tilefinch_test_faults()->script_cache_read_attempts = 0;
    tilefinch_test_faults()->fail_next_script_cache_read = true;
    CHECK(!group_on_disk(&session, 0, generation));
    CHECK(!group_on_disk(&session, 0, generation)
        && tilefinch_test_faults()->script_cache_read_attempts == 1);
    generation = browser_session_module_bytecode_generation(&session);
    CHECK(group_on_disk(&session, 0, generation)
        && tilefinch_test_faults()->script_cache_read_attempts == 2);
    browser_session_destroy(&session);
    CHECK(budget.current == 0);
    script_test_remove_tree(directory);
    return 0;
}

static int test_backup_index_survives_primary_refusal(void)
{
    char directory[600], primary[640], backup[640];
    fresh_directory(directory, sizeof(directory));
    Budget budget;
    budget_init(&budget, 8u * MIB);
    BrowserSession session;
    CHECK(browser_session_init(&session, &budget, 64u * KIB)
        && browser_session_script_disk_configure(&session, directory, true, 0));
    CHECK(put_group(&session, 0, 64u * KIB,
        browser_session_module_bytecode_generation(&session)));
    (void) idle(&session, 1000);
    browser_session_destroy(&session);
    snprintf(primary, sizeof(primary), "%s/index.tfsi", directory);
    snprintf(backup, sizeof(backup), "%s/index.tfsi.tmp", directory);
    CHECK(rename(primary, backup) == 0);
    FILE *file = fopen(primary, "wb");
    unsigned char padding[4096] = {0};
    CHECK(file != NULL && fwrite(padding, 1, sizeof(padding), file) == sizeof(padding));
    CHECK(fclose(file) == 0);
    CHECK(browser_session_init(&session, &budget, 64u * KIB)
        && browser_session_script_disk_configure(&session, directory, true, 0));
    size_t limit = budget.limit;
    budget.limit = budget.current + 1024u; /* Main refuses; small backup fits. */
    uint64_t bytes = 0;
    size_t files = 0;
    bool loaded = browser_session_script_disk_usage(&session, &bytes, &files);
    budget.limit = limit;
    CHECK(loaded && files == 1 && bytes > 64u * KIB);
    CHECK(browser_session_script_disk_usage(&session, NULL, &files) && files == 1);
    BrowserScriptDiskStats stats;
    browser_session_script_disk_stats(&session, &stats);
    CHECK(stats.index_reads == 1); /* Successful backup stays latched. */
    browser_session_destroy(&session);
    CHECK(budget.current == 0);
    script_test_remove_tree(directory);
    return 0;
}

/* A publish rename that fails after the old index was removed must keep
   the complete temporary copy (the only one left), retry once, and leave
   the next boot able to recover every pack. */
static int test_index_rename_failure_keeps_temporary(void)
{
    for (unsigned failures = 1u; failures <= 2u; failures++) {
        char directory[600], primary[640], temporary[640];
        fresh_directory(directory, sizeof(directory));
        snprintf(primary, sizeof(primary), "%s/index.tfsi", directory);
        snprintf(temporary, sizeof(temporary), "%s/index.tfsi.tmp", directory);
        Budget budget;
        budget_init(&budget, 8u * MIB);
        BrowserSession session;
        CHECK(browser_session_init(&session, &budget, 64u * KIB)
            && browser_session_script_disk_configure(&session, directory, true, 0));
        uint32_t generation = browser_session_module_bytecode_generation(&session);
        CHECK(put_group(&session, 0, 16u * KIB, generation));
        (void) idle(&session, 1000u);
        CHECK(exists(primary));
        CHECK(put_group(&session, 1, 16u * KIB, generation));
        tilefinch_test_faults()->fail_script_cache_index_renames = failures;
        (void) idle(&session, 1000u);
        CHECK(tilefinch_test_faults()->fail_script_cache_index_renames == 0u);
        BrowserScriptDiskStats stats = {0};
        browser_session_script_disk_stats(&session, &stats);
        CHECK(stats.writes == 2u && stats.write_failures == failures);
        if (failures == 1u) {
            /* The paced retry publishes it this session. */
            CHECK(stats.index_writes == 2u && exists(primary)
                && !exists(temporary));
        } else {
            /* Not published: the complete temporary copy survives. */
            CHECK(stats.index_writes == 1u && !exists(primary)
                && exists(temporary));
        }
        browser_session_destroy(&session);
        CHECK(budget.current == 0u);
        CHECK(count_files(directory, ".tfsc", NULL, 0) == 2u);

        CHECK(browser_session_init(&session, &budget, 64u * KIB)
            && browser_session_script_disk_configure(&session, directory, true, 0));
        generation = browser_session_module_bytecode_generation(&session);
        CHECK(group_on_disk(&session, 0, generation)
            && group_on_disk(&session, 1, generation));
        (void) idle(&session, 1000u);
        size_t files = 0;
        CHECK(browser_session_script_disk_usage(&session, NULL, &files)
            && files == 2u && exists(primary));
        browser_session_destroy(&session);
        CHECK(budget.current == 0u);
        script_test_remove_tree(directory);
    }
    return 0;
}

/* A replaced pack whose publish rename fails after the old pack was removed
   must not stay listed (and counted) in the index. */
static int test_pack_rename_failure_drops_entry(void)
{
    char directory[600];
    fresh_directory(directory, sizeof(directory));
    Budget budget;
    budget_init(&budget, 8u * MIB);
    BrowserSession session;
    CHECK(browser_session_init(&session, &budget, 64u * KIB)
        && browser_session_script_disk_configure(&session, directory, true, 0));
    uint32_t generation = browser_session_module_bytecode_generation(&session);
    CHECK(put_group(&session, 0, 16u * KIB, generation));
    (void) idle(&session, 1000u);
    uint64_t bytes = 0;
    size_t files = 0;
    CHECK(browser_session_script_disk_usage(&session, &bytes, &files)
        && files == 1u && bytes != 0u);
    /* A second record in the same group (same URL) rewrites its pack. */
    static unsigned char bytecode[8u * 1024u];
    memset(bytecode, 7, sizeof(bytecode));
    BrowserScriptBytecodeKey key = {
        .module_name = "https://site.test/g0.js",
        .response_url = "https://site.test/g0.js",
        .partition_key = "https://site.test",
        .source = (const unsigned char *) "var other=2;",
        .source_length = strlen("var other=2;")
    };
    CHECK(browser_session_script_bytecode_put(
        &session, BROWSER_SCRIPT_BYTECODE_CLASSIC, &key, generation,
        bytecode, sizeof(bytecode)));
    tilefinch_test_faults()->fail_script_cache_pack_renames = 1u;
    (void) idle(&session, 1000u);
    CHECK(tilefinch_test_faults()->fail_script_cache_pack_renames == 0u);
    BrowserScriptDiskStats stats = {0};
    browser_session_script_disk_stats(&session, &stats);
    CHECK(stats.write_failures == 1u);
    CHECK(count_files(directory, ".tfsc", NULL, 0) == 0u);
    CHECK(browser_session_script_disk_usage(&session, &bytes, &files)
        && files == 0u && bytes == 0u);
    browser_session_destroy(&session);
    CHECK(budget.current == 0u);
    script_test_remove_tree(directory);
    return 0;
}

static int test_ceiling_and_lru(void)
{
    char directory[600];
    fresh_directory(directory, sizeof(directory));
    Budget budget;
    budget_init(&budget, 16u * MIB);
    BrowserSession session;
    /* Three 40 KiB packs fit in 128 KiB; a fourth does not. */
    const size_t ceiling = 128u * KIB, record = 40u * KIB;
    CHECK(browser_session_init(&session, &budget, 64u * KIB)
          && browser_session_script_disk_configure(&session, directory, true,
                                                   ceiling));
    uint32_t generation = browser_session_module_bytecode_generation(
        &session);
    for (unsigned i = 0; i < 3; i++) {
        CHECK(put_group(&session, i, record, generation));
        (void) idle(&session, 1000);
    }
    CHECK(count_files(directory, ".tfsc", NULL, 0) == 3);
    browser_session_destroy(&session);

    /* Restart; read group 0 (the oldest), then add group 3. */
    CHECK(browser_session_init(&session, &budget, 64u * KIB)
          && browser_session_script_disk_configure(&session, directory, true,
                                                   ceiling));
    generation = browser_session_module_bytecode_generation(&session);
    CHECK(group_on_disk(&session, 0, generation));
    CHECK(put_group(&session, 3, record, generation));
    (void) idle(&session, 1000);
    BrowserScriptDiskStats stats;
    browser_session_script_disk_stats(&session, &stats);
    CHECK(stats.evictions == 1 && stats.files == 3
          && stats.bytes <= ceiling);
    browser_session_destroy(&session);
    /* Group 1, the least recently used, is gone; 0, 2 and 3 remain. */
    CHECK(browser_session_init(&session, &budget, 64u * KIB)
          && browser_session_script_disk_configure(&session, directory, false,
                                                   ceiling));
    generation = browser_session_module_bytecode_generation(&session);
    CHECK(!group_on_disk(&session, 1, generation)
          && group_on_disk(&session, 0, generation)
          && group_on_disk(&session, 2, generation)
          && group_on_disk(&session, 3, generation));
    /* A group larger than the ceiling is kept in RAM only. */
    browser_session_destroy(&session);
    CHECK(browser_session_init(&session, &budget, 64u * KIB)
          && browser_session_script_disk_configure(&session, directory, true,
                                                   32u * KIB));
    generation = browser_session_module_bytecode_generation(&session);
    CHECK(put_group(&session, 4, record, generation));
    (void) idle(&session, 1000);
    browser_session_script_disk_stats(&session, &stats);
    CHECK(stats.skipped == 1 && stats.writes == 0);
    browser_session_destroy(&session);
    CHECK(budget.current == 0);
    script_test_remove_tree(directory);
    return 0;
}

/* Every path a host build is given stays on the host. */
static int test_device_paths_refused(void)
{
    Budget budget;
    budget_init(&budget, 4u * MIB);
    BrowserSession session;
    CHECK(browser_session_init(&session, &budget, 64u * KIB));
    static const char *devices[] = {
        "ms0:/PSP/GAME/TILEFINCH/data/script-cache", "host0:/script-cache",
        "ef0:/cache", "ms0:"
    };
    for (size_t i = 0; i < sizeof(devices) / sizeof(devices[0]); i++) {
        CHECK(!browser_session_script_disk_configure(&session, devices[i],
                                                     true, 0)
              && !browser_session_script_disk_enabled(&session));
    }
    CHECK(strchr(scratch_root, ':') == NULL);
    browser_session_destroy(&session);
    CHECK(budget.current == 0);
    return 0;
}

/* ---- modules ---- */

#define MODULE_LIMIT 8u

typedef struct {
    const char *url[MODULE_LIMIT];
    const char *source[MODULE_LIMIT];
    size_t count;
} ModuleMap;

static char *copy_text(const char *text)
{
    size_t length = strlen(text);
    char *copy = malloc(length + 1u);
    if (copy != NULL) memcpy(copy, text, length + 1u);
    return copy;
}

static bool module_load(void *opaque, const ScriptModuleLoadRequest *request,
                        ScriptModuleLoadResult *result)
{
    ModuleMap *map = opaque;
    for (size_t i = 0; i < map->count; i++) {
        if (strcmp(request->request_url, map->url[i]) != 0) continue;
        result->source = copy_text(map->source[i]);
        result->source_length = strlen(map->source[i]);
        result->response_url = copy_text(map->url[i]);
        if (result->source == NULL || result->response_url == NULL) {
            free(result->source);
            free(result->response_url);
            memset(result, 0, sizeof(*result));
            return false;
        }
        return true;
    }
    return false;
}

static void module_release(void *opaque, ScriptModuleLoadResult *result)
{
    (void) opaque;
    free(result->source);
    free(result->response_url);
    memset(result, 0, sizeof(*result));
}

static bool module_visit(PageFixture *fixture, ModuleMap *map,
                         const char *root, ScriptResult *result)
{
    memset(result, 0, sizeof(*result));
    ScriptRuntime *runtime = script_runtime_create_configured(
        &fixture->document, &fixture->budget, 8u * MIB, 8000,
        "https://mod.test/", &fixture->options, result);
    if (runtime == NULL) return false;
    script_runtime_set_module_loader(runtime, module_load, module_release,
                                     map);
    (void) script_runtime_evaluate_external_module_context(
        runtime, fixture->script, root, strlen(root),
        "https://mod.test/root.js", "https://mod.test/root.js", "",
        TILEFINCH_CREDENTIALS_SAME_ORIGIN, result);
    bool ok = true;
    for (size_t turn = 0; ok && turn < 8; turn++)
        ok = script_runtime_advance(runtime, 0, 32, result);
    while (ok && script_runtime_store_pending_bytecode(runtime, result)) {}
    script_runtime_destroy(runtime);
    return ok;
}

/* Modules use the same tier: a restarted browser restores the root and its
   imports from their packs, compiles nothing and behaves identically. */
static int test_modules_restore_after_restart(void)
{
    PageFixture fixture;
    CHECK(page_open(&fixture));
    char directory[600];
    fresh_directory(directory, sizeof(directory));
    char *dep = make_script("dep", 12u * KIB);
    CHECK(dep != NULL);
    size_t dep_length = strlen(dep);
    char *dep_module = malloc(dep_length + 64u);
    CHECK(dep_module != NULL);
    snprintf(dep_module, dep_length + 64u,
             "%s\nexport const depValue=f2(3).length;", dep);
    ModuleMap map = {
        .url = {"https://mod.test/dep.js", "https://mod.test/leaf.js"},
        .source = {dep_module,
                   "export function leaf(){return import.meta.url}"},
        .count = 2
    };
    static const char root[] =
        "import {depValue} from './dep.js';"
        "import {leaf} from './leaf.js';"
        "globalThis.pocSummary='MOD:'+depValue+':'+leaf()";
    BrowserSession session;
    CHECK(session_start(&fixture, &session, directory, true));
    browser_session_module_bytecode_set_limit(&session, 1024u * 1024u);
    ScriptResult first;
    CHECK(module_visit(&fixture, &map, root, &first)
          && strncmp(first.summary, "MOD:", 4) == 0
          && first.module_bytecode_cache_stores == 3);
    CHECK(count_files(directory, ".tfsc", NULL, 0) == 0);
    (void) idle(&session, 1000);
    CHECK(count_files(directory, ".tfsc", NULL, 0) == 3);
    browser_session_destroy(&session);

    CHECK(session_start(&fixture, &session, directory, true));
    browser_session_module_bytecode_set_limit(&session, 1024u * 1024u);
    ScriptResult second;
    CHECK(module_visit(&fixture, &map, root, &second));
    if (strcmp(second.summary, first.summary) != 0
        || second.script_bytecode_disk_hits != 3)
        fprintf(stderr, "modules after restart: %s hits=%zu disk=%zu "
                "compiles=%zu\n", second.summary,
                second.module_bytecode_cache_hits,
                second.script_bytecode_disk_hits,
                second.module_compile_count);
    CHECK(strcmp(second.summary, first.summary) == 0
          && second.script_bytecode_disk_hits == 3
          && second.module_bytecode_cache_hits == 3
          && second.module_compile_count == 0);
    browser_session_destroy(&session);
    free(dep_module);
    free(dep);
    CHECK(page_close(&fixture));
    script_test_remove_tree(directory);
    return 0;
}

/* RAM permits a record larger than one disk pack. It must remain in RAM,
   not wrap the subtraction gate and create a pack no reader can open. */
static int test_oversized_record_stays_in_ram(void)
{
    char directory[600];
    fresh_directory(directory, sizeof(directory));
    Budget budget;
    budget_init(&budget, 8u * MIB);
    BrowserSession session;
    CHECK(browser_session_init(&session, &budget, 64u * KIB)
          && browser_session_script_disk_configure(&session, directory, true, 0));
    BrowserScriptBytecodeKey key = {
        .module_name = "https://site.test/large.js",
        .response_url = "https://site.test/large.js",
        .partition_key = "https://site.test",
        .source = (const unsigned char *) "var large=1;",
        .source_length = sizeof("var large=1;") - 1u
    };
    size_t length = BROWSER_SCRIPT_DISK_FILE_LIMIT + 1u;
    unsigned char *bytes = calloc(1, length);
    CHECK(bytes != NULL);
    uint32_t generation = browser_session_module_bytecode_generation(&session);
    CHECK(browser_session_script_bytecode_put(
              &session, BROWSER_SCRIPT_BYTECODE_CLASSIC, &key, generation,
              bytes, length));
    free(bytes);
    (void) idle(&session, 1000);
    CHECK(count_files(directory, ".tfsc", NULL, 0) == 0
          && browser_session_script_bytecode_entries(
                 &session, BROWSER_SCRIPT_BYTECODE_CLASSIC) == 1);
    /* Refusing the large group must not block subsequent normal packs. */
    key.module_name = key.response_url = "https://site.test/small.js";
    static const unsigned char small[] = {1, 2, 3};
    CHECK(browser_session_script_bytecode_put(
              &session, BROWSER_SCRIPT_BYTECODE_CLASSIC, &key, generation,
              small, sizeof(small)));
    (void) idle(&session, 1000);
    CHECK(count_files(directory, ".tfsc", NULL, 0) == 1);
    browser_session_destroy(&session);
    CHECK(budget.current == 0);
    script_test_remove_tree(directory);
    return 0;
}

/* ---- modules past the RAM table's ceiling ---- */

/* A module of about `minimum` bytes that exports `name` and imports `deps`
   (an import list, or ""). Caller frees. */
static char *make_module(const char *tag, size_t minimum, const char *imports,
                         const char *exports)
{
    char *body = make_script(tag, minimum);
    if (body == NULL) return NULL;
    size_t capacity = strlen(body) + strlen(imports) + strlen(exports) + 8u;
    char *module = malloc(capacity);
    if (module != NULL)
        snprintf(module, capacity, "%s\n%s\n%s\n", imports, body, exports);
    free(body);
    return module;
}

/* A module table this small holds about one of these modules' records
   (their text is in the function-source store, not the record), so most of
   a load's records can only reach the card through the write queue. */
#define SMALL_MODULE_TABLE (6u * KIB)

static bool small_table_session(PageFixture *fixture, BrowserSession *session,
                                const char *directory)
{
    if (!session_start(fixture, session, directory, true)) return false;
    browser_session_module_bytecode_set_limit(session, SMALL_MODULE_TABLE);
    return true;
}

static void report_modules(const char *what, const ScriptResult *result,
                           const BrowserSession *session)
{
    BrowserScriptDiskStats stats;
    browser_session_script_disk_stats(session, &stats);
    fprintf(stderr, "%s: summary=%s compiles=%zu hits=%zu misses=%zu "
            "stores=%zu queued=%zu skips=%zu disk-hits=%zu direct=%zu "
            "writes=%zu files=%zu queue-drops=%zu error=%s\n", what,
            result->summary, result->module_compile_count,
            result->module_bytecode_cache_hits,
            result->module_bytecode_cache_misses,
            result->module_bytecode_cache_stores,
            result->module_bytecode_cache_disk_queued,
            result->module_bytecode_cache_admission_skips,
            result->script_bytecode_disk_hits, stats.direct_reads,
            stats.writes, stats.files, stats.queue_drops, result->error);
}

/* Four modules whose bytecode is several times the module table: the
   records the table cannot keep (the load's own records are never evicted
   for one another) are queued and written at idle, so a restarted browser
   restores all four from the card, the ones RAM has no room for straight
   from their packs, and compiles nothing. A source change then misses for
   that module alone, and its new pack replaces the old one. */
static int test_modules_past_ram_ceiling_restore_after_restart(void)
{
    PageFixture fixture;
    CHECK(page_open(&fixture));
    char directory[600];
    fresh_directory(directory, sizeof(directory));
    char *a = make_module("ma", 14u * KIB, "", "export const a=f2(3).length;");
    char *b = make_module("mb", 14u * KIB, "",
                          "export const b=f3(4).length;");
    char *c = make_module("mc", 14u * KIB, "",
                          "export const c=f1(5).length;");
    char *b2 = make_module("mB", 14u * KIB, "",
                           "export const b=f3(4).length+1000;");
    CHECK(a != NULL && b != NULL && c != NULL && b2 != NULL);
    ModuleMap map = {
        .url = {"https://mod.test/a.js", "https://mod.test/b.js",
                "https://mod.test/c.js"},
        .source = {a, b, c},
        .count = 3
    };
    static const char root[] =
        "import {a} from './a.js';import {b} from './b.js';"
        "import {c} from './c.js';"
        "globalThis.pocSummary='MOD:'+a+':'+b+':'+c";
    BrowserSession session;
    CHECK(small_table_session(&fixture, &session, directory));
    ScriptResult first;
    bool ok = module_visit(&fixture, &map, root, &first);
    if (!ok || first.module_bytecode_cache_disk_queued < 2)
        report_modules("first visit", &first, &session);
    CHECK(ok && strncmp(first.summary, "MOD:", 4) == 0
          && first.module_bytecode_cache_misses == 4
          && first.module_bytecode_cache_disk_queued >= 2
          && first.module_bytecode_cache_stores
                 + first.module_bytecode_cache_disk_queued == 4
          && first.module_bytecode_cache_admission_skips == 0);
    /* Nothing reaches the card before idle work; then every record does. */
    CHECK(count_files(directory, ".tfsc", NULL, 0) == 0
          && browser_session_script_disk_queue_count(&session) >= 2);
    (void) idle(&session, 1000);
    CHECK(count_files(directory, ".tfsc", NULL, 0) == 4
          && browser_session_script_disk_queue_count(&session) == 0
          && browser_session_script_disk_queue_bytes(&session) == 0);
    browser_session_destroy(&session);

    /* Restart. */
    CHECK(small_table_session(&fixture, &session, directory));
    ScriptResult second;
    ok = module_visit(&fixture, &map, root, &second);
    BrowserScriptDiskStats stats;
    browser_session_script_disk_stats(&session, &stats);
    if (!ok || second.module_compile_count != 0)
        report_modules("restart", &second, &session);
    CHECK(ok && strcmp(second.summary, first.summary) == 0
          && second.module_compile_count == 0
          && second.module_bytecode_cache_hits == 4
          && second.script_bytecode_disk_hits == 4
          && stats.direct_reads >= 2 && stats.queued == 0);
    /* The records restored straight from their packs are kept nowhere. */
    CHECK(browser_session_module_bytecode_bytes(&session)
              <= SMALL_MODULE_TABLE);
    browser_session_destroy(&session);

    /* Changed source: b misses (and runs its new code); the others hit. */
    map.source[1] = b2;
    CHECK(small_table_session(&fixture, &session, directory));
    ScriptResult changed;
    ok = module_visit(&fixture, &map, root, &changed);
    if (!ok || changed.module_compile_count != 1)
        report_modules("changed source", &changed, &session);
    CHECK(ok && strcmp(changed.summary, first.summary) != 0
          && changed.module_compile_count == 1
          && changed.module_bytecode_cache_misses == 1
          && changed.module_bytecode_cache_hits == 3
          && changed.script_bytecode_disk_hits == 3);
    (void) idle(&session, 1000);
    CHECK(count_files(directory, ".tfsc", NULL, 0) == 4);
    browser_session_destroy(&session);
    CHECK(small_table_session(&fixture, &session, directory));
    ScriptResult again;
    ok = module_visit(&fixture, &map, root, &again);
    if (!ok || again.module_compile_count != 0)
        report_modules("after the change", &again, &session);
    CHECK(ok && strcmp(again.summary, changed.summary) == 0
          && again.module_compile_count == 0
          && again.script_bytecode_disk_hits == 4);
    browser_session_destroy(&session);
    free(a);
    free(b);
    free(c);
    free(b2);
    CHECK(page_close(&fixture));
    script_test_remove_tree(directory);
    return 0;
}

/* https://mod.test/gN.js: a small module whose gN(a) is a + N. */
static bool generated_module_load(void *opaque,
                                  const ScriptModuleLoadRequest *request,
                                  ScriptModuleLoadResult *result)
{
    (void) opaque;
    unsigned n = 0;
    char tail[8] = {0};
    if (sscanf(request->request_url, "https://mod.test/g%u%7s", &n, tail) != 2
        || strcmp(tail, ".js") != 0) return false;
    char body[160];
    snprintf(body, sizeof(body),
             "export function g%u(a){return a+%u}/* padding so the record "
             "clears the admission floor */", n, n);
    result->source = copy_text(body);
    result->response_url = copy_text(request->request_url);
    if (result->source == NULL || result->response_url == NULL) {
        free(result->source);
        free(result->response_url);
        memset(result, 0, sizeof(*result));
        return false;
    }
    result->source_length = strlen(result->source);
    return true;
}

/* With the persistent tier writing, a module graph with more compiles than
   the realm's store queue holds stores the oldest queued record on the spot
   for each further compile, as without the tier, and skips none. */
static int test_full_queue_with_tier_writing_stores_oldest(void)
{
    PageFixture fixture;
    CHECK(page_open(&fixture));
    char directory[600];
    fresh_directory(directory, sizeof(directory));
    BrowserSession session;
    CHECK(session_start(&fixture, &session, directory, true));
    browser_session_module_bytecode_set_limit(&session, 4u * MIB);
    const size_t imports = BROWSER_SCRIPT_BYTECODE_ENTRIES + 8u;
    size_t capacity = imports * 96u + 64u;
    char *root = malloc(capacity);
    CHECK(root != NULL);
    size_t used = 0;
    for (size_t i = 0; i < imports; i++)
        used += (size_t) snprintf(root + used, capacity - used,
                                  "import {g%zu} from './g%zu.js';", i, i);
    snprintf(root + used, capacity - used,
             "globalThis.pocSummary='MODS:'+g%zu(1);", imports - 1u);
    ScriptResult result;
    memset(&result, 0, sizeof(result));
    ScriptRuntime *runtime = script_runtime_create_configured(
        &fixture.document, &fixture.budget, 8u * MIB, 8000,
        "https://mod.test/", &fixture.options, &result);
    CHECK(runtime != NULL);
    script_runtime_set_module_loader(runtime, generated_module_load,
                                     module_release, NULL);
    (void) script_runtime_evaluate_external_module_context(
        runtime, fixture.script, root, strlen(root),
        "https://mod.test/root.js", "https://mod.test/root.js", "",
        TILEFINCH_CREDENTIALS_SAME_ORIGIN, &result);
    bool ok = true;
    for (size_t turn = 0; ok && turn < 8; turn++)
        ok = script_runtime_advance(runtime, 0, 32, &result);
    /* Before any idle turn: one store per compile past the queue's room. */
    size_t load_stores = result.module_bytecode_cache_stores
        + result.module_bytecode_cache_disk_queued;
    size_t queued = script_runtime_pending_bytecode_count(runtime);
    if (!ok || load_stores != imports + 1u - BROWSER_SCRIPT_BYTECODE_ENTRIES)
        report_modules("full queue, tier writing", &result, &session);
    CHECK(ok && strncmp(result.summary, "MODS:", 5) == 0);
    CHECK(queued == BROWSER_SCRIPT_BYTECODE_ENTRIES
          && load_stores == imports + 1u - BROWSER_SCRIPT_BYTECODE_ENTRIES
          && result.module_bytecode_cache_admission_skips == 0);
    script_runtime_destroy(runtime);
    browser_session_destroy(&session);
    free(root);
    CHECK(page_close(&fixture));
    script_test_remove_tree(directory);
    return 0;
}

/* A cyclic graph (root -> x -> y -> x) and a dynamic import(), with most
   records past the table's ceiling: a restart restores every module from
   the card, links the cycle and resolves the import() exactly as compiled
   modules do. */
static int test_module_cycle_and_dynamic_import_restore(void)
{
    PageFixture fixture;
    CHECK(page_open(&fixture));
    char directory[600];
    fresh_directory(directory, sizeof(directory));
    char *x = make_module("cx", 12u * KIB, "import {y} from './y.js';",
                          "export function x(){return 'x'+f2(1).length}"
                          "export const fromY=()=>y();");
    char *y = make_module("cy", 12u * KIB, "import {x} from './x.js';",
                          "export function y(){return 'y'+x()}");
    char *lazy = make_module("cl", 12u * KIB, "import {x} from './x.js';",
                             "export const lazy='L'+x();");
    CHECK(x != NULL && y != NULL && lazy != NULL);
    ModuleMap map = {
        .url = {"https://mod.test/x.js", "https://mod.test/y.js",
                "https://mod.test/lazy.js"},
        .source = {x, y, lazy},
        .count = 3
    };
    static const char root[] =
        "import {fromY} from './x.js';"
        "globalThis.pocSummary='PENDING';"
        "import('./lazy.js').then(m=>{globalThis.pocSummary="
        "'CYC:'+fromY()+':'+m.lazy},e=>{globalThis.pocSummary='ERR:'+e})";
    BrowserSession session;
    CHECK(small_table_session(&fixture, &session, directory));
    ScriptResult first;
    bool ok = module_visit(&fixture, &map, root, &first);
    if (!ok || strncmp(first.summary, "CYC:", 4) != 0)
        report_modules("cycle first visit", &first, &session);
    CHECK(ok && strncmp(first.summary, "CYC:yx", 6) == 0
          && first.module_bytecode_cache_misses == 4
          && first.module_bytecode_cache_disk_queued >= 2);
    (void) idle(&session, 1000);
    CHECK(count_files(directory, ".tfsc", NULL, 0) == 4);
    browser_session_destroy(&session);

    CHECK(small_table_session(&fixture, &session, directory));
    ScriptResult second;
    ok = module_visit(&fixture, &map, root, &second);
    BrowserScriptDiskStats stats;
    browser_session_script_disk_stats(&session, &stats);
    if (!ok || second.module_compile_count != 0)
        report_modules("cycle restart", &second, &session);
    CHECK(ok && strcmp(second.summary, first.summary) == 0
          && second.module_compile_count == 0
          && second.script_bytecode_disk_hits == 4
          && stats.direct_reads >= 1);
    browser_session_destroy(&session);
    free(x);
    free(y);
    free(lazy);
    CHECK(page_close(&fixture));
    script_test_remove_tree(directory);
    return 0;
}

/* The write queue under pressure, with synthetic records. The Budget
   reclaim hook frees queued records before any RAM record; an unwritten
   module record evicted for another page's moves to the queue and is
   written; and the tier's size ceiling still holds against queued packs,
   least recently used pack first. */
static int test_module_queue_pressure_and_eviction(void)
{
    char directory[600];
    fresh_directory(directory, sizeof(directory));
    Budget budget;
    budget_init(&budget, 8u * MIB);
    BrowserSession session;
    /* Room for three packs of these records. */
    CHECK(browser_session_init(&session, &budget, 64u * KIB)
          && browser_session_script_disk_configure(&session, directory, true,
                                                   200u * KIB));
    browser_session_module_bytecode_set_limit(&session, 64u * KIB);
    static unsigned char bytes[60u * KIB];
    memset(bytes, 0x5a, sizeof(bytes));
    char urls[6][64];
    BrowserScriptBytecodeKey keys[6];
    for (unsigned i = 0; i < 6; i++) {
        snprintf(urls[i], sizeof(urls[i]), "https://site.test/m%u.js", i);
        keys[i] = (BrowserScriptBytecodeKey) {
            .module_name = urls[i], .response_url = urls[i],
            .partition_key = "https://site.test",
            .source = (const unsigned char *) urls[i],
            .source_length = strlen(urls[i])
        };
    }
    uint32_t page = browser_session_module_bytecode_generation(&session);
    /* One RAM record (the table's ceiling holds one) and two queued. */
    CHECK(browser_session_module_bytecode_put(&session, &keys[0], page,
                                              bytes, sizeof(bytes)));
    CHECK(!browser_session_module_bytecode_may_fit(&session, &keys[1],
                                                   sizeof(bytes), page)
          && browser_session_script_disk_queue(&session, &keys[1], bytes,
                                               sizeof(bytes))
          && browser_session_script_disk_queue(&session, &keys[2], bytes,
                                               sizeof(bytes)));
    /* Twice the table's ceiling: a third record does not fit the queue. */
    CHECK(!browser_session_script_disk_may_queue(&session, &keys[3],
                                                 sizeof(bytes))
          && browser_session_script_disk_queue_count(&session) == 2);
    /* Pressure: queued records go first, the RAM record stays. */
    size_t before = budget.current;
    size_t released = browser_session_script_bytecode_reclaim(&session, 1u);
    CHECK(released >= sizeof(bytes)
          && browser_session_script_disk_queue_count(&session) == 1
          && browser_session_module_bytecode_entries(&session) == 1
          && budget.current + sizeof(bytes) <= before);
    released = browser_session_script_bytecode_reclaim(
        &session, 2u * sizeof(bytes));
    CHECK(browser_session_script_disk_queue_count(&session) == 0
          && browser_session_script_disk_queue_bytes(&session) == 0);
    BrowserScriptDiskStats stats;
    browser_session_script_disk_stats(&session, &stats);
    CHECK(stats.queue_drops == 2);
    /* The reclaim reached the RAM record only after the queue was empty. */
    CHECK(browser_session_module_bytecode_entries(&session) == 0);

    /* Eviction: page 1 stores m0, unwritten; page 2's store evicts it from
       RAM into the queue, so both are written. */
    page = browser_session_module_bytecode_generation(&session);
    CHECK(browser_session_module_bytecode_put(&session, &keys[0], page,
                                              bytes, sizeof(bytes)));
    uint32_t next = browser_session_module_bytecode_generation(&session);
    CHECK(browser_session_module_bytecode_put(&session, &keys[1], next,
                                              bytes, sizeof(bytes))
          && browser_session_script_disk_queue_count(&session) == 1
          && browser_session_module_bytecode_entries(&session) == 1);
    (void) idle(&session, 1000);
    browser_session_script_disk_stats(&session, &stats);
    CHECK(count_files(directory, ".tfsc", NULL, 0) == 2
          && stats.writes == 2
          && browser_session_script_disk_queue_count(&session) == 0);

    /* The ceiling: three more queued packs (one at a time, written in turn)
       leave at most three on the card, the oldest removed first. */
    for (unsigned i = 2; i < 5; i++) {
        CHECK(browser_session_script_disk_queue(&session, &keys[i], bytes,
                                                sizeof(bytes)));
        (void) idle(&session, 1000);
    }
    uint64_t on_disk = 0;
    size_t files = 0;
    CHECK(browser_session_script_disk_usage(&session, &on_disk, &files)
          && files == 3 && on_disk <= 200u * KIB
          && count_files(directory, ".tfsc", NULL, 0) == 3);
    browser_session_script_disk_stats(&session, &stats);
    CHECK(stats.evictions == 2);
    /* Clearing compiled scripts drops a queued record before it is
       written, as does the browser cache clear. */
    CHECK(browser_session_script_disk_queue(&session, &keys[5], bytes,
                                            sizeof(bytes)));
    CHECK(browser_session_script_disk_clear(&session)
          && browser_session_script_disk_queue_count(&session) == 0);
    CHECK(browser_session_script_disk_queue(&session, &keys[5], bytes,
                                            sizeof(bytes)));
    browser_session_cache_clear(&session);
    CHECK(browser_session_script_disk_queue_count(&session) == 0);
    (void) idle(&session, 1000);
    CHECK(count_files(directory, ".tfsc", NULL, 0) == 0);
    browser_session_destroy(&session);
    CHECK(budget.current == 0);
    script_test_remove_tree(directory);
    return 0;
}

/* The writer takes the RAM table's records before the queue's: what a
   load kept before the queue existed reaches the card first, so a short
   stay or a reclaim before idle work catches up costs only queued
   records. */
static int test_writer_takes_ram_records_first(void)
{
    char directory[600];
    fresh_directory(directory, sizeof(directory));
    Budget budget;
    budget_init(&budget, 8u * MIB);
    BrowserSession session;
    CHECK(browser_session_init(&session, &budget, 64u * KIB)
          && browser_session_script_disk_configure(&session, directory, true,
                                                   0));
    browser_session_module_bytecode_set_limit(&session, 64u * KIB);
    static unsigned char bytes[40u * KIB];
    memset(bytes, 0x33, sizeof(bytes));
    char urls[2][64];
    BrowserScriptBytecodeKey keys[2];
    for (unsigned i = 0; i < 2; i++) {
        snprintf(urls[i], sizeof(urls[i]), "https://site.test/w%u.js", i);
        keys[i] = (BrowserScriptBytecodeKey) {
            .module_name = urls[i], .response_url = urls[i],
            .partition_key = "https://site.test",
            .source = (const unsigned char *) urls[i],
            .source_length = strlen(urls[i])
        };
    }
    uint32_t realm = browser_session_module_bytecode_generation(&session);
    /* Queued first, stored in RAM second: order of arrival is not order
       of writing. */
    CHECK(browser_session_script_disk_queue(&session, &keys[0], bytes,
                                            sizeof(bytes))
          && browser_session_module_bytecode_put(&session, &keys[1], realm,
                                                 bytes, sizeof(bytes)));
    BrowserScriptDiskStats stats;
    unsigned turns = 0;
    do {
        if (!browser_session_script_disk_maintenance(&session)) break;
        browser_session_script_disk_stats(&session, &stats);
    } while (stats.writes == 0 && ++turns < 1000);
    CHECK(stats.writes == 1
          && browser_session_script_disk_queue_count(&session) == 1);
    (void) idle(&session, 1000);
    browser_session_script_disk_stats(&session, &stats);
    CHECK(stats.writes == 2
          && browser_session_script_disk_queue_count(&session) == 0);
    browser_session_destroy(&session);
    CHECK(budget.current == 0);
    script_test_remove_tree(directory);
    return 0;
}

/* A full layout rebuild with less free memory than its workspace reserve
   reclaims the page's optional caches. Records that wait only for the
   writer give way first and alone: when dropping them restores the
   reserve, the page keeps its other caches (here its RAM module record)
   and the queue loses only what the reserve needs, so holding them never
   costs a load what it kept before the queue existed. */
static size_t rebuild_reclaims;

static void count_rebuild_reclaim(void *opaque, bool for_navigation)
{
    if (for_navigation) return;
    (void) opaque;
    rebuild_reclaims++;
}

static int test_full_rebuild_drops_queue_alone(void)
{
    char directory[600];
    fresh_directory(directory, sizeof(directory));
    Budget budget;
    budget_init(&budget, 32u * MIB);
    CHECK(budget_install_lexbor(&budget));
    BrowserSession session;
    NavigationSession navigation;
    CHECK(browser_session_init(&session, &budget, 64u * KIB)
          && browser_session_script_disk_configure(&session, directory, true,
                                                   0));
    browser_session_module_bytecode_set_limit(&session, 1u * MIB);
    CHECK(navigation_init(&navigation, &budget, 2));
    navigation_attach_browser_session(&navigation, &session);
    navigation_enable_scripts(&navigation, 3u * MIB, 1000);
    navigation.relayout_preview_threshold_us = UINT64_MAX;
    static const char html[] =
        "<!doctype html><style>@font-face{font-family:x;src:url(x)}p{color:#123}</style>"
        "<body><p id=a>text</p>";
    uint64_t generation = navigation_begin(&navigation);
    CHECK(navigation_commit_html(&navigation, generation,
                                 "https://site.test/", html,
                                 sizeof(html) - 1u, 480, NULL, NULL, true)
          && navigation_complete_layout_sync(&navigation));
    navigation.reclaim_optional = count_rebuild_reclaim;
    navigation.reclaim_optional_opaque = NULL;

    static unsigned char bytes[512u * KIB];
    memset(bytes, 0x5a, sizeof(bytes));
    char urls[3][64];
    BrowserScriptBytecodeKey keys[3];
    for (unsigned i = 0; i < 3; i++) {
        snprintf(urls[i], sizeof(urls[i]), "https://site.test/r%u.js", i);
        keys[i] = (BrowserScriptBytecodeKey) {
            .module_name = urls[i], .response_url = urls[i],
            .partition_key = "https://site.test",
            .source = (const unsigned char *) urls[i],
            .source_length = strlen(urls[i])
        };
    }
    uint32_t realm = browser_session_module_bytecode_generation(&session);
    CHECK(browser_session_module_bytecode_put(&session, &keys[0], realm,
                                              bytes, 64u * KIB)
          && browser_session_script_disk_queue(&session, &keys[1], bytes,
                                               sizeof(bytes))
          && browser_session_script_disk_queue(&session, &keys[2], bytes,
                                               sizeof(bytes)));
    /* Leave the rebuild a quarter of the queue short of its reserve (the
       relayout's own small allocations come out of the rest): one of the
       two queued records covers it. */
    size_t reserve = budget.limit / 8u;
    if (reserve > 4u * MIB) reserve = 4u * MIB;
    size_t queued = browser_session_script_disk_queue_bytes(&session);
    size_t remaining = budget_remaining(&budget);
    size_t wanted = reserve - queued / 4u;
    CHECK(remaining > wanted);
    void *pad = budget_malloc(&budget, remaining - wanted);
    CHECK(pad != NULL);
    size_t full_before = navigation.performance.full_relayouts;
    rebuild_reclaims = 0;
    CHECK(script_runtime_evaluate_diagnostic(
              navigation.page.runtime,
              "document.querySelector('style').remove()",
              "<rebuild>", &navigation.page.script_result)
          && script_runtime_consume_relayout(navigation.page.runtime)
          && navigation_relayout(&navigation));
    bool full = navigation.performance.full_relayouts > full_before;
    size_t entries = browser_session_module_bytecode_entries(&session);
    size_t left = browser_session_script_disk_queue_count(&session);
    budget_free(&budget, pad);
    if (!full || rebuild_reclaims != 0 || entries != 1 || left != 1)
        fprintf(stderr, "full rebuild: full=%d reclaims=%zu module-entries=%zu "
                "queued=%zu\n", full ? 1 : 0, rebuild_reclaims, entries, left);
    CHECK(full && rebuild_reclaims == 0 && entries == 1 && left == 1);
    navigation_destroy(&navigation);
    browser_session_destroy(&session);
    CHECK(budget.current == 0 && budget_uninstall_lexbor(&budget));
    script_test_remove_tree(directory);
    return 0;
}

int main(void)
{
    if (!make_scratch_root()) {
        fprintf(stderr, "no scratch directory\n");
        return 1;
    }
    int failed = 0;
    failed |= test_device_paths_refused();
    puts("script disk cache: device paths refused");
    failed |= test_off_writes_nothing();
    puts("script disk cache: off writes nothing");
    failed |= test_idle_write_and_restart_restore();
    puts("script disk cache: idle write, restart restore");
    failed |= test_abi_mismatch_and_damage_fall_back();
    puts("script disk cache: ABI mismatch and damage fall back");
    failed |= test_sweep_removes_foreign_files();
    puts("script disk cache: sweep");
    failed |= test_no_store_and_captive_never_written();
    puts("script disk cache: no-store and captive");
    failed |= test_clears_remove_files();
    puts("script disk cache: clears");
    failed |= test_site_clear_reaches_queue_and_read_only_tier();
    puts("script disk cache: site clear, queued stores and read-only tier");
    failed |= test_ceiling_and_lru();
    failed |= test_sliced_restore_retries_cancel();
    puts("script disk cache: sliced restore retries cancellation");
    failed |= test_index_and_pack_budget_refusals_retry();
    puts("script disk cache: index and pack Budget refusals retry");
    failed |= test_index_write_budget_refusal_retries();
    puts("script disk cache: index write Budget refusal retries");
    failed |= test_restore_io_failure_is_generation_bounded();
    puts("script disk cache: I/O failure reads once per generation");
    failed |= test_backup_index_survives_primary_refusal();
    puts("script disk cache: valid backup survives primary Budget refusal");
    failed |= test_index_rename_failure_keeps_temporary();
    puts("script disk cache: index rename failure keeps the temporary copy");
    failed |= test_pack_rename_failure_drops_entry();
    puts("script disk cache: pack rename failure drops its index entry");
    puts("script disk cache: ceiling and LRU");
    failed |= test_oversized_record_stays_in_ram();
    puts("script disk cache: oversized record stays in RAM");
    failed |= test_modules_restore_after_restart();
    puts("script disk cache: modules");
    failed |= test_modules_past_ram_ceiling_restore_after_restart();
    puts("script disk cache: modules past the RAM ceiling, changed source");
    failed |= test_module_cycle_and_dynamic_import_restore();
    puts("script disk cache: module cycle and dynamic import()");
    failed |= test_full_queue_with_tier_writing_stores_oldest();
    puts("script disk cache: a full store queue with the tier writing");
    failed |= test_module_queue_pressure_and_eviction();
    puts("script disk cache: write queue pressure, eviction and ceiling");
    failed |= test_writer_takes_ram_records_first();
    puts("script disk cache: the writer takes RAM records first");
    failed |= test_full_rebuild_drops_queue_alone();
    puts("script disk cache: a full layout rebuild drops the queue alone");
    script_test_remove_tree(scratch_root);
    if (failed) {
        fprintf(stderr, "script disk cache: FAIL\n");
        return 1;
    }
    puts("script disk cache: PASS");
    return 0;
}

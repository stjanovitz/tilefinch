#include "tilefinch/browser_profile.h"
#include "tilefinch/youtube_preferences.h"
#include "tilefinch/browser_policy.h"
#include "tilefinch/youtube_adapter.h"

#include <stdio.h>
#include <sys/stat.h>
#include <string.h>
#include <unistd.h>

#define CHECK(value) do { \
    if (!(value)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #value); \
        return 1; \
    } \
} while (0)

static bool file_present(const char *path)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) return false;
    fclose(file);
    return true;
}

static bool file_contains(const char *path, const char *needle)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL || needle == NULL) return false;
    char buffer[512];
    bool found = false;
    while (fgets(buffer, sizeof(buffer), file) != NULL)
        if (strstr(buffer, needle) != NULL) { found = true; break; }
    fclose(file);
    return found;
}

static bool seal_profile(const char *path)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) return false;
    uint32_t checksum = UINT32_C(2166136261);
    size_t length = 0;
    unsigned char buffer[512];
    bool ok = true;
    for (;;) {
        size_t got = fread(buffer, 1, sizeof(buffer), file);
        for (size_t i = 0; i < got; i++) {
            checksum ^= buffer[i];
            checksum *= UINT32_C(16777619);
        }
        length += got;
        if (got != sizeof(buffer)) {
            if (ferror(file)) ok = false;
            break;
        }
    }
    if (fclose(file) != 0) ok = false;
    if (!ok) return false;
    file = fopen(path, "ab");
    if (file == NULL) return false;
    ok = fprintf(file, "END\t%zu\t%08X\n", length,
                 (unsigned) checksum) > 0;
    if (fclose(file) != 0) ok = false;
    return ok;
}

static int test_recovery_policy(TilefinchSettings *profile, const char *path)
{
    BrowserDeviceProfile device;
    browser_device_profile_psp3000(&device);
    BrowserConfig config;
    browser_config_init(&config, &device);
    CHECK(browser_config_apply_psp_app_defaults(&config));
    char error[256], url[128];
    BrowserEngine *engine = browser_engine_create(&config, error, sizeof(error));
    const char html[] = "<p>Reading</p>";
    const char page[] = "https://example.test/story";
    const char fragment[] = "https://example.test/story#more";
    CHECK(engine && browser_engine_commit_html(engine, page, html, sizeof(html)-1, true));
    BrowserRecoveryTracker tracker = {0};
    bool prior = tilefinch_settings_restore_last_page(profile);
    tilefinch_settings_set_restore_last_page(profile, true);
    browser_recovery_observe(&tracker, engine, 0);
    NavigationSession *nav = browser_engine_navigation(engine);
    uint64_t id = browser_engine_document_id(engine);
    uint64_t attempt = navigation_begin(nav);
    navigation_cancel(nav, attempt);
    CHECK(id && browser_engine_document_entry(engine, url, sizeof(url)) == id
          && !strcmp(url, page));
    CHECK(!browser_engine_document_entry(engine, url, 2) && !url[0]);
    CHECK(!browser_recovery_poll(&tracker, profile, path, engine, 100)
          && !tracker.dirty);
    CHECK(navigation_commit_same_document_url(nav, fragment));
    CHECK(browser_engine_document_id(engine) == id);
    CHECK(!browser_recovery_poll(&tracker, profile, path, engine, 200)
          && tracker.dirty);
    CHECK(!browser_recovery_poll(&tracker, profile, path, engine, 2000199)
          && !file_present(path));
    /* A failure consumes one attempt, not one attempt per frame. */
    CHECK(!browser_recovery_poll(&tracker, profile, "", engine, 2000200)
          && tracker.dirty && tracker.last_attempt_us == 2000200);
    CHECK(!browser_recovery_poll(&tracker, profile, path, engine, 32000199)
          && !file_present(path));
    CHECK(browser_recovery_poll(&tracker, profile, path, engine, 32000200));
    TilefinchRecoveryCheckpoint checkpoint;
    CHECK(browser_recovery_load(path, &checkpoint) && !strcmp(checkpoint.url, fragment));
    BrowserBasicDefault basic = {0};
    CHECK(browser_basic_default_presented(&basic, page, id)
          && browser_basic_default_page_current(&basic, browser_engine_document_id(engine)));
    CHECK(browser_engine_commit_html(engine, fragment, html, sizeof(html)-1, true));
    CHECK(!browser_basic_default_page_current(&basic, browser_engine_document_id(engine)));
    CHECK(!browser_recovery_poll(&tracker, profile, path, engine, 33000000)
          && tracker.dirty);
    tilefinch_settings_set_restore_last_page(profile, false);
    CHECK(browser_recovery_clear(path));
    CHECK(!browser_recovery_poll(&tracker, profile, path, engine, 70000000)
          && !tracker.dirty && !file_present(path));
    /* Portal pages never displace normal recovery, even on the idle path. */
    tilefinch_settings_set_restore_last_page(profile, true);
    BrowserSession *session = browser_engine_session(engine);
    const char portal[] = "http://portal.example/sign-in";
    CHECK(browser_session_captive_portal_begin(session, portal));
    CHECK(browser_engine_commit_html(engine, portal, html, sizeof(html)-1, true));
    CHECK(!browser_recovery_poll(&tracker, profile, path, engine, 71000000));
    CHECK(!browser_recovery_poll(&tracker, profile, path, engine, 74000000)
          && !browser_recovery_record_current(profile, path, engine)
          && !file_present(path));
    browser_session_captive_portal_end(session);
    tilefinch_settings_set_restore_last_page(profile, prior);
    browser_engine_destroy(engine);
    return 0;
}

/* The save accumulates the END footer while writing (it no longer reads
   the file back), and reports a fingerprint of the body it wrote that
   browser_profile_fingerprint reproduces without touching a file. */
static int test_save_fingerprint(void)
{
    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);
    TilefinchSettings *profile = browser_profile_create(&budget);
    CHECK(profile != NULL);
    tilefinch_settings_set_history_enabled(profile, true);
    tilefinch_settings_set_content_blocker_paywall_scripts(profile, true);
    tilefinch_settings_set_tab_hibernation_enabled(profile, true);
    tilefinch_settings_set_tls_session_persistence(profile, false);
    tilefinch_settings_set_custom_ca_bundle(profile, true);
    tilefinch_settings_set_save_diagnostic_reports(profile, true);
    tilefinch_settings_set_youtube_topics(profile, false);
    tilefinch_settings_set_wifi_diagnostics(profile, true);
    tilefinch_settings_set_youtube_channel_banners(profile, false);
    tilefinch_settings_set_keep_compiled_scripts(profile, true);
    tilefinch_settings_set_site_storage_offers(profile, false);
    tilefinch_settings_set_save_playback_positions(profile, false);
    char url[64];
    for (unsigned i = 0; i < 120u; i++) {
        snprintf(url, sizeof(url), "https://example.test/%u?a=b c", i);
        CHECK(tilefinch_settings_record_history(profile, url, "Title\twith tab"));
    }
    CHECK(tilefinch_settings_add_bookmark(
        profile, "https://example.test/mark", "Mark"));
    char path[128];
    snprintf(path, sizeof(path), "/tmp/tilefinch-profile-fingerprint-%ld.cfg",
             (long) getpid());
    TilefinchSettingsFingerprint written, computed;
    CHECK(browser_profile_save_fingerprinted(profile, path, &written));
    CHECK(written.length != 0);
    CHECK(browser_profile_fingerprint(profile, &computed));
    CHECK(computed.hash == written.hash && computed.length == written.length);

    /* The footer names the body's length and FNV-1a 32 and ends the file. */
    static unsigned char bytes[64u * 1024u];
    FILE *file = fopen(path, "rb");
    CHECK(file != NULL);
    size_t total = fread(bytes, 1, sizeof(bytes), file);
    fclose(file);
    CHECK(total > written.length && total < sizeof(bytes));
    bytes[total] = '\0';
    CHECK(strstr((const char *) bytes, "\nBLOCKPAY\t1\nTABS\t1\n")
          && strstr((const char *) bytes,
              "\nTLSSESS\t0\nDIAG\t1\nDISCOVERY\t0\nWIFIDIAG\t1\n"
              "YTRESULTS\t1\nYTBANNER\t1\nPAGEZOOM\t")
          && strstr((const char *) bytes, "\nSCRIPTCACHE\t1\nJSDEFAULT\t")
          && strstr((const char *) bytes, "\nSTORE\t0\n")
          && strstr((const char *) bytes, "\nRESUME\t0\nEND\t"));
    uint32_t checksum = UINT32_C(2166136261);
    for (size_t i = 0; i < written.length; i++) {
        checksum ^= bytes[i];
        checksum *= UINT32_C(16777619);
    }
    char footer[64];
    int footer_length = snprintf(footer, sizeof(footer), "END\t%zu\t%08X\n",
                                 written.length, (unsigned) checksum);
    CHECK(footer_length > 0
          && total == written.length + (size_t) footer_length
          && memcmp(bytes + written.length, footer,
                    (size_t) footer_length) == 0);
    TilefinchSettings *loaded = browser_profile_create(&budget);
    CHECK(loaded != NULL && tilefinch_settings_load(loaded, path));
    CHECK(tilefinch_settings_history_count(loaded)
          == BROWSER_PROFILE_HISTORY_LIMIT);
    CHECK(browser_profile_fingerprint(loaded, &computed));
    CHECK(computed.hash == written.hash && computed.length == written.length);

    /* A durable change changes the fingerprint; undoing it restores it. */
    tilefinch_settings_set_ui_scale(profile, 2);
    CHECK(browser_profile_fingerprint(profile, &computed));
    CHECK(computed.hash != written.hash || computed.length != written.length);
    tilefinch_settings_set_ui_scale(profile, 1);
    CHECK(browser_profile_fingerprint(profile, &computed));
    CHECK(computed.hash == written.hash && computed.length == written.length);
    char other[160];
    snprintf(other, sizeof(other), "%s.bak", path);
    (void) remove(other);
    CHECK(remove(path) == 0);
    browser_profile_destroy(loaded);
    browser_profile_destroy(profile);
    CHECK(budget.current == 0);
    return 0;
}

static int test_boolean_record_compatibility(void)
{
    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);
    TilefinchSettings *profile = browser_profile_create(&budget);
    CHECK(profile != NULL);
    char path[128];
    snprintf(path, sizeof(path), "/tmp/tilefinch-profile-booleans-%ld.cfg",
             (long) getpid());
    FILE *file = fopen(path, "wb");
    CHECK(file != NULL
          && fputs("TILEFINCH_PROFILE\t1\n"
                   "TABS\t2legacy\nTLSSESS\t+1\nBLOCKPAY\t02\n"
                   "DIAG\t1\textra\nDIAG\t01\n"
                   "DISCOVERY\t0\nDISCOVERY\t\n"
                   "WIFIDIAG\t1\nWIFIDIAG\t1junk\n"
                   "YTBANNER\t1\nYTBANNER\t0junk\n"
                   "SCRIPTCACHE\t1\nSCRIPTCACHE\t2\n"
                   "STORE\t0legacy\nRESUME\t1\nRESUME\t01\n"
                   "SCREENTIMEOUT\t1\nSCREENTIMEOUT\t2junk\nSCREENTIMEOUT\t3\n"
                   "FUTURE\t1\n", file) >= 0
          && fclose(file) == 0 && seal_profile(path)
          && tilefinch_settings_load(profile, path));
    CHECK(tilefinch_settings_tab_hibernation_enabled(profile)
          && tilefinch_settings_tls_session_persistence(profile)
          && tilefinch_settings_content_blocker_paywall_scripts(profile)
          && tilefinch_settings_save_diagnostic_reports(profile)
          && !tilefinch_settings_youtube_topics(profile)
          && tilefinch_settings_wifi_diagnostics(profile)
          && !tilefinch_settings_youtube_channel_banners(profile)
          && tilefinch_settings_keep_compiled_scripts(profile)
          && !tilefinch_settings_site_storage_offers(profile)
          && tilefinch_settings_screen_timeout(profile) == BROWSER_SCREEN_TIMEOUT_SYSTEM
          && !tilefinch_settings_save_playback_positions(profile));
    CHECK(remove(path) == 0);
    browser_profile_destroy(profile);
    CHECK(budget.current == 0);
    return 0;
}

static int test_javascript_site_defaults(void)
{
    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);
    TilefinchSettings *profile = browser_profile_create(&budget);
    TilefinchSettings *loaded = browser_profile_create(&budget);
    char path[128];
    snprintf(path, sizeof(path), "/tmp/tilefinch-js-default-%ld.cfg", (long) getpid());
    CHECK(profile != NULL && loaded != NULL);
    CHECK(!tilefinch_settings_javascript_allowed_for_url(profile,
              "https://en.wikipedia.org/wiki/Main_Page")
          && !tilefinch_settings_site_javascript_enabled(profile,
              "https://FR.WIKIPEDIA.ORG/wiki/Test")
          && !tilefinch_settings_site_javascript_enabled(NULL, "https://wikipedia.org/")
          && tilefinch_settings_site_javascript_enabled(profile, "https://notwikipedia.org/")
          && tilefinch_settings_site_javascript_enabled(profile, "https://wikipedia.org.evil.test/"));
    CHECK(tilefinch_settings_set_site_javascript_enabled(profile,
              "https://en.wikipedia.org/", true)
          && tilefinch_settings_javascript_allowed_for_url(profile,
              "https://fr.wikipedia.org/")
          && !tilefinch_settings_set_site_javascript_enabled(profile,
              "https://wikipedia.org/", true)
          && tilefinch_settings_save(profile, path)
          && tilefinch_settings_load(loaded, path)
          && tilefinch_settings_javascript_allowed_for_url(loaded,
              "https://www.wikipedia.org/"));
    tilefinch_settings_set_javascript_enabled(loaded, false);
    CHECK(!tilefinch_settings_javascript_allowed_for_url(loaded, "https://wikipedia.org/"));
    tilefinch_settings_set_javascript_enabled(loaded, true);
    CHECK(tilefinch_settings_reset_site_permissions(loaded, "https://en.wikipedia.org/")
          && !tilefinch_settings_site_javascript_enabled(loaded, "https://wikipedia.org/")
          && tilefinch_settings_set_site_javascript_enabled(loaded, "https://wikipedia.org/", true)
          && tilefinch_settings_set_site_javascript_enabled(loaded, "https://wikipedia.org/", false)
          && tilefinch_settings_save(loaded, path)
          && tilefinch_settings_load(profile, path)
          && !tilefinch_settings_site_javascript_enabled(profile, "https://wikipedia.org/"));
    FILE *legacy = fopen(path, "wb");
    CHECK(legacy != NULL
          && fputs("TILEFINCH_PROFILE\t1\nJSDEFAULT\t1\nJSD\twikipedia.org\n", legacy) >= 0
          && fclose(legacy) == 0 && seal_profile(path)
          && tilefinch_settings_load(profile, path)
          && !tilefinch_settings_site_javascript_enabled(profile, "https://en.wikipedia.org/")
          && tilefinch_settings_set_site_javascript_enabled(profile, "https://en.wikipedia.org/", true)
          && tilefinch_settings_site_javascript_enabled(profile, "https://en.wikipedia.org/"));
    /* A profile carrying only the Heavy pages mode (as a device test
       stages one) loads it; an unknown mode keeps the Ask default. */
    FILE *heavy = fopen(path, "wb");
    CHECK(heavy != NULL
          && fputs("TILEFINCH_PROFILE\t1\nHEAVY\t1\n", heavy) >= 0
          && fclose(heavy) == 0 && seal_profile(path)
          && tilefinch_settings_load(profile, path)
          && tilefinch_settings_heavy_pages_mode(profile)
                 == BROWSER_HEAVY_PAGES_RUN);
    heavy = fopen(path, "wb");
    CHECK(heavy != NULL
          && fputs("TILEFINCH_PROFILE\t1\nHEAVY\t7\n", heavy) >= 0
          && fclose(heavy) == 0 && seal_profile(path)
          && tilefinch_settings_load(loaded, path)
          && tilefinch_settings_heavy_pages_mode(loaded)
                 == BROWSER_HEAVY_PAGES_ASK);
    static const char *invalid[] = {"2", "-1", "1junk", "4294967295"};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        FILE *file = fopen(path, "wb");
        CHECK(file != NULL
              && fprintf(file, "TILEFINCH_PROFILE\t1\nJSDEFAULT\t%s\n", invalid[i]) > 0
              && fclose(file) == 0 && seal_profile(path)
              && tilefinch_settings_load(profile, path)
              && !tilefinch_settings_site_javascript_enabled(profile, "https://wikipedia.org/"));
    }
    browser_profile_destroy(loaded);
    browser_profile_destroy(profile);
    unlink(path);
    CHECK(budget.current == 0);
    return 0;
}

static bool glyph_language_roundtrips(BrowserGlyphLanguage language)
{
    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);
    TilefinchSettings *written = browser_profile_create(&budget);
    TilefinchSettings *loaded = NULL;
    char path[128];
    snprintf(path, sizeof(path), "/tmp/tilefinch-glyph-language-%ld-%u.cfg",
             (long) getpid(), (unsigned) language);
    bool ok = written != NULL;
    if (ok) {
        tilefinch_settings_set_glyph_language(written, language);
        ok = tilefinch_settings_glyph_language(written) == language
            && tilefinch_settings_save(written, path);
    }
    if (ok) {
        loaded = browser_profile_create(&budget);
        ok = loaded != NULL && tilefinch_settings_load(loaded, path)
            && tilefinch_settings_glyph_language(loaded) == language;
    }
    browser_profile_destroy(loaded);
    browser_profile_destroy(written);
    (void) remove(path);
    return ok && budget.current == 0;
}

static int test_site_storage_choices(void)
{
    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);
    TilefinchSettings *profile = browser_profile_create(&budget);
    TilefinchSettings *loaded = browser_profile_create(&budget);
    char path[128];
    snprintf(path, sizeof(path), "/tmp/tilefinch-site-storage-%ld.cfg",
             (long) getpid());
    /* By default nothing a page stores is written at exit: the RAM
       snapshot is opt-in and every site is Ask. */
    CHECK(profile != NULL && loaded != NULL
          && tilefinch_settings_site_storage_offers(profile)
          && tilefinch_settings_site_storage_count(profile) == 0
          && !tilefinch_settings_persist_local_storage(profile));
    /* Choices are per origin: scheme and port matter, paths do not. */
    CHECK(tilefinch_settings_set_site_storage_policy(
              profile, "https://game.test/play", BROWSER_SITE_STORAGE_STICK)
          && tilefinch_settings_set_site_storage_policy(
                 profile, "https://news.test:8443/",
                 BROWSER_SITE_STORAGE_MEMORY_ONLY)
          && tilefinch_settings_site_storage_policy(
                 profile, "https://game.test/other")
                 == BROWSER_SITE_STORAGE_STICK
          && tilefinch_settings_site_storage_policy(
                 profile, "http://game.test/") == BROWSER_SITE_STORAGE_ASK
          && !tilefinch_settings_set_site_storage_policy(
                 profile, "not a url", BROWSER_SITE_STORAGE_STICK));
    tilefinch_settings_set_site_storage_offers(profile, false);
    CHECK(tilefinch_settings_save(profile, path)
          && tilefinch_settings_load(loaded, path)
          && !tilefinch_settings_site_storage_offers(loaded)
          && tilefinch_settings_site_storage_count(loaded) == 2
          && tilefinch_settings_site_storage_policy(
                 loaded, "https://news.test:8443/x")
                 == BROWSER_SITE_STORAGE_MEMORY_ONLY);
    const char *origin = NULL;
    BrowserSiteStoragePolicy policy = BROWSER_SITE_STORAGE_ASK;
    CHECK(tilefinch_settings_site_storage_entry(loaded, 0, &origin, &policy)
          && strcmp(origin, "https://game.test") == 0
          && policy == BROWSER_SITE_STORAGE_STICK);
    /* ASK is the default and removes the entry; the table is bounded. */
    CHECK(tilefinch_settings_set_site_storage_policy(
              loaded, "https://game.test/", BROWSER_SITE_STORAGE_ASK)
          && tilefinch_settings_site_storage_count(loaded) == 1);
    for (unsigned at = 0; at < BROWSER_PROFILE_STORAGE_SITE_LIMIT - 1u;
         at++) {
        char url[64];
        snprintf(url, sizeof(url), "https://site-%u.test/", at);
        CHECK(tilefinch_settings_set_site_storage_policy(
            loaded, url, BROWSER_SITE_STORAGE_STICK));
    }
    CHECK(!tilefinch_settings_set_site_storage_policy(
              loaded, "https://one-more.test/", BROWSER_SITE_STORAGE_STICK)
          && tilefinch_settings_set_site_storage_policy(
                 loaded, "https://site-0.test/",
                 BROWSER_SITE_STORAGE_MEMORY_ONLY));
    /* A record with a policy that is not stored (ASK) is ignored. */
    FILE *file = fopen(path, "wb");
    CHECK(file != NULL
          && fputs("TILEFINCH_PROFILE\t1\nSS\thttps%3A%2F%2Fa.test\t0\n"
                   "SS\thttps%3A%2F%2Fb.test\t1\n", file) >= 0
          && fclose(file) == 0 && seal_profile(path)
          && tilefinch_settings_load(profile, path)
          && tilefinch_settings_site_storage_count(profile) == 1
          && tilefinch_settings_site_storage_offers(profile));
    remove(path);
    browser_profile_destroy(profile);
    browser_profile_destroy(loaded);
    return 0;
}

static int test_home_choices(void)
{
    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);
    TilefinchSettings *p = browser_profile_create(&budget);
    CHECK(p && tilefinch_settings_quick_search(p, false) == QUICK_SEARCH_PROVIDER
          && tilefinch_settings_quick_search(p, true) == QUICK_SEARCH_WIKIPEDIA);
    tilefinch_settings_set_quick_search(p, false, QUICK_SEARCH_DEFAULT);
    tilefinch_settings_set_quick_search(p, true, QUICK_SEARCH_OFF);
    tilefinch_settings_set_quick_search(p, true, QUICK_SEARCH_COUNT);
    tilefinch_settings_set_search_engine(p, BROWSER_SEARCH_BING);
    tilefinch_settings_set_search_engine(p, BROWSER_SEARCH_CUSTOM);
    CHECK(tilefinch_settings_search_engine(p) == BROWSER_SEARCH_BING);
    const char *tpl = "https://find.test/?term=%s&source=a%20b";
    CHECK(tilefinch_settings_set_search_url(p, tpl));
    CHECK(!tilefinch_settings_set_search_url(p, "https://find.test/"));
    CHECK(!tilefinch_settings_set_search_url(p, NULL));
    CHECK(!strcmp(tilefinch_settings_search_url(p), tpl)
          && tilefinch_settings_search_engine(p) == BROWSER_SEARCH_CUSTOM);
    CHECK(tilefinch_settings_add_bookmark(p, "https://example.test/a", "Alpha")
          && tilefinch_settings_set_home_slot(p, 0, 1)
          && tilefinch_settings_add_bookmark(p, "https://example.test/b", "Beta")
          && tilefinch_settings_set_home_slot(p, 0, 2)
          && tilefinch_settings_edit_bookmark(p, 0, NULL, "News")
          && tilefinch_settings_add_bookmark(p, "https://example.test/c", "Gamma"));
    uint8_t order[BROWSER_PROFILE_BOOKMARK_LIMIT];
    CHECK(tilefinch_settings_home_order(p, order) == 2 && order[0] == 2 && order[1] == 1);
    CHECK(tilefinch_settings_set_home_slot(p, 1, 1) && tilefinch_settings_home_slot(p, 2) == 2);
    CHECK(!tilefinch_settings_set_home_slot(p, 0, 7) && !tilefinch_settings_set_home_slot(p, 3, 1));
    CHECK(tilefinch_settings_add_bookmark(p, "https://example.test/a", "Alpha 2"));
    char path[128];
    snprintf(path, sizeof(path), "/tmp/tilefinch-home-%ld.cfg", (long)getpid());
    CHECK(tilefinch_settings_save(p, path));
    browser_profile_destroy(p);
    p = browser_profile_create(&budget);
    CHECK(p && tilefinch_settings_load(p, path));
    CHECK(tilefinch_settings_search_engine(p) == BROWSER_SEARCH_CUSTOM
          && !strcmp(tilefinch_settings_search_url(p), tpl));
    tilefinch_settings_set_search_engine(p, BROWSER_SEARCH_GOOGLE);
    CHECK(tilefinch_settings_save(p, path) && tilefinch_settings_load(p, path)
          && tilefinch_settings_search_engine(p) == BROWSER_SEARCH_GOOGLE
          && !strcmp(tilefinch_settings_search_url(p), tpl));
    tilefinch_settings_set_search_engine(p, BROWSER_SEARCH_BING);
    tilefinch_settings_set_search_engine(p, BROWSER_SEARCH_CUSTOM);
    CHECK(tilefinch_settings_search_engine(p) == BROWSER_SEARCH_CUSTOM);
    CHECK(tilefinch_settings_set_search_url(p, "") && !*tilefinch_settings_search_url(p));
    CHECK(tilefinch_settings_save(p, path) && tilefinch_settings_load(p, path)
          && !*tilefinch_settings_search_url(p));
    unlink(path);
    CHECK(tilefinch_settings_quick_search(p, false) == QUICK_SEARCH_DEFAULT
          && tilefinch_settings_quick_search(p, true) == QUICK_SEARCH_OFF
          && tilefinch_settings_search_engine(p) == BROWSER_SEARCH_BING);
    CHECK(tilefinch_settings_home_order(p, order) == 2 && order[0] == 2 && order[1] == 0
          && !strcmp(tilefinch_settings_bookmark_group(p, 2), "News"));
    char *html = NULL;
    size_t length = 0;
    CHECK(browser_profile_build_homepage(p, &html, &length));
    CHECK(strstr(html, "Beta") && strstr(html, "Alpha 2") && strstr(html, "Gamma")
          && strstr(html, "Beta") < strstr(html, "Alpha 2")
          && strstr(html, "Alpha 2") < strstr(html, "Gamma"));
    budget_free(&budget, html);
    CHECK(tilefinch_settings_remove_bookmark(p, "https://example.test/a")
          && tilefinch_settings_home_order(p, order) == 1 && order[0] == 1);
    CHECK(tilefinch_settings_set_home_slot(p, 0, 1) && !tilefinch_settings_home_slot(p, 1));
    CHECK(tilefinch_settings_set_home_slot(p, 0, 0)
          && tilefinch_settings_home_order(p, order) == 2 && order[0] == 0);
    browser_profile_destroy(p);
    CHECK(!budget.current);
    return 0;
}

int main(void)
{
    CHECK(test_home_choices() == 0);
    CHECK(test_save_fingerprint() == 0);
    CHECK(test_boolean_record_compatibility() == 0);
    CHECK(test_javascript_site_defaults() == 0);
    CHECK(test_site_storage_choices() == 0);
    CHECK(BROWSER_GLYPH_LANGUAGE_EMBEDDED == 0
          && BROWSER_GLYPH_LANGUAGE_JAPANESE == 1
          && BROWSER_GLYPH_LANGUAGE_CHINESE_SIMPLIFIED == 2
          && BROWSER_GLYPH_LANGUAGE_CHINESE_TRADITIONAL == 3
          && BROWSER_GLYPH_LANGUAGE_KOREAN == 4
          && BROWSER_GLYPH_LANGUAGE_CYRILLIC == 5
          && BROWSER_GLYPH_LANGUAGE_LATIN_EXTENDED == 6
          && BROWSER_GLYPH_LANGUAGE_ARABIC == 7
          && BROWSER_GLYPH_LANGUAGE_HEBREW == 8
          && BROWSER_GLYPH_LANGUAGE_DEVANAGARI == 9
          && BROWSER_GLYPH_LANGUAGE_BENGALI_ASSAMESE == 10
          && BROWSER_GLYPH_LANGUAGE_COUNT == 11);
    CHECK(glyph_language_roundtrips(BROWSER_GLYPH_LANGUAGE_CYRILLIC)
          && glyph_language_roundtrips(
                 BROWSER_GLYPH_LANGUAGE_LATIN_EXTENDED)
          && glyph_language_roundtrips(BROWSER_GLYPH_LANGUAGE_ARABIC)
          && glyph_language_roundtrips(BROWSER_GLYPH_LANGUAGE_HEBREW)
          && glyph_language_roundtrips(BROWSER_GLYPH_LANGUAGE_DEVANAGARI)
          && glyph_language_roundtrips(BROWSER_GLYPH_LANGUAGE_BENGALI_ASSAMESE));
    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);
    TilefinchSettings *profile = browser_profile_create(&budget);
    CHECK(profile != NULL);
    CHECK(tilefinch_settings_ui_scale(profile) == 1
          && tilefinch_settings_page_font_percent(profile) == 100
          && tilefinch_settings_page_zoom_percent(profile) == 100
          && !tilefinch_settings_history_enabled(profile)
          && !tilefinch_settings_restore_last_page(profile)
          && !tilefinch_settings_tab_hibernation_enabled(profile)
          && !tilefinch_settings_custom_homepage_enabled(profile)
          && !tilefinch_settings_experimental_voice_input(profile)
          && !tilefinch_settings_adaptive_voice_memory(profile)
          && tilefinch_settings_analog_cursor_enabled(profile)
          && tilefinch_settings_persistent_cache_mb(profile) == 0
          && tilefinch_settings_live_cache_kib(profile) == 512
          && !tilefinch_settings_persist_local_storage(profile)
          && tilefinch_settings_tls_session_persistence(profile)
          && !tilefinch_settings_custom_ca_bundle(profile)
          && !tilefinch_settings_save_diagnostic_reports(profile)
          && tilefinch_settings_screen_timeout(profile) == BROWSER_SCREEN_TIMEOUT_SMART
          && !tilefinch_settings_wifi_diagnostics(profile)
          && tilefinch_settings_youtube_topics(profile)
          && tilefinch_settings_javascript_enabled(profile)
          && tilefinch_settings_site_javascript_enabled(
                 profile, "https://problem.example/page")
          && tilefinch_settings_javascript_allowed_for_url(
                 profile, "https://problem.example/page")
          && tilefinch_settings_site_data_allowed(profile)
          && !tilefinch_settings_third_party_cookie_site_allowed(
                 profile, "https://compat.example/")
          && tilefinch_settings_cookie_banner_hidden(
                 profile, "https://news.example/")
          && tilefinch_settings_search_engine(profile)
                 == BROWSER_SEARCH_DUCKDUCKGO
          && tilefinch_settings_color_mode(profile)
                 == BROWSER_COLOR_MODE_AUTO
          && tilefinch_settings_chrome_theme(profile)
                 == BROWSER_CHROME_THEME_FINCH);
    CHECK(tilefinch_settings_youtube_quality(profile)
                 == BROWSER_YOUTUBE_QUALITY_360P
          && tilefinch_settings_youtube_compact_results(profile)
          && tilefinch_settings_youtube_channel_banners(profile)
          && !tilefinch_settings_youtube_audio_only(profile)
          && tilefinch_settings_video_language(profile)
                 == BROWSER_VIDEO_LANGUAGE_SYSTEM
          && tilefinch_settings_subtitle_language(profile)
                 == BROWSER_SUBTITLE_LANGUAGE_SYSTEM
          && tilefinch_settings_alternate_language(profile)
                 == BROWSER_ALTERNATE_LANGUAGE_NONE
          && tilefinch_settings_subtitle_background(profile)
                 == BROWSER_SUBTITLE_BACKGROUND_SHADOW
          && strcmp(tilefinch_settings_subtitle_language_tag(
                        BROWSER_SUBTITLE_LANGUAGE_SYSTEM, NULL, NULL),
                    "en") == 0
          && tilefinch_settings_subtitle_language_tag(
                 BROWSER_SUBTITLE_LANGUAGE_SAME_AS_AUDIO,
                 "ja-JP", NULL) == NULL
          && tilefinch_settings_alternate_language_tag(
                 BROWSER_ALTERNATE_LANGUAGE_NONE) == NULL
          && strcmp(tilefinch_settings_video_language_tag(
                        tilefinch_settings_video_language(profile), "ja-JP"),
                    "ja-JP") == 0
          && tilefinch_settings_video_scaling(profile)
                 == BROWSER_VIDEO_SCALING_SMOOTH
          && tilefinch_settings_video_startup_buffering(profile)
          && !tilefinch_settings_resume_offline_downloads(profile)
          && tilefinch_settings_text_entry_mode(profile)
                 == BROWSER_TEXT_ENTRY_OSK
          && tilefinch_settings_gamepad_face_mapping(profile)
                 == TILEFINCH_GAMEPAD_FACE_X_PRIMARY
          && tilefinch_settings_content_blocker_mode(profile)
                 == CONTENT_BLOCKER_BASIC
          && tilefinch_settings_content_blocker_cosmetic_hiding(profile)
          && !tilefinch_settings_content_blocker_paywall_scripts(profile)
          && tilefinch_settings_content_blocker_total_blocked(profile) == 0
          && tilefinch_settings_reader_font(profile)
                 == BROWSER_READER_FONT_SANS
          && tilefinch_settings_web_font_mode(profile) == WEB_FONTS_SMART
          && !tilefinch_settings_remember_reader_site_scale(profile)
          && !tilefinch_settings_reader_auto_mode(profile)
          && tilefinch_settings_basic_fallback_mode(profile)
                 == BROWSER_BASIC_FALLBACK_AUTOMATIC
          && tilefinch_settings_reader_site_count(profile) == 0
          && tilefinch_settings_update_check_enabled(profile)
          && tilefinch_settings_update_channel(profile)
                 == BROWSER_UPDATE_CHANNEL_STABLE
          && tilefinch_settings_glyph_language(profile)
                 == BROWSER_GLYPH_LANGUAGE_EMBEDDED
          && !tilefinch_settings_color_emoji(profile)
          && tilefinch_settings_update_check_last_unix(profile) == 0
          && tilefinch_settings_update_check_available_sequence(profile) == 0
          && tilefinch_settings_content_blocker_allowed_site_count(profile)
                 == 0);
    CHECK(!tilefinch_settings_record_history(
        profile, "https://off.test/", "off"));
    tilefinch_settings_set_ui_scale(profile, 2);
    tilefinch_settings_set_page_font_percent(profile, 125);
    tilefinch_settings_set_page_zoom_percent(profile, 66);
    CHECK(tilefinch_settings_page_zoom_percent(profile) == 100);
    tilefinch_settings_set_page_zoom_percent(profile, 75);
    tilefinch_settings_set_history_enabled(profile, true);
    CHECK(!tilefinch_settings_save_playback_positions(profile));
    CHECK(!tilefinch_settings_record_resume(
        profile, "TFTEST00001", UINT64_C(8000000), UINT64_C(19000000)));
    tilefinch_settings_set_save_playback_positions(profile, true);
    tilefinch_settings_set_restore_last_page(profile, true);
    tilefinch_settings_set_tab_hibernation_enabled(profile, true);
    tilefinch_settings_set_custom_homepage_enabled(profile, true);
    tilefinch_settings_set_experimental_voice_input(profile, true);
    tilefinch_settings_set_adaptive_voice_memory(profile, true);
    tilefinch_settings_set_analog_cursor_enabled(profile, false);
    tilefinch_settings_set_persistent_cache_mb(profile, 4);
    tilefinch_settings_set_persistent_cache_mb(profile, 3);
    tilefinch_settings_set_live_cache_kib(profile, 1024);
    tilefinch_settings_set_live_cache_kib(profile, 768);
    tilefinch_settings_set_live_cache_kib(profile, 4096);
    tilefinch_settings_set_persist_local_storage(profile, true);
    tilefinch_settings_set_tls_session_persistence(profile, false);
    tilefinch_settings_set_custom_ca_bundle(profile, true);
    tilefinch_settings_set_save_diagnostic_reports(profile, true);
    tilefinch_settings_set_wifi_diagnostics(profile, true);
    tilefinch_settings_set_youtube_topics(profile, false);
    CHECK(tilefinch_settings_set_site_javascript_enabled(
              profile, "https://problem.example/page", false)
          && !tilefinch_settings_site_javascript_enabled(
                 profile, "https://problem.example/elsewhere")
          && !tilefinch_settings_javascript_allowed_for_url(
                 profile, "https://problem.example/elsewhere")
          && tilefinch_settings_javascript_allowed_for_url(
                 profile, "https://other.example/")
          && !tilefinch_settings_set_site_javascript_enabled(
                 profile, "https://problem.example/again", false)
          && !tilefinch_settings_set_site_javascript_enabled(
                 profile, "https://tilefinch.local/home", false));
    tilefinch_settings_set_javascript_enabled(profile, false);
    tilefinch_settings_set_site_data_allowed(profile, false);
    CHECK(tilefinch_settings_persistent_cache_mb(profile) == 4
          && tilefinch_settings_live_cache_kib(profile) == 4096);
    tilefinch_settings_set_search_engine(profile, BROWSER_SEARCH_DUCKDUCKGO);
    tilefinch_settings_set_color_mode(profile, BROWSER_COLOR_MODE_DARK);
    tilefinch_settings_set_chrome_theme(profile, BROWSER_CHROME_THEME_LIGHT);
    CHECK(tilefinch_settings_chrome_theme(profile)
          == BROWSER_CHROME_THEME_LIGHT);
    tilefinch_settings_set_chrome_theme(profile, BROWSER_CHROME_THEME_CUSTOM);
    CHECK(tilefinch_settings_set_chrome_theme_file(
              profile, "midnight-rain.tfth")
          && !tilefinch_settings_set_chrome_theme_file(profile, "../bad.tfth")
          && strcmp(tilefinch_settings_chrome_theme_file(profile),
                    "midnight-rain.tfth") == 0);
    tilefinch_settings_set_youtube_quality(
        profile, BROWSER_YOUTUBE_QUALITY_240P);
    tilefinch_settings_set_youtube_compact_results(profile, false);
    tilefinch_settings_set_youtube_channel_banners(profile, false);
    tilefinch_settings_set_youtube_audio_only(profile, true);
    tilefinch_settings_set_video_language(
        profile, BROWSER_VIDEO_LANGUAGE_SPANISH);
    tilefinch_settings_set_subtitle_language(
        profile, BROWSER_SUBTITLE_LANGUAGE_SAME_AS_AUDIO);
    tilefinch_settings_set_alternate_language(
        profile, BROWSER_ALTERNATE_LANGUAGE_FRENCH);
    YoutubeTrackPreferences audio, changed;
    youtube_default_track_preferences(profile, "ja", &audio);
    CHECK(!strcmp(audio.audio_language, "es") && audio.caption_same_as_audio
          && !strcmp(audio.alternate_language, "fr"));
    changed = audio;
    CHECK(youtube_track_preferences_equal(&audio, &changed));
    changed.caption_same_as_audio = false;
    CHECK(!youtube_track_preferences_equal(&audio, &changed));
    tilefinch_settings_set_subtitle_size(
        profile, BROWSER_SUBTITLE_SIZE_SMALL);
    tilefinch_settings_set_subtitle_background(
        profile, BROWSER_SUBTITLE_BACKGROUND_SHADOW);
    tilefinch_settings_set_subtitle_language(
        profile, (BrowserSubtitleLanguage) 99);
    tilefinch_settings_set_alternate_language(
        profile, (BrowserAlternateLanguage) 99);
    CHECK(tilefinch_settings_subtitle_language(profile)
              == BROWSER_SUBTITLE_LANGUAGE_SAME_AS_AUDIO
          && tilefinch_settings_alternate_language(profile)
              == BROWSER_ALTERNATE_LANGUAGE_FRENCH);
    tilefinch_settings_set_video_scaling(profile, BROWSER_VIDEO_SCALING_SHARP);
    CHECK(!tilefinch_settings_rotate_hint_always(profile));
    tilefinch_settings_set_rotate_hint_always(profile, true);
    CHECK(tilefinch_settings_rotate_hint_always(profile));
    CHECK(tilefinch_settings_set_screen_timeout(profile, BROWSER_SCREEN_TIMEOUT_ALWAYS_ON)
          && !tilefinch_settings_set_screen_timeout(profile, BROWSER_SCREEN_TIMEOUT_MODE_COUNT));
    CHECK(!tilefinch_settings_page_arrow_keys(profile));
    CHECK(tilefinch_settings_link_hint(profile));
    tilefinch_settings_set_link_hint(profile, false);
    tilefinch_settings_set_page_arrow_keys(profile, true);
    CHECK(!tilefinch_settings_youtube_system_language(profile));
    tilefinch_settings_set_youtube_system_language(profile, true);
    CHECK(!tilefinch_settings_youtube_channel_switching(profile));
    tilefinch_settings_set_youtube_channel_switching(profile, true);
    tilefinch_settings_set_video_startup_buffering(profile, false);
    tilefinch_settings_set_resume_offline_downloads(profile, true);
    tilefinch_settings_set_text_entry_mode(
        profile, BROWSER_TEXT_ENTRY_DANZEFF);
    tilefinch_settings_set_gamepad_face_mapping(
        profile, TILEFINCH_GAMEPAD_FACE_O_PRIMARY);
    tilefinch_settings_set_content_blocker_mode(
        profile, CONTENT_BLOCKER_CUSTOM);
    tilefinch_settings_set_content_blocker_cosmetic_hiding(profile, false);
    tilefinch_settings_set_content_blocker_paywall_scripts(profile, true);
    tilefinch_settings_record_content_blocked(profile, 37);
    CHECK(tilefinch_settings_content_blocker_total_blocked(profile) == 37);
    tilefinch_settings_set_reader_font(profile, BROWSER_READER_FONT_SERIF);
    tilefinch_settings_set_update_check_enabled(profile, false);
    tilefinch_settings_set_update_check_last_unix(
        profile, UINT64_C(1750000000));
    tilefinch_settings_set_update_check_available_sequence(profile, 43);
    tilefinch_settings_set_update_channel(
        profile, BROWSER_UPDATE_CHANNEL_BETA);
    tilefinch_settings_set_glyph_language(
        profile, BROWSER_GLYPH_LANGUAGE_JAPANESE);
    tilefinch_settings_set_color_emoji(profile, true);
    CHECK(!tilefinch_settings_record_reader_site_font_percent(
        profile, "https://en.wikipedia.org/", 125));
    tilefinch_settings_set_remember_reader_site_scale(profile, true);
    tilefinch_settings_set_reader_auto_mode(profile, true);
    CHECK(!tilefinch_settings_set_basic_fallback_mode(
              profile, BROWSER_BASIC_FALLBACK_MODE_COUNT)
          && tilefinch_settings_basic_fallback_mode(profile)
                 == BROWSER_BASIC_FALLBACK_AUTOMATIC
          && tilefinch_settings_set_basic_fallback_mode(
                 profile, BROWSER_BASIC_FALLBACK_ASK));
    CHECK(!tilefinch_settings_set_web_font_mode(profile, WEB_FONTS_MODE_COUNT)
          && !tilefinch_settings_set_web_font_mode(profile, (WebFontMode) -1)
          && tilefinch_settings_set_web_font_mode(profile, WEB_FONTS_OFF));
    /* Heavy pages: the mode and the always-run sites round-trip; a site is
       its registrable domain; the list is bounded. */
    CHECK(tilefinch_settings_heavy_pages_mode(profile) == BROWSER_HEAVY_PAGES_ASK
          && !tilefinch_settings_set_heavy_pages_mode(
                 profile, BROWSER_HEAVY_PAGES_MODE_COUNT)
          && tilefinch_settings_set_heavy_pages_mode(
                 profile, BROWSER_HEAVY_PAGES_BASIC)
          && !tilefinch_settings_heavy_site_allowed(profile, "https://m.vk.ru/")
          && tilefinch_settings_set_heavy_site_allowed(
                 profile, "https://m.vk.ru/feed", true)
          && tilefinch_settings_heavy_site_allowed(profile, "https://vk.ru/")
          && tilefinch_settings_set_heavy_site_allowed(
                 profile, "https://bsky.app/", true)
          && tilefinch_settings_set_heavy_site_allowed(
                 profile, "https://bsky.app/", false)
          && !tilefinch_settings_heavy_site_allowed(profile, "https://bsky.app/"));
    for (unsigned i = 0; i < BROWSER_PROFILE_HEAVY_SITE_LIMIT - 1u; i++) {
        char heavy_url[64];
        snprintf(heavy_url, sizeof(heavy_url), "https://app%u.test/", i);
        CHECK(tilefinch_settings_set_heavy_site_allowed(profile, heavy_url, true));
    }
    CHECK(!tilefinch_settings_set_heavy_site_allowed(
        profile, "https://one-too-many.test/", true));
    for (unsigned i = 0; i < BROWSER_PROFILE_READER_SITE_LIMIT + 1u; i++) {
        char reader_url[96];
        snprintf(reader_url, sizeof(reader_url),
                 "https://reader%u.test/article", i);
        CHECK(tilefinch_settings_record_reader_site_font_percent(
            profile, reader_url, i % 2u == 0 ? 100u : 125u));
    }
    CHECK(tilefinch_settings_record_reader_site_font_percent(
              profile, "https://en.wikipedia.org/wiki/PSP", 150)
          && tilefinch_settings_reader_site_count(profile)
                 == BROWSER_PROFILE_READER_SITE_LIMIT);
    CHECK(tilefinch_settings_set_reader_site_always(
              profile, "https://en.wikipedia.org/wiki/PSP", true)
          && tilefinch_settings_reader_site_always(
              profile, "https://m.wikipedia.org/wiki/PSP"));
    unsigned reader_percent = 0;
    CHECK(tilefinch_settings_reader_site_font_percent(
              profile, "https://m.wikipedia.org/", &reader_percent)
          && reader_percent == 150);
    CHECK(tilefinch_settings_set_content_blocker_site_allowed(
              profile, "https://en.wikipedia.org/wiki/PSP", true)
          && tilefinch_settings_content_blocker_site_allowed(
              profile, "https://m.wikipedia.org/")
          && tilefinch_settings_content_blocker_allowed_site_count(profile) == 1
          && strcmp(
                 tilefinch_settings_content_blocker_allowed_site(profile, 0),
                 "wikipedia.org") == 0);
    CHECK(tilefinch_settings_set_third_party_cookie_site_allowed(
              profile, "https://cookies.example/page", true)
          && tilefinch_settings_third_party_cookie_site_allowed(
                 profile, "https://sub.cookies.example/other"));
    CHECK(tilefinch_settings_set_cookie_banner_hidden(
              profile, "https://news.example/article", false)
          && !tilefinch_settings_cookie_banner_hidden(
                 profile, "https://m.news.example/other")
          && tilefinch_settings_cookie_banner_hidden(
                 profile, "https://other.example/"));
    CHECK(tilefinch_settings_set_site_javascript_enabled(
              profile, "https://reset.example/page", false)
          && tilefinch_settings_set_third_party_cookie_site_allowed(
              profile, "https://reset.example/page", true)
          && tilefinch_settings_set_cookie_banner_hidden(
              profile, "https://reset.example/page", false)
          && tilefinch_settings_set_content_blocker_site_allowed(
              profile, "https://reset.example/page", true)
          && tilefinch_settings_record_reader_site_font_percent(
              profile, "https://reset.example/page", 125)
          && tilefinch_settings_set_reader_site_always(
              profile, "https://reset.example/page", true)
          && tilefinch_settings_reset_site_permissions(
              profile, "https://reset.example/page")
          && tilefinch_settings_site_javascript_enabled(
              profile, "https://reset.example/other")
          && !tilefinch_settings_third_party_cookie_site_allowed(
              profile, "https://reset.example/other")
          && tilefinch_settings_cookie_banner_hidden(
              profile, "https://reset.example/other")
          && !tilefinch_settings_content_blocker_site_allowed(
              profile, "https://reset.example/other")
          && !tilefinch_settings_reader_site_always(
              profile, "https://reset.example/other")
          && tilefinch_settings_reader_site_font_percent(
              profile, "https://reset.example/other", &reader_percent)
          && reader_percent == 125);
    CHECK(tilefinch_settings_add_bookmark(
        profile, "https://example.test/a?x=1&y=2", "A <page>"));
    CHECK(tilefinch_settings_has_bookmark(
              profile, "https://example.test/a?x=1&y=2")
          && tilefinch_settings_remove_bookmark(
              profile, "https://example.test/a?x=1&y=2")
          && !tilefinch_settings_has_bookmark(
              profile, "https://example.test/a?x=1&y=2")
          && tilefinch_settings_bookmark_count(profile) == 0
          && tilefinch_settings_add_bookmark(
              profile, "https://example.test/a?x=1&y=2", "A <page>"));
    for (unsigned i = 0; i < 105; i++) {
        char url[96], title[32];
        snprintf(url, sizeof(url), "https://history.test/%u", i);
        snprintf(title, sizeof(title), "Page %u", i);
        CHECK(tilefinch_settings_record_history(profile, url, title));
    }
    CHECK(tilefinch_settings_history_count(profile)
          == BROWSER_PROFILE_HISTORY_LIMIT);
    const TilefinchSettingsPage *newest =
        tilefinch_settings_history(profile, 0);
    CHECK(newest != NULL
          && strcmp(newest->url, "https://history.test/104") == 0);
    /* Forgetting one address closes the gap and leaves recency intact; an
       address that is not there is not an error, it is just not there. */
    CHECK(tilefinch_settings_forget_history(
              profile, "https://history.test/104")
          && tilefinch_settings_history_count(profile)
                 == BROWSER_PROFILE_HISTORY_LIMIT - 1u);
    newest = tilefinch_settings_history(profile, 0);
    CHECK(newest != NULL
          && strcmp(newest->url, "https://history.test/103") == 0);
    CHECK(!tilefinch_settings_forget_history(
              profile, "https://history.test/104")
          && !tilefinch_settings_forget_history(profile, "")
          && !tilefinch_settings_forget_history(profile, NULL)
          && tilefinch_settings_history_count(profile)
                 == BROWSER_PROFILE_HISTORY_LIMIT - 1u);
    CHECK(tilefinch_settings_record_history(
              profile, "https://history.test/104", "Page 104")
          && tilefinch_settings_history_count(profile)
                 == BROWSER_PROFILE_HISTORY_LIMIT);
    CHECK(tilefinch_settings_add_bookmark(
        profile, "https://en.wikipedia.org/wiki/PSP",
        "PlayStation Portable - Wikipedia"));
    CHECK(tilefinch_settings_record_history(
        profile, "https://old.reddit.com/r/PSP/", "PSP on Reddit"));
    CHECK(tilefinch_settings_record_history(
              profile, "https://old.reddit.com/r/PSP/", "PSP on Reddit")
          && tilefinch_settings_record_history(
              profile, "https://old.reddit.com/r/PSP/", "PSP on Reddit")
          && tilefinch_settings_history(profile, 0)->visits == 3);
    TilefinchSettingsSuggestion suggestions[BROWSER_PROFILE_SUGGESTION_LIMIT];
    size_t suggestion_count = tilefinch_settings_suggest(
        profile, "wiki", suggestions, BROWSER_PROFILE_SUGGESTION_LIMIT);
    CHECK(suggestion_count >= 1
          && strcmp(suggestions[0].url,
                    "https://en.wikipedia.org/wiki/PSP") == 0
          && suggestions[0].bookmark);
    suggestion_count = tilefinch_settings_suggest(
        profile, "reddit", suggestions, BROWSER_PROFILE_SUGGESTION_LIMIT);
    CHECK(suggestion_count >= 1
          && strcmp(suggestions[0].url,
                    "https://old.reddit.com/r/PSP/") == 0
          && !suggestions[0].bookmark);
    suggestion_count = tilefinch_settings_suggest(
        profile, "HTTPS://old.reddit", suggestions,
        BROWSER_PROFILE_SUGGESTION_LIMIT);
    CHECK(suggestion_count >= 1
          && strcmp(suggestions[0].url,
                    "https://old.reddit.com/r/PSP/") == 0);
    tilefinch_settings_set_history_enabled(profile, false);
    CHECK(tilefinch_settings_suggest(
              profile, "reddit", suggestions,
              BROWSER_PROFILE_SUGGESTION_LIMIT) == 0);
    tilefinch_settings_set_history_enabled(profile, true);
    CHECK(tilefinch_settings_record_resume(
        profile, "TFTEST00001", UINT64_C(8000000), UINT64_C(19000000)));
    CHECK(!tilefinch_settings_record_resume(
        profile, "TFTEST00001", UINT64_C(8000000), UINT64_C(19000000)));
    TilefinchSettingsResume resume;
    CHECK(tilefinch_settings_resume(profile, "TFTEST00001", &resume)
          && resume.position_us == UINT64_C(8000000));

    char path[128];
    snprintf(path, sizeof(path), "/tmp/tilefinch-profile-%ld.cfg",
             (long) getpid());
    CHECK(tilefinch_settings_save(profile, path));
    CHECK(!file_contains(path, "STATS\t")
          && file_contains(path, "NOLINKHINT\t1\n")
          && file_contains(path, "DIAG\t1\n")
          && file_contains(path, "PAGEZOOM\t75\n"));
    TilefinchSettings *loaded = browser_profile_create(&budget);
    CHECK(loaded != NULL && tilefinch_settings_load(loaded, path));
    CHECK(tilefinch_settings_save_playback_positions(loaded));
    CHECK(tilefinch_settings_ui_scale(loaded) == 2
          && tilefinch_settings_page_font_percent(loaded) == 125
          && tilefinch_settings_page_zoom_percent(loaded) == 75
          && tilefinch_settings_history_enabled(loaded)
          && tilefinch_settings_restore_last_page(loaded)
          && tilefinch_settings_tab_hibernation_enabled(loaded)
          && tilefinch_settings_custom_homepage_enabled(loaded)
          && tilefinch_settings_experimental_voice_input(loaded)
          && tilefinch_settings_adaptive_voice_memory(loaded)
          && !tilefinch_settings_analog_cursor_enabled(loaded)
          && tilefinch_settings_persistent_cache_mb(loaded) == 4
          && tilefinch_settings_live_cache_kib(loaded) == 4096
          && tilefinch_settings_persist_local_storage(loaded)
          && !tilefinch_settings_tls_session_persistence(loaded)
          && tilefinch_settings_custom_ca_bundle(loaded)
          && tilefinch_settings_save_diagnostic_reports(loaded)
          && tilefinch_settings_wifi_diagnostics(loaded)
          && !tilefinch_settings_youtube_topics(loaded)
          && !tilefinch_settings_javascript_enabled(loaded)
          && !tilefinch_settings_site_javascript_enabled(
                 loaded, "https://problem.example/reloaded")
          && !tilefinch_settings_javascript_allowed_for_url(
                 loaded, "https://other.example/")
          && !tilefinch_settings_site_data_allowed(loaded)
          && tilefinch_settings_search_engine(loaded)
                 == BROWSER_SEARCH_DUCKDUCKGO
          && tilefinch_settings_color_mode(loaded)
                 == BROWSER_COLOR_MODE_DARK
          && tilefinch_settings_chrome_theme(loaded)
                 == BROWSER_CHROME_THEME_CUSTOM
          && strcmp(tilefinch_settings_chrome_theme_file(loaded),
                    "midnight-rain.tfth") == 0);
    CHECK(tilefinch_settings_youtube_quality(loaded)
                 == BROWSER_YOUTUBE_QUALITY_240P
          && !tilefinch_settings_youtube_compact_results(loaded)
          && !tilefinch_settings_youtube_channel_banners(loaded)
          && tilefinch_settings_youtube_audio_only(loaded)
          && tilefinch_settings_video_language(loaded)
                 == BROWSER_VIDEO_LANGUAGE_SPANISH
          && tilefinch_settings_subtitle_language(loaded)
                 == BROWSER_SUBTITLE_LANGUAGE_SAME_AS_AUDIO
          && tilefinch_settings_alternate_language(loaded)
                 == BROWSER_ALTERNATE_LANGUAGE_FRENCH
          && tilefinch_settings_subtitle_size(loaded)
                 == BROWSER_SUBTITLE_SIZE_SMALL
          && tilefinch_settings_subtitle_background(loaded)
                 == BROWSER_SUBTITLE_BACKGROUND_SHADOW
          && strcmp(tilefinch_settings_video_language_tag(
                        tilefinch_settings_video_language(loaded), NULL),
                    "es") == 0
          && tilefinch_settings_video_scaling(loaded)
                 == BROWSER_VIDEO_SCALING_SHARP
          && tilefinch_settings_rotate_hint_always(loaded)
          && tilefinch_settings_screen_timeout(loaded) == BROWSER_SCREEN_TIMEOUT_ALWAYS_ON
          && tilefinch_settings_page_arrow_keys(loaded)
          && !tilefinch_settings_link_hint(loaded)
          && tilefinch_settings_youtube_channel_switching(loaded)
          && tilefinch_settings_youtube_system_language(loaded)
          && !tilefinch_settings_video_startup_buffering(loaded)
          && tilefinch_settings_resume_offline_downloads(loaded)
          && tilefinch_settings_text_entry_mode(loaded)
                 == BROWSER_TEXT_ENTRY_DANZEFF
          && tilefinch_settings_gamepad_face_mapping(loaded)
                 == TILEFINCH_GAMEPAD_FACE_O_PRIMARY
          && tilefinch_settings_content_blocker_mode(loaded)
                 == CONTENT_BLOCKER_CUSTOM
          && !tilefinch_settings_content_blocker_cosmetic_hiding(loaded)
          && tilefinch_settings_content_blocker_paywall_scripts(loaded)
          && tilefinch_settings_content_blocker_total_blocked(loaded) == 0
          && tilefinch_settings_reader_font(loaded)
                 == BROWSER_READER_FONT_SERIF
          && !tilefinch_settings_update_check_enabled(loaded)
          && tilefinch_settings_update_channel(loaded)
                 == BROWSER_UPDATE_CHANNEL_BETA
          && tilefinch_settings_glyph_language(loaded)
                 == BROWSER_GLYPH_LANGUAGE_JAPANESE
          && tilefinch_settings_color_emoji(loaded)
          && tilefinch_settings_update_check_last_unix(loaded)
                 == UINT64_C(1750000000)
          && tilefinch_settings_update_check_available_sequence(loaded) == 43
          && tilefinch_settings_remember_reader_site_scale(loaded)
          && tilefinch_settings_reader_auto_mode(loaded)
          && tilefinch_settings_basic_fallback_mode(loaded)
                 == BROWSER_BASIC_FALLBACK_ASK
          && tilefinch_settings_web_font_mode(loaded) == WEB_FONTS_OFF
          && tilefinch_settings_heavy_pages_mode(loaded)
                 == BROWSER_HEAVY_PAGES_BASIC
          && tilefinch_settings_heavy_site_allowed(loaded, "https://m.vk.ru/")
          && tilefinch_settings_heavy_site_allowed(loaded, "https://app14.test/")
          && !tilefinch_settings_heavy_site_allowed(loaded, "https://bsky.app/")
          && tilefinch_settings_reader_site_count(loaded)
                 == BROWSER_PROFILE_READER_SITE_LIMIT
          && tilefinch_settings_reader_site_font_percent(
                 loaded, "https://de.wikipedia.org/", &reader_percent)
          && reader_percent == 150
          && tilefinch_settings_reader_site_always(
                 loaded, "https://de.wikipedia.org/")
          && tilefinch_settings_content_blocker_site_allowed(
                 loaded, "https://de.wikipedia.org/")
          && tilefinch_settings_third_party_cookie_site_allowed(
                 loaded, "https://cookies.example/")
          && !tilefinch_settings_cookie_banner_hidden(
                 loaded, "https://m.news.example/")
          && tilefinch_settings_cookie_banner_hidden(
                 loaded, "https://other.example/")
          && tilefinch_settings_bookmark_count(loaded) == 2
          && tilefinch_settings_history_count(loaded) == 100
          && tilefinch_settings_history(loaded, 0)->visits == 3
          && tilefinch_settings_resume(loaded, "TFTEST00001", &resume));
    CHECK(tilefinch_settings_clear_playback_positions(loaded));
    CHECK(!tilefinch_settings_resume(loaded, "TFTEST00001", &resume));
    CHECK(!tilefinch_settings_clear_playback_positions(loaded));
    CHECK(tilefinch_settings_save_playback_positions(loaded));
    CHECK(tilefinch_settings_record_resume(loaded, "TFTEST00001", 8000000, 19000000));
    tilefinch_settings_set_save_playback_positions(loaded, false);
    tilefinch_settings_set_save_playback_positions(loaded, true);
    CHECK(!tilefinch_settings_resume(loaded, "TFTEST00001", &resume));
    TilefinchSettings *startup_loaded = browser_profile_create(&budget);
    TilefinchSettingsAllowlistImport deferred_import = {0};
    CHECK(startup_loaded != NULL
          && tilefinch_settings_load_without_content_blocker_sites(
                 startup_loaded, path)
          && tilefinch_settings_content_blocker_allowed_site_count(
                 startup_loaded) == 0
          && !tilefinch_settings_cookie_banner_hidden(
                 startup_loaded, "https://m.news.example/")
          && tilefinch_settings_import_content_blocker_allowed_sites(
                 startup_loaded, path, &deferred_import)
          && deferred_import.added == 1
          && tilefinch_settings_content_blocker_site_allowed(
                 startup_loaded, "https://de.wikipedia.org/"));
    browser_profile_destroy(startup_loaded);
    char *html = NULL;
    size_t length = 0;
    CHECK(browser_profile_build_page(loaded, false, &html, &length)
          && html != NULL && length != 0
          && strstr(html, "A &lt;page&gt;") != NULL
          && strstr(html, "x=1&amp;y=2") != NULL);
    budget_free(&budget, html);
    html = NULL;
    length = 0;
    CHECK(browser_profile_build_homepage(loaded, &html, &length)
          && html != NULL && length != 0
          && strstr(html, "<title>My homepage</title>") != NULL
          && strstr(html, "A &lt;page&gt;") != NULL
          && strstr(html, "x=1&amp;y=2") != NULL);
    budget_free(&budget, html);
    FILE *legacy = fopen(path, "wb");
    CHECK(legacy != NULL);
    CHECK(fputs(
        "TILEFINCH_PROFILE\t1\n"
        "UI\t2\t150\t1\n"
        "R\tTFTEST00001\t8000000\t19000000\n"
        "MIXED\tcompat.example\n"
        "TPC\tcookies.example\n"
        /* The retired wave background's record is ignored. */
        "WAVE\t0\n",
        legacy) >= 0);
    CHECK(fclose(legacy) == 0);
    CHECK(seal_profile(path));
    TilefinchSettings *legacy_loaded = browser_profile_create(&budget);
    CHECK(legacy_loaded != NULL
          && tilefinch_settings_load(legacy_loaded, path)
          && tilefinch_settings_ui_scale(legacy_loaded) == 2
          && tilefinch_settings_page_font_percent(legacy_loaded) == 150
          && tilefinch_settings_history_enabled(legacy_loaded)
          && !tilefinch_settings_restore_last_page(legacy_loaded)
          && !tilefinch_settings_tab_hibernation_enabled(legacy_loaded)
          && tilefinch_settings_screen_timeout(legacy_loaded) == BROWSER_SCREEN_TIMEOUT_SMART
          && !tilefinch_settings_page_arrow_keys(legacy_loaded)
          && tilefinch_settings_link_hint(legacy_loaded)
          && !tilefinch_settings_youtube_channel_switching(legacy_loaded)
          && !tilefinch_settings_youtube_system_language(legacy_loaded)
          && !tilefinch_settings_custom_homepage_enabled(legacy_loaded)
          && !tilefinch_settings_experimental_voice_input(legacy_loaded)
          && !tilefinch_settings_adaptive_voice_memory(legacy_loaded)
          && tilefinch_settings_analog_cursor_enabled(legacy_loaded)
          && tilefinch_settings_persistent_cache_mb(legacy_loaded) == 0
          && tilefinch_settings_live_cache_kib(legacy_loaded) == 512
          && !tilefinch_settings_persist_local_storage(legacy_loaded)
          && tilefinch_settings_tls_session_persistence(legacy_loaded)
          && !tilefinch_settings_custom_ca_bundle(legacy_loaded)
          && !tilefinch_settings_save_diagnostic_reports(legacy_loaded)
          && tilefinch_settings_javascript_enabled(legacy_loaded)
          && tilefinch_settings_site_javascript_enabled(
                 legacy_loaded, "https://problem.example/")
          && tilefinch_settings_site_data_allowed(legacy_loaded)
          && tilefinch_settings_search_engine(legacy_loaded)
                 == BROWSER_SEARCH_DUCKDUCKGO
          && tilefinch_settings_color_mode(legacy_loaded)
                 == BROWSER_COLOR_MODE_AUTO
          && tilefinch_settings_chrome_theme(legacy_loaded)
                 == BROWSER_CHROME_THEME_FINCH
          && tilefinch_settings_chrome_theme_file(legacy_loaded)[0] == '\0'
          && tilefinch_settings_youtube_quality(legacy_loaded)
                 == BROWSER_YOUTUBE_QUALITY_360P
          /* Compact and banners are the defaults without a saved value. */
          && tilefinch_settings_youtube_compact_results(legacy_loaded)
          && tilefinch_settings_youtube_channel_banners(legacy_loaded)
          && !tilefinch_settings_youtube_audio_only(legacy_loaded)
          && !tilefinch_settings_save_playback_positions(legacy_loaded)
          && tilefinch_settings_video_language(legacy_loaded)
                 == BROWSER_VIDEO_LANGUAGE_SYSTEM
          && tilefinch_settings_subtitle_language(legacy_loaded)
                 == BROWSER_SUBTITLE_LANGUAGE_SYSTEM
          && tilefinch_settings_alternate_language(legacy_loaded)
                 == BROWSER_ALTERNATE_LANGUAGE_NONE
          && tilefinch_settings_subtitle_size(legacy_loaded)
                 == BROWSER_SUBTITLE_SIZE_STANDARD
          && tilefinch_settings_subtitle_background(legacy_loaded)
                 == BROWSER_SUBTITLE_BACKGROUND_SHADOW
          && tilefinch_settings_video_scaling(legacy_loaded)
                 == BROWSER_VIDEO_SCALING_SMOOTH
          && !tilefinch_settings_rotate_hint_always(legacy_loaded)
          && tilefinch_settings_video_startup_buffering(legacy_loaded)
          && !tilefinch_settings_resume_offline_downloads(legacy_loaded)
          && tilefinch_settings_text_entry_mode(legacy_loaded)
                 == BROWSER_TEXT_ENTRY_OSK
          && tilefinch_settings_content_blocker_mode(legacy_loaded)
                 == CONTENT_BLOCKER_BASIC
          && tilefinch_settings_content_blocker_cosmetic_hiding(legacy_loaded)
          && tilefinch_settings_content_blocker_total_blocked(legacy_loaded) == 0
          && tilefinch_settings_reader_font(legacy_loaded)
                 == BROWSER_READER_FONT_SANS
          && !tilefinch_settings_remember_reader_site_scale(legacy_loaded)
          && !tilefinch_settings_reader_auto_mode(legacy_loaded)
          && tilefinch_settings_basic_fallback_mode(legacy_loaded)
                 == BROWSER_BASIC_FALLBACK_AUTOMATIC
          && tilefinch_settings_update_check_enabled(legacy_loaded)
          && tilefinch_settings_update_channel(legacy_loaded)
                 == BROWSER_UPDATE_CHANNEL_STABLE
          && tilefinch_settings_glyph_language(legacy_loaded)
                 == BROWSER_GLYPH_LANGUAGE_EMBEDDED
          && !tilefinch_settings_color_emoji(legacy_loaded)
          && tilefinch_settings_update_check_last_unix(legacy_loaded) == 0
          && tilefinch_settings_update_check_available_sequence(
                 legacy_loaded) == 0
          && tilefinch_settings_content_blocker_allowed_site_count(legacy_loaded)
                 == 0
          && tilefinch_settings_cookie_banner_hidden(
                 legacy_loaded, "https://news.example/")
          && tilefinch_settings_third_party_cookie_site_allowed(
                 legacy_loaded, "https://cookies.example/"));
    /* MIXED was durable in older releases. Loading and re-saving an old
       profile must retire that authority while preserving unrelated durable
       compatibility settings such as the third-party-cookie exception. */
    CHECK(!tilefinch_settings_site_javascript_enabled(legacy_loaded,
              "https://en.wikipedia.org/"));
    CHECK(!tilefinch_settings_resume(legacy_loaded, "TFTEST00001", &resume));
    tilefinch_settings_set_save_playback_positions(legacy_loaded, true);
    CHECK(!tilefinch_settings_resume(legacy_loaded, "TFTEST00001", &resume));
    tilefinch_settings_set_save_playback_positions(legacy_loaded, false);
    CHECK(tilefinch_settings_save(legacy_loaded, path)
          && !file_contains(path, "R\tTFTEST00001")
          && file_contains(path, "RESUME\t0\n")
          && !file_contains(path, "MIXED\t")
          && !file_contains(path, "STATS\t")
          && file_contains(path, "TPC\tcookies.example"));
    browser_profile_destroy(legacy_loaded);

    /* A READER record from before the Basic view fallback setting keeps its
       three fields and the automatic default; an unknown mode is ignored. */
    static const char *const reader_records[] = {
        "READER\t1\t0\t1\n", "READER\t1\t0\t1\t2\n",
        "READER\t1\t0\t1\t9\n"
    };
    static const BrowserBasicFallbackMode reader_modes[] = {
        BROWSER_BASIC_FALLBACK_AUTOMATIC, BROWSER_BASIC_FALLBACK_OFF,
        BROWSER_BASIC_FALLBACK_AUTOMATIC
    };
    for (size_t record = 0; record < 3u; record++) {
        FILE *reader_file = fopen(path, "wb");
        CHECK(reader_file != NULL
              && fputs("TILEFINCH_PROFILE\t1\n", reader_file) >= 0
              && fputs(reader_records[record], reader_file) >= 0
              && fclose(reader_file) == 0);
        CHECK(seal_profile(path));
        TilefinchSettings *reader_loaded = browser_profile_create(&budget);
        CHECK(reader_loaded != NULL
              && tilefinch_settings_load(reader_loaded, path)
              && tilefinch_settings_reader_font(reader_loaded)
                     == BROWSER_READER_FONT_SERIF
              && tilefinch_settings_reader_auto_mode(reader_loaded)
              && tilefinch_settings_basic_fallback_mode(reader_loaded)
                     == reader_modes[record]);
        browser_profile_destroy(reader_loaded);
    }

    /*
     * A MEDIA record written by the build before video scaling existed: two
     * fields, not three. Both of its settings must survive, and the absent
     * one must read as Smooth, which is the default rather than a zero that
     * happens to look like one.
     */
    FILE *two_field_media = fopen(path, "wb");
    CHECK(two_field_media != NULL);
    CHECK(fputs(
        "TILEFINCH_PROFILE\t1\nMEDIA\t240\t1\n",
        two_field_media) >= 0);
    CHECK(fclose(two_field_media) == 0);
    CHECK(seal_profile(path));
    TilefinchSettings *two_field_loaded = browser_profile_create(&budget);
    CHECK(two_field_loaded != NULL
          && tilefinch_settings_load(two_field_loaded, path)
          && tilefinch_settings_youtube_quality(two_field_loaded)
                 == BROWSER_YOUTUBE_QUALITY_240P
          && tilefinch_settings_youtube_compact_results(two_field_loaded)
          && !tilefinch_settings_youtube_audio_only(two_field_loaded)
          && tilefinch_settings_resume_offline_downloads(two_field_loaded)
          && tilefinch_settings_video_scaling(two_field_loaded)
                 == BROWSER_VIDEO_SCALING_SMOOTH
          && tilefinch_settings_video_startup_buffering(two_field_loaded));
    browser_profile_destroy(two_field_loaded);

    /* MEDIA field 5 = 0 is Detailed, which every build before the Compact
       default wrote. Without YTRESULTS the profile moves to Compact; with it
       Detailed is a choice and stays. YTBANNER 1 hides channel banners, 0
       shows them. */
    for (unsigned variant = 0; variant < 4u; variant++) {
        bool hidden = (variant & 1u) != 0;
        bool chosen = (variant & 2u) != 0;
        char text[160];
        snprintf(text, sizeof(text),
                 "TILEFINCH_PROFILE\t1\nMEDIA\t360\t0\t0\t1\t0\n%sYTBANNER\t%u\n",
                 chosen ? "YTRESULTS\t1\n" : "", hidden ? 1u : 0u);
        FILE *saved_media = fopen(path, "wb");
        CHECK(saved_media != NULL);
        CHECK(fputs(text, saved_media) >= 0);
        CHECK(fclose(saved_media) == 0);
        CHECK(seal_profile(path));
        TilefinchSettings *saved_loaded = browser_profile_create(&budget);
        CHECK(saved_loaded != NULL
              && tilefinch_settings_load(saved_loaded, path)
              && tilefinch_settings_youtube_compact_results(saved_loaded) == !chosen
              && tilefinch_settings_youtube_channel_banners(saved_loaded) == !hidden);
        browser_profile_destroy(saved_loaded);
    }

    /* PAGEZOOM is its own record: a profile without one (every build
       before Page zoom) reads 100, and a value that is not a step, or is
       not a whole number, is ignored. */
    static const struct { const char *record; unsigned percent; } zooms[] = {
        {"", 100}, {"PAGEZOOM\t50\n", 50}, {"PAGEZOOM\t150\n", 150},
        {"PAGEZOOM\t66\n", 100}, {"PAGEZOOM\t75x\n", 100},
        {"PAGEZOOM\t\n", 100}, {"PAGEZOOM\t4294967371\n", 100},
    };
    for (size_t i = 0; i < sizeof(zooms) / sizeof(zooms[0]); i++) {
        FILE *zoomed = fopen(path, "wb");
        CHECK(zoomed != NULL);
        CHECK(fprintf(zoomed, "TILEFINCH_PROFILE\t1\nUI\t1\t70\t0\n%s",
                      zooms[i].record) > 0);
        CHECK(fclose(zoomed) == 0);
        CHECK(seal_profile(path));
        TilefinchSettings *zoom_loaded = browser_profile_create(&budget);
        CHECK(zoom_loaded != NULL
              && tilefinch_settings_load(zoom_loaded, path)
              && tilefinch_settings_page_zoom_percent(zoom_loaded)
                     == zooms[i].percent
              && tilefinch_settings_page_font_percent(zoom_loaded) == 70);
        browser_profile_destroy(zoom_loaded);
    }
    /* The smaller text sizes save and load like the others; 50 is not a
       step. */
    static const unsigned fonts[] = {60, 70};
    for (size_t i = 0; i < sizeof(fonts) / sizeof(fonts[0]); i++) {
        TilefinchSettings *small = browser_profile_create(&budget);
        CHECK(small != NULL);
        tilefinch_settings_set_page_font_percent(small, 50);
        CHECK(tilefinch_settings_page_font_percent(small) == 100);
        tilefinch_settings_set_page_font_percent(small, fonts[i]);
        tilefinch_settings_set_page_zoom_percent(small, 110);
        CHECK(tilefinch_settings_save(small, path));
        browser_profile_destroy(small);
        TilefinchSettings *small_loaded = browser_profile_create(&budget);
        CHECK(small_loaded != NULL
              && tilefinch_settings_load(small_loaded, path)
              && tilefinch_settings_page_font_percent(small_loaded) == fonts[i]
              && tilefinch_settings_page_zoom_percent(small_loaded) == 110);
        browser_profile_destroy(small_loaded);
    }


    FILE *forward = fopen(path, "wb");
    CHECK(forward != NULL);
    CHECK(fputs(
        "TILEFINCH_PROFILE\t1\n"
        "UI\t2\t125\t1\t2\t1\t1\t0\t2\t1\t1\t77\tfuture\n"
        "DATA\t4\t1\t1024\tfuture\n"
        "BLOCK\t0\n"
        "VIDLANG\t99\t99\t1\n"
        "SUBSTYLE\t1\t0\tfuture\n"
        "SUBSTYLE\t4294967296\t1junk\n"
        "UPDCHK\t0\t123\t7\tfuture\n"
        "FUTURE\tignored\twithout\tshifting\n",
        forward) >= 0);
    CHECK(fclose(forward) == 0);
    CHECK(seal_profile(path));
    TilefinchSettings *forward_loaded = browser_profile_create(&budget);
    CHECK(forward_loaded != NULL
          && tilefinch_settings_load(forward_loaded, path)
          && tilefinch_settings_web_font_mode(forward_loaded) == WEB_FONTS_ON
          && !tilefinch_settings_youtube_topics(forward_loaded)
          && tilefinch_settings_ui_scale(forward_loaded) == 2
          && tilefinch_settings_page_font_percent(forward_loaded) == 125
          && tilefinch_settings_history_enabled(forward_loaded)
          && tilefinch_settings_search_engine(forward_loaded)
                 == BROWSER_SEARCH_DUCKDUCKGO
          && tilefinch_settings_restore_last_page(forward_loaded)
          && !tilefinch_settings_tab_hibernation_enabled(forward_loaded)
          && tilefinch_settings_adaptive_voice_memory(forward_loaded)
          && !tilefinch_settings_analog_cursor_enabled(forward_loaded)
          && tilefinch_settings_color_mode(forward_loaded)
                 == BROWSER_COLOR_MODE_DARK
          && tilefinch_settings_custom_homepage_enabled(forward_loaded)
          && tilefinch_settings_experimental_voice_input(forward_loaded)
          && tilefinch_settings_persistent_cache_mb(forward_loaded) == 4
          && tilefinch_settings_live_cache_kib(forward_loaded) == 1024
          && tilefinch_settings_persist_local_storage(forward_loaded));
    CHECK(tilefinch_settings_video_language(forward_loaded)
              == BROWSER_VIDEO_LANGUAGE_SYSTEM
          && tilefinch_settings_subtitle_language(forward_loaded)
              == BROWSER_SUBTITLE_LANGUAGE_SYSTEM
          && tilefinch_settings_alternate_language(forward_loaded)
              == BROWSER_ALTERNATE_LANGUAGE_NONE);
    /* Invalid numeric fields must not replace an earlier valid choice,
       even when strtoul can represent a value wider than the enum. */
    CHECK(tilefinch_settings_subtitle_size(forward_loaded)
              == BROWSER_SUBTITLE_SIZE_SMALL
          && tilefinch_settings_subtitle_background(forward_loaded)
              == BROWSER_SUBTITLE_BACKGROUND_BOX);
    CHECK(tilefinch_settings_text_entry_mode(forward_loaded)
              == BROWSER_TEXT_ENTRY_OSK
          && tilefinch_settings_content_blocker_mode(forward_loaded)
                 == CONTENT_BLOCKER_OFF
          && tilefinch_settings_content_blocker_cosmetic_hiding(
                 forward_loaded));
    CHECK(!tilefinch_settings_update_check_enabled(forward_loaded)
          && tilefinch_settings_update_channel(forward_loaded)
                 == BROWSER_UPDATE_CHANNEL_STABLE
          && tilefinch_settings_update_check_last_unix(forward_loaded) == 123
          && tilefinch_settings_update_check_available_sequence(
                 forward_loaded) == 7);
    browser_profile_destroy(forward_loaded);

    /* Background update-check admission: enabled + valid clock + at
       least seven days since the last completed check; a future-recorded
       check resets the cadence instead of blocking it. */
    TilefinchSettings *cadence = browser_profile_create(&budget);
    CHECK(cadence != NULL);
    CHECK(tilefinch_settings_update_check_enabled(cadence));
    CHECK(!tilefinch_settings_update_check_due(cadence, 0));
    CHECK(tilefinch_settings_update_check_due(cadence, UINT64_C(1000)));
    tilefinch_settings_set_update_check_last_unix(
        cadence, UINT64_C(1000000));
    CHECK(!tilefinch_settings_update_check_due(cadence, UINT64_C(1000000)));
    CHECK(!tilefinch_settings_update_check_due(
        cadence, UINT64_C(1000000) + UINT64_C(302400)));
    CHECK(!tilefinch_settings_update_check_due(
        cadence, UINT64_C(1000000) + UINT64_C(604799)));
    CHECK(tilefinch_settings_update_check_due(
        cadence, UINT64_C(1000000)
                     + BROWSER_PROFILE_UPDATE_CHECK_INTERVAL_SECONDS));
    CHECK(tilefinch_settings_update_check_due(cadence, UINT64_C(999999)));
    tilefinch_settings_set_update_check_enabled(cadence, false);
    CHECK(!tilefinch_settings_update_check_due(
        cadence, UINT64_C(1000000) + UINT64_C(604800)));
    browser_profile_destroy(cadence);
    CHECK(tilefinch_settings_update_check_due(NULL, UINT64_C(1000)));
    CHECK(!tilefinch_settings_update_check_due(NULL, 0));

    FILE *allowlist = fopen(path, "wb");
    CHECK(allowlist != NULL);
    CHECK(fputs("! import test\nhttps://one.example/path\n", allowlist)
          >= 0);
    for (unsigned i = 0; i < CONTENT_BLOCKER_ALLOW_SITE_LIMIT + 2u; i++)
        CHECK(fprintf(allowlist, "allow%u.example\n", i) > 0);
    CHECK(fclose(allowlist) == 0);
    TilefinchSettings *imported = browser_profile_create(&budget);
    TilefinchSettingsAllowlistImport import_result = {0};
    CHECK(imported != NULL
          && tilefinch_settings_import_content_blocker_allowed_sites(
                 imported, path, &import_result)
          && tilefinch_settings_content_blocker_allowed_site_count(imported)
                 == CONTENT_BLOCKER_ALLOW_SITE_LIMIT
          && import_result.added == CONTENT_BLOCKER_ALLOW_SITE_LIMIT
          && import_result.resident_full
          && tilefinch_settings_content_blocker_site_allowed(
                 imported, "https://one.example/elsewhere"));
    browser_profile_destroy(imported);

    /* Backup rotation: the profile store must never leave the stick with no
       readable generation, because on FAT the publish is remove + rename. */
    char torn_path[160], torn_backup[192];
    snprintf(torn_path, sizeof(torn_path),
             "/tmp/tilefinch-profile-torn-%ld.cfg", (long) getpid());
    snprintf(torn_backup, sizeof(torn_backup), "%s.bak", torn_path);
    remove(torn_path);
    remove(torn_backup);
    /* The first publish has nothing to rotate. */
    CHECK(tilefinch_settings_save(profile, torn_path));
    CHECK(file_present(torn_path) && !file_present(torn_backup));
    /* Every later publish rotates the live file aside first. */
    CHECK(tilefinch_settings_save(profile, torn_path));
    CHECK(file_present(torn_path) && file_present(torn_backup));
    /* Power cut inside the publish window: the primary is gone. */
    CHECK(remove(torn_path) == 0);
    TilefinchSettings *torn = browser_profile_create(&budget);
    CHECK(torn != NULL && tilefinch_settings_load(torn, torn_path)
          && tilefinch_settings_ui_scale(torn) == 2
          && tilefinch_settings_page_font_percent(torn) == 125
          && tilefinch_settings_history_enabled(torn)
          && tilefinch_settings_restore_last_page(torn)
          && tilefinch_settings_search_engine(torn)
                 == BROWSER_SEARCH_DUCKDUCKGO
          && tilefinch_settings_chrome_theme(torn)
                 == BROWSER_CHROME_THEME_CUSTOM
          && tilefinch_settings_bookmark_count(torn) == 2
          && tilefinch_settings_history_count(torn) == 100);
    browser_profile_destroy(torn);
    /* A primary that survives but does not parse falls back too, and is
       dropped so the next rotation cannot promote it over the backup. */
    FILE *corrupt_primary = fopen(torn_path, "wb");
    CHECK(corrupt_primary != NULL
          && fputs("\x01\x02 not a profile\n", corrupt_primary) >= 0
          && fclose(corrupt_primary) == 0);
    TilefinchSettings *recovered = browser_profile_create(&budget);
    CHECK(recovered != NULL && tilefinch_settings_load(recovered, torn_path)
          && tilefinch_settings_ui_scale(recovered) == 2
          && tilefinch_settings_page_font_percent(recovered) == 125
          && tilefinch_settings_bookmark_count(recovered) == 2
          && tilefinch_settings_history_count(recovered) == 100);
    CHECK(!file_present(torn_path));
    browser_profile_destroy(recovered);
    /* IS-11: a primary that only fails to open (a transient card error) is
       not damage; the backup carries this load and the primary stays. */
    CHECK(tilefinch_settings_save(profile, torn_path)
          && tilefinch_settings_save(profile, torn_path)
          && file_present(torn_path) && file_present(torn_backup)
          && chmod(torn_path, 0) == 0);
    TilefinchSettings *transient = browser_profile_create(&budget);
    bool transient_loaded = transient != NULL
        && tilefinch_settings_load(transient, torn_path)
        && tilefinch_settings_bookmark_count(transient) == 2;
    CHECK(chmod(torn_path, 0600) == 0);
    CHECK(transient_loaded && file_present(torn_path));
    browser_profile_destroy(transient);
    /* Refuse only the primary's allocation, letting the older backup
       load. Subsequent successful storage I/O is not authority to save
       the stale image, even across several ordinary autosave attempts. */
    CHECK(tilefinch_settings_add_bookmark(
              profile, "https://recent.example/bookmark", "Newer")
          && tilefinch_settings_save(profile, torn_path));
    transient = browser_profile_create(&budget);
    CHECK(transient != NULL);
    budget_inject_failure_after(&budget, 0);
    CHECK(tilefinch_settings_load(transient, torn_path)
          && tilefinch_settings_bookmark_count(transient) == 2);
    tilefinch_settings_set_page_font_percent(transient, 140);
    CHECK(!tilefinch_settings_save(transient, torn_path)
          && !tilefinch_settings_save(transient, torn_path));
    CHECK(tilefinch_settings_load(transient, torn_path)
          && tilefinch_settings_bookmark_count(transient) == 3
          && tilefinch_settings_save(transient, torn_path));
    browser_profile_destroy(transient);
    CHECK(tilefinch_settings_remove_bookmark(profile, "https://recent.example/bookmark")
          && tilefinch_settings_save(profile, torn_path)
          && tilefinch_settings_save(profile, torn_path));
    /* A refused save reads the unread generation again. While it stays
       unreadable, or once it reads intact without being adopted, saving is
       refused; once it is confirmed absent saving resumes, keeping the
       backup this run loaded from. */
    CHECK(chmod(torn_path, 0) == 0);
    TilefinchSettings *unread = browser_profile_create(&budget);
    bool unread_refused = unread != NULL
        && tilefinch_settings_load(unread, torn_path)
        && tilefinch_settings_save_blocked(unread)
        && !browser_profile_recheck_unread(unread, torn_path)
        && tilefinch_settings_save_blocked(unread)
        && !tilefinch_settings_save(unread, torn_path);
    CHECK(chmod(torn_path, 0600) == 0);
    CHECK(unread_refused && remove(torn_path) == 0
          && browser_profile_recheck_unread(unread, torn_path)
          && !tilefinch_settings_save_blocked(unread)
          && tilefinch_settings_save(unread, torn_path)
          && file_present(torn_backup));
    browser_profile_destroy(unread);
    CHECK(tilefinch_settings_save(profile, torn_path));
    unread = browser_profile_create(&budget);
    CHECK(unread != NULL);
    budget_inject_failure_after(&budget, 0);
    CHECK(tilefinch_settings_load(unread, torn_path)
          && tilefinch_settings_save_blocked(unread)
          && !browser_profile_recheck_unread(unread, torn_path)
          && !tilefinch_settings_save(unread, torn_path)
          && !browser_profile_recheck_unread(unread, torn_path)
          && tilefinch_settings_save_blocked(unread));
    browser_profile_destroy(unread);
    /* A syntactically valid prefix without its terminating newline is a torn
       primary too. It must not be accepted with defaulted-away tail records
       while a complete backup is available. */
    FILE *truncated_primary = fopen(torn_path, "wb");
    CHECK(truncated_primary != NULL
          && fputs("TILEFINCH_PROFILE\t1\nUI\t1\t100", truncated_primary)
                 >= 0
          && fclose(truncated_primary) == 0);
    TilefinchSettings *truncated = browser_profile_create(&budget);
    CHECK(truncated != NULL && tilefinch_settings_load(truncated, torn_path)
          && tilefinch_settings_ui_scale(truncated) == 2
          && tilefinch_settings_page_font_percent(truncated) == 125
          && tilefinch_settings_history_count(truncated) == 100
          && !file_present(torn_path));
    browser_profile_destroy(truncated);
    /* Even a newline-aligned prefix is incomplete without the authenticated
       end marker; fall back instead of re-enabling omitted tail policies. */
    FILE *aligned_primary = fopen(torn_path, "wb");
    CHECK(aligned_primary != NULL
          && fputs("TILEFINCH_PROFILE\t1\nUI\t1\t100\t0\n",
                   aligned_primary) >= 0
          && fclose(aligned_primary) == 0);
    TilefinchSettings *aligned = browser_profile_create(&budget);
    CHECK(aligned != NULL && tilefinch_settings_load(aligned, torn_path)
          && tilefinch_settings_ui_scale(aligned) == 2
          && tilefinch_settings_page_font_percent(aligned) == 125
          && tilefinch_settings_javascript_enabled(aligned) == false
          && !file_present(torn_path));
    browser_profile_destroy(aligned);
    /* With both generations gone the load fails instead of inventing one. */
    CHECK(remove(torn_backup) == 0);
    TilefinchSettings *absent = browser_profile_create(&budget);
    CHECK(absent != NULL && !tilefinch_settings_load(absent, torn_path)
          && !tilefinch_settings_load_without_content_blocker_sites(
                 absent, torn_path));
    browser_profile_destroy(absent);

    char recovery_path[160];
    snprintf(recovery_path, sizeof(recovery_path), "%s.recovery", path);
    CHECK(!browser_recovery_save(
              recovery_path, "file:/not-a-page", 4));
    CHECK(browser_recovery_save(
              recovery_path, "https://example.test/path?q=1", 1234));
    TilefinchRecoveryCheckpoint checkpoint = {0};
    CHECK(browser_recovery_load(recovery_path, &checkpoint)
          && strcmp(
                 checkpoint.url,
                 "https://example.test/path?q=1") == 0
          && checkpoint.scroll_y == 1234);
    char recovery_temporary[170], recovery_aside[170];
    snprintf(recovery_temporary, sizeof(recovery_temporary), "%s.tmp", recovery_path);
    snprintf(recovery_aside, sizeof(recovery_aside), "%s.old", recovery_path);
    /* FAT stopped between moving the old record and installing its
       replacement. The stage has never been committed. */
    CHECK(rename(recovery_path, recovery_aside) == 0
          && browser_recovery_save(recovery_temporary, "https://example.test/new", 7)
          && browser_recovery_load(recovery_path, &checkpoint)
          && checkpoint.scroll_y == 1234);
    FILE *corrupt = fopen(recovery_path, "wb");
    CHECK(corrupt != NULL
          && fputs(
                 "TILEFINCH_RECOVERY\t1\n"
                 "N\thttps://example.test/path\t1234\t00000000\n",
                 corrupt) >= 0
          && fclose(corrupt) == 0);
    CHECK(!browser_recovery_load(recovery_path, &checkpoint)
          && checkpoint.url[0] == '\0');
    CHECK(browser_recovery_save(recovery_temporary, "https://example.test/", 1)
          && browser_recovery_save(recovery_aside, "https://example.test/", 2)
          && browser_recovery_clear(recovery_path)
          && !file_present(recovery_temporary) && !file_present(recovery_aside)
          && browser_recovery_clear(recovery_path));
    CHECK(!browser_recovery_load(recovery_path, &checkpoint)
          && !browser_recovery_save(recovery_path, "https://tilefinch.local:443/home", 9));
    CHECK(test_recovery_policy(profile, recovery_path) == 0);

    remove(path);
    CHECK(tilefinch_settings_set_reader_site_always(
        loaded, "https://wikipedia.org/", false));
    tilefinch_settings_set_remember_reader_site_scale(loaded, false);
    CHECK(!tilefinch_settings_remember_reader_site_scale(loaded)
          && tilefinch_settings_reader_site_count(loaded) == 0
          && !tilefinch_settings_reader_site_font_percent(
                 loaded, "https://wikipedia.org/", &reader_percent));
    browser_profile_destroy(loaded);
    browser_profile_destroy(profile);
    CHECK(budget.current == 0);
    puts("browser-profile-tests: ok");
    return 0;
}

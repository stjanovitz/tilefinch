#include "tilefinch/session.h"
#include "tilefinch/content_security_policy.h"
#include "tilefinch/fetch.h"
#include "tilefinch/script_loader.h"
#include "tilefinch/url.h"

#include <stdio.h>
#include <string.h>

#define CHECK(condition) do {                                                \
    if (!(condition)) {                                                      \
        fprintf(stderr, "SESSION CHECK failed at %s:%d: %s\n",             \
                __FILE__, __LINE__, #condition);                             \
        return 1;                                                            \
    }                                                                        \
} while (0)

static bool contains_cookie(const char *header, const char *name)
{
    size_t length = strlen(name);
    const char *at = header;
    while ((at = strstr(at, name)) != NULL) {
        bool start = at == header
            || (at - header >= 2 && at[-1] == ' ' && at[-2] == ';');
        if (start && at[length] == '=') return true;
        at += length;
    }
    return false;
}

static int test_security_site_state(Budget *budget)
{
    size_t baseline = budget->current;
    BrowserSession session;
    char output[TILEFINCH_URL_SERIALIZED_LIMIT];
    CHECK(browser_session_init(&session, budget, 32u * 1024u));
    char hint_tokens[BROWSER_CLIENT_HINT_TOKEN_LIMIT] = "stale";
    char hint_origin[BROWSER_ORIGIN_LIMIT] = "stale";
    CHECK(!browser_session_client_hints_get(
              &session, "https://hints.test/first",
              hint_tokens, sizeof(hint_tokens),
              hint_origin, sizeof(hint_origin))
          && hint_tokens[0] == '\0' && hint_origin[0] == '\0'
          && browser_session_client_hints_put(
              &session, "https://hints.test/first",
              "Sec-CH-UA-Arch, Sec-CH-UA-Bitness")
          && browser_session_client_hints_get(
              &session, "https://hints.test/another/path",
              hint_tokens, sizeof(hint_tokens),
              hint_origin, sizeof(hint_origin))
          && strcmp(hint_tokens,
                    "Sec-CH-UA-Arch, Sec-CH-UA-Bitness") == 0
          && strcmp(hint_origin, "https://hints.test") == 0
          && !browser_session_client_hints_put(
              &session, "http://untrustworthy.test/", "Sec-CH-UA-Arch"));
    CHECK(!browser_session_mixed_content_site_allowed(
              &session, "https://page.test/")
          && browser_session_set_mixed_content_site_allowed(
              &session, "https://page.test/path", true)
          && browser_session_mixed_content_site_allowed(
              &session, "https://sub.page.test/other")
          && browser_session_set_mixed_content_site_allowed(
              &session, "https://page.test/", false)
          && !browser_session_mixed_content_site_allowed(
              &session, "https://page.test/"));

    static const char hsts[] =
        "strict-transport-security: max-age=3600; includeSubDomains\n";
    CHECK(browser_session_hsts_observe(
              &session, "https://secure.test/", hsts, sizeof(hsts) - 1u)
          && browser_session_hsts_upgrade_url(
              &session, "http://secure.test/a", output, sizeof(output))
          && strcmp(output, "https://secure.test/a") == 0
          && browser_session_hsts_upgrade_url(
              &session, "http://sub.secure.test/b", output, sizeof(output))
          && strcmp(output, "https://sub.secure.test/b") == 0);
    static const char remove[] =
        "strict-transport-security: max-age=0\n";
    CHECK(browser_session_hsts_observe(
              &session, "https://unrelated.test/", remove,
              sizeof(remove) - 1u)
          && browser_session_hsts_upgrade_url(
              &session, "http://secure.test/still-retained",
              output, sizeof(output))
          && strcmp(output,
                    "https://secure.test/still-retained") == 0);
    CHECK(browser_session_hsts_observe(
              &session, "https://secure.test/", remove,
              sizeof(remove) - 1u)
          && browser_session_hsts_upgrade_url(
              &session, "http://secure.test/a", output, sizeof(output))
          && strcmp(output, "http://secure.test/a") == 0);
    CHECK(!browser_session_hsts_observe(
        &session, "http://insecure.test/", hsts, sizeof(hsts) - 1u));

    /* A navigation's redirect hop may be up to 8,191 bytes (a sign-in
       hand-over's one-time token). HSTS reads such a hop's host from the
       whole address and upgrades it whole, so it never goes out in clear
       text; the ordinary function refuses an address that long, and an
       upgrade that would pass the hop's bound is refused, not cut. */
    static char long_http[TILEFINCH_URL_LONG_LIMIT];
    static char long_output[TILEFINCH_URL_LONG_LIMIT];
    static const char long_prefix[] = "http://hop.long-hsts.test/setsid?t=";
    const size_t long_prefix_length = sizeof(long_prefix) - 1u;
    CHECK(browser_session_hsts_observe(
        &session, "https://long-hsts.test/", hsts, sizeof(hsts) - 1u));
    memcpy(long_http, long_prefix, long_prefix_length);
    memset(long_http + long_prefix_length, 't', 7000u - long_prefix_length);
    long_http[7000] = '\0';
    CHECK(browser_session_hsts_upgrade_url_long(
              &session, long_http, long_output, sizeof(long_output))
          && strncmp(long_output, "https://hop.long-hsts.test/setsid?t=",
                     long_prefix_length + 1u) == 0
          && strlen(long_output) == 7001u
          && strspn(long_output + long_prefix_length + 1u, "t")
                 == 7000u - long_prefix_length);
    CHECK(!browser_session_hsts_upgrade_url(
        &session, long_http, output, sizeof(output)));
    memset(long_http + long_prefix_length, 't',
           TILEFINCH_URL_LONG_LIMIT - 1u - long_prefix_length);
    long_http[TILEFINCH_URL_LONG_LIMIT - 1u] = '\0';
    CHECK(!browser_session_hsts_upgrade_url_long(
        &session, long_http, long_output, sizeof(long_output)));
    /* Positive control: the same length off the HSTS list stays as it is. */
    memcpy(long_http, "http://hop.plain-long.test/setsid?t=",
           long_prefix_length + 1u);
    long_http[TILEFINCH_URL_LONG_LIMIT - 1u] = '\0';
    CHECK(browser_session_hsts_upgrade_url_long(
              &session, long_http, long_output, sizeof(long_output))
          && strcmp(long_output, long_http) == 0);

    /* RFC 6797 permits a quoted directive-value. The first STS field is
       authoritative; later fields must neither revoke nor repair it. */
    static const char quoted[] =
        "strict-transport-security: ; max-age=\"3600\"; "
        "includeSubDomains;\n";
    CHECK(browser_session_hsts_observe(
              &session, "https://quoted.test/", quoted,
              sizeof(quoted) - 1u)
          && browser_session_hsts_upgrade_url(
              &session, "http://child.quoted.test/a", output,
              sizeof(output))
          && strcmp(output, "https://child.quoted.test/a") == 0);
    static const char first_field_wins[] =
        "strict-transport-security: max-age=3600\n"
        "strict-transport-security: max-age=0\n";
    CHECK(browser_session_hsts_observe(
              &session, "https://first.test/", first_field_wins,
              sizeof(first_field_wins) - 1u)
          && browser_session_hsts_upgrade_url(
              &session, "http://first.test/a", output, sizeof(output))
          && strcmp(output, "https://first.test/a") == 0);

    /* Duplicate known directives and a valued includeSubDomains violate the
       field grammar. They must not create or modify state. */
    static const char duplicate_max_age[] =
        "strict-transport-security: max-age=3600; max-age=0\n";
    static const char valued_subdomains[] =
        "strict-transport-security: max-age=3600; includeSubDomains=yes\n";
    static const char duplicate_unknown[] =
        "strict-transport-security: max-age=3600; future=one; future=two\n";
    CHECK(!browser_session_hsts_observe(
              &session, "https://duplicate.test/", duplicate_max_age,
              sizeof(duplicate_max_age) - 1u)
          && browser_session_hsts_upgrade_url(
              &session, "http://duplicate.test/a", output, sizeof(output))
          && strcmp(output, "http://duplicate.test/a") == 0
          && !browser_session_hsts_observe(
              &session, "https://valued.test/", valued_subdomains,
              sizeof(valued_subdomains) - 1u)
          && browser_session_hsts_upgrade_url(
              &session, "http://valued.test/a", output, sizeof(output))
          && strcmp(output, "http://valued.test/a") == 0
          && !browser_session_hsts_observe(
              &session, "https://unknown.test/", duplicate_unknown,
              sizeof(duplicate_unknown) - 1u)
          && browser_session_hsts_upgrade_url(
              &session, "http://unknown.test/a", output, sizeof(output))
          && strcmp(output, "http://unknown.test/a") == 0);
    CHECK(browser_session_set_mixed_content_site_allowed(
        &session, "https://restart.test/", true));
    browser_session_destroy(&session);
    /* A new browser session is the restart boundary: compatibility authority
       must not leak across it even though unrelated profile data persists. */
    CHECK(browser_session_init(&session, budget, 32u * 1024u)
          && !browser_session_mixed_content_site_allowed(
                 &session, "https://restart.test/"));
    browser_session_destroy(&session);
    CHECK(budget->current == baseline);
    return 0;
}

static int test_redacted_cookie_seed(Budget *budget)
{
    size_t baseline = budget->current;
    BrowserCookieSeedEntry seed[] = {
        {
            .domain = "target.test", .path = "/",
            .name = "cf_clearance", .value_length = 12,
            .host_only = true, .secure = true, .http_only = true,
            .same_site = BROWSER_COOKIE_SAME_SITE_NONE,
            .creation_sequence = 4
        },
        {
            .domain = "target.test", .path = "/nested",
            .name = "empty", .value_length = 0,
            .secure = true, .same_site = BROWSER_COOKIE_SAME_SITE_NONE,
            .partitioned = true,
            .partition_key = "https://top-a.test",
            .creation_sequence = 9
        }
    };
    BrowserSession seeded;
    char header[256];
    TilefinchRequestContext context = {
        .target_url = "https://target.test/nested/page",
        .initiator_url = "https://top-a.test/start",
        .top_level_url = "https://top-a.test/start",
        .method = "GET", .mode = TILEFINCH_REQUEST_MODE_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_FETCH
    };
    CHECK(browser_session_init(&seeded, budget, 32u * 1024u)
          && browser_session_cookie_import_redacted_seed(
                 &seeded, seed, sizeof(seed) / sizeof(seed[0]))
          && seeded.cookie_clock == 9 && seeded.cookie_bytes == 12
          && seeded.cookies[0].expires_at == 0
          && seeded.cookies[0].value != NULL
          && strcmp(seeded.cookies[0].value, "xxxxxxxxxxxx") == 0
          && seeded.cookies[1].value != NULL
          && strcmp(seeded.cookies[1].value, "") == 0
          && browser_session_cookie_header_context(
                 &seeded, &context, header, sizeof(header))
          && strcmp(header, "empty=") == 0
          && browser_session_set_third_party_cookie_site_allowed(
                 &seeded, context.top_level_url, true)
          && browser_session_cookie_header_context(
                 &seeded, &context, header, sizeof(header))
          && strcmp(header, "empty=; cf_clearance=xxxxxxxxxxxx") == 0);
    /* Import is an empty-jar operation, including for a zero-entry seed. */
    CHECK(!browser_session_cookie_import_redacted_seed(&seeded, NULL, 0));
    browser_session_destroy(&seeded);
    CHECK(budget->current == baseline);

    BrowserSession empty;
    CHECK(browser_session_init(&empty, budget, 32u * 1024u)
          && browser_session_cookie_import_redacted_seed(&empty, NULL, 0)
          && empty.cookie_bytes == 0 && empty.cookie_clock == 0);
    browser_session_destroy(&empty);
    CHECK(budget->current == baseline);

    BrowserSession transactional;
    CHECK(browser_session_init(&transactional, budget, 32u * 1024u));
    size_t initialized = budget->current;
    budget_inject_failure_after(budget, 1);
    CHECK(!browser_session_cookie_import_redacted_seed(
        &transactional, seed, sizeof(seed) / sizeof(seed[0])));
    budget_clear_failure_injection(budget);
    CHECK(transactional.cookie_bytes == 0
          && transactional.cookie_clock == 0
          && budget->current == initialized);
    for (size_t i = 0; i < transactional.cookie_capacity; i++) {
        CHECK(transactional.cookies[i].value == NULL);
    }
    BrowserCookieSeedEntry malformed[2];
    memcpy(malformed, seed, sizeof(malformed));
    malformed[1].creation_sequence = malformed[0].creation_sequence;
    CHECK(!browser_session_cookie_import_redacted_seed(
              &transactional, malformed, 2)
          && transactional.cookie_bytes == 0
          && transactional.cookie_clock == 0);
    memcpy(malformed, seed, sizeof(malformed));
    memset(malformed[0].domain, 'a', sizeof(malformed[0].domain));
    CHECK(!browser_session_cookie_import_redacted_seed(
              &transactional, malformed, 2)
          && transactional.cookie_bytes == 0
          && transactional.cookie_clock == 0);
    memcpy(malformed, seed, sizeof(malformed));
    malformed[1].creation_sequence = SIZE_MAX;
    CHECK(!browser_session_cookie_import_redacted_seed(
              &transactional, malformed, 2)
          && transactional.cookie_bytes == 0
          && transactional.cookie_clock == 0);
    browser_session_destroy(&transactional);
    CHECK(budget->current == baseline);

    BrowserCookieSeedEntry rollover_seed[2];
    memcpy(rollover_seed, seed, sizeof(rollover_seed));
    rollover_seed[0].creation_sequence = 1;
    rollover_seed[1].creation_sequence = SIZE_MAX - 1;
    BrowserSession rollover;
    CHECK(browser_session_init(&rollover, budget, 32u * 1024u)
          && browser_session_cookie_import_redacted_seed(
                 &rollover, rollover_seed, 2)
          && browser_session_cookie_set_http(
                 &rollover, "https://target.test/", "new-a=1; Path=/")
          && browser_session_cookie_set_http(
                 &rollover, "https://target.test/", "new-b=2; Path=/")
          && rollover.cookie_clock == 4);
    bool sequences[5] = {false};
    for (size_t i = 0; i < rollover.cookie_capacity; i++) {
        if (rollover.cookies[i].value == NULL) continue;
        size_t sequence = rollover.cookies[i].creation_sequence;
        CHECK(sequence >= 1 && sequence <= 4 && !sequences[sequence]);
        sequences[sequence] = true;
    }
    CHECK(sequences[1] && sequences[2] && sequences[3] && sequences[4]);
    browser_session_destroy(&rollover);
    CHECK(budget->current == baseline);
    return 0;
}

/* Parser-inserted and dynamic module loads both record responses through
   script_module_cache_record(); what it stores must satisfy the module-map
   match with the response's cache policy and Referrer-Policy. */
static int test_module_cache_record_from_fetch(void)
{
    Budget budget;
    budget_init(&budget, 512u * 1024u);
    BrowserSession session;
    CHECK(browser_session_init(&session, &budget, 16u * 1024u));
    static char source[] = "export const value = 1;";
    static const char headers[] =
        "cache-control: max-age=60\nreferrer-policy: origin\n";
    FetchResult fetch = {0};
    fetch.data = source;
    fetch.length = sizeof(source) - 1u;
    fetch.status_code = 200;
    snprintf(fetch.content_type, sizeof(fetch.content_type),
             "text/javascript");
    memcpy(fetch.response_headers, headers, sizeof(headers) - 1u);
    fetch.response_headers_length = sizeof(headers) - 1u;
    const char *url = "https://cdn.test/module.js";
    const char *origin = "https://document.test";
    const char *top = "https://document.test/page";

    FetchResult empty = fetch;
    empty.length = 0;
    CHECK(!script_module_cache_record(
        &session, url, url, origin, top, false,
        TILEFINCH_CREDENTIALS_SAME_ORIGIN, &empty, false, 10));
    CHECK(script_module_cache_record(
        &session, url, url, origin, top, false,
        TILEFINCH_CREDENTIALS_SAME_ORIGIN, &fetch, false, 10));
    const BrowserCacheEntry *entry = NULL;
    CHECK(browser_session_cache_match_module(
        &session, url, origin, top, false,
        TILEFINCH_CREDENTIALS_SAME_ORIGIN, 11, &entry) == BROWSER_CACHE_FRESH
          && entry != NULL
          && entry->module_javascript_mime_validated
          && strcmp(entry->module_response_referrer_policy, "origin") == 0);
    CHECK(script_module_cache_record(
        &session, url, url, origin, top, false,
        TILEFINCH_CREDENTIALS_SAME_ORIGIN, &fetch, true, 20));
    browser_session_destroy(&session);
    CHECK(budget.current == 0);
    return 0;
}

static int test_module_cache_provenance(void)
{
    Budget budget;
    budget_init(&budget, 512u * 1024u);
    BrowserSession session;
    CHECK(browser_session_init(&session, &budget, 16u * 1024u));
    static const unsigned char source[] = "export const value = 1;";
    const char *request_url = "https://cdn.test/root.js";
    const char *origin = "https://document.test";
    CHECK(browser_session_cache_put_http(
        &session, request_url, source, sizeof(source) - 1,
        "\"classic\"", NULL, "text/javascript", "max-age=60", NULL, 1));
    CHECK(browser_session_cache_match_module(
        &session, request_url, origin, origin, false,
        TILEFINCH_CREDENTIALS_SAME_ORIGIN,
        2, NULL) == BROWSER_CACHE_MISS);

    char effective_url[] = "https://cdn.test/final/root.js";
    char initiator_origin[] = "https://document.test";
    BrowserModuleCacheProvenance provenance = {
        .effective_url = effective_url,
        .initiator_origin = initiator_origin,
        .top_level_url = "https://document.test/page",
        .response_referrer_policy = "origin",
        .credentials = TILEFINCH_CREDENTIALS_SAME_ORIGIN,
        .cors_validated = true,
        .javascript_mime_validated = true,
        .referrer_policy_header_present = true
    };
    CHECK(browser_session_cache_put_http_module(
        &session, request_url, source, sizeof(source) - 1,
        "\"module\"", NULL, "Text/JavaScript; charset=utf-8",
        "max-age=60", " Origin, ACCEPT-ENCODING ", 10, &provenance));
    effective_url[8] = 'X';
    initiator_origin[8] = 'X';
    const BrowserCacheEntry *entry = NULL;
    CHECK(browser_session_cache_match_module(
        &session, request_url, origin, "https://document.test/page", false,
        TILEFINCH_CREDENTIALS_SAME_ORIGIN,
        11, &entry) == BROWSER_CACHE_FRESH
          && entry != NULL
          && strcmp(entry->module_effective_url,
                    "https://cdn.test/final/root.js") == 0
          && strcmp(entry->module_initiator_origin, origin) == 0
          && strcmp(entry->module_response_referrer_policy, "origin") == 0
          && !entry->module_cors_redirect_origin_tainted);
    CHECK(browser_session_cache_match_module(
        &session, request_url, origin, "https://other-top.test/page", false,
        TILEFINCH_CREDENTIALS_SAME_ORIGIN, 11, NULL)
        == BROWSER_CACHE_MISS);
    CHECK(browser_session_cache_match_module(
        &session, request_url, "null", "https://document.test/page", true,
        TILEFINCH_CREDENTIALS_SAME_ORIGIN, 11, NULL)
        == BROWSER_CACHE_MISS);
    BrowserModuleCacheProvenance opaque_provenance = provenance;
    opaque_provenance.initiator_origin = "null";
    opaque_provenance.initiator_opaque = true;
    CHECK(!browser_session_cache_put_http_module(
        &session, "https://cdn.test/opaque.js", source,
        sizeof(source) - 1, NULL, NULL, "text/javascript",
        "max-age=60", NULL, 11, &opaque_provenance));
    CHECK(browser_session_cache_match_module(
        &session, request_url, "https://other.test",
        "https://document.test/page", false,
        TILEFINCH_CREDENTIALS_SAME_ORIGIN, 11, NULL) == BROWSER_CACHE_MISS);
    CHECK(browser_session_cache_match_module(
        &session, request_url, origin, "https://document.test/page", false,
        TILEFINCH_CREDENTIALS_INCLUDE,
        11, NULL) == BROWSER_CACHE_MISS);

    BrowserModuleCacheProvenance revalidated = {
        .effective_url = "https://cdn.test/new-final/root.js",
        .initiator_origin = origin,
        .top_level_url = "https://document.test/page",
        .response_referrer_policy = "no-referrer",
        .credentials = TILEFINCH_CREDENTIALS_SAME_ORIGIN,
        .cors_validated = true,
        .cors_redirect_origin_tainted = true,
        .javascript_mime_validated = true,
        .referrer_policy_header_present = false
    };
    CHECK(browser_session_cache_revalidate_module(
        &session, request_url, "max-age=120",
        "accept-encoding, ORIGIN", 20, &revalidated));
    CHECK(browser_session_cache_match_module(
        &session, request_url, origin, "https://document.test/page", false,
        TILEFINCH_CREDENTIALS_SAME_ORIGIN,
        21, &entry) == BROWSER_CACHE_FRESH
          && entry != NULL
          && strcmp(entry->module_effective_url,
                    revalidated.effective_url) == 0
          && strcmp(entry->module_response_referrer_policy, "origin") == 0
          && entry->module_cors_redirect_origin_tainted);

    revalidated.referrer_policy_header_present = true;
    CHECK(browser_session_cache_revalidate_module(
        &session, request_url, NULL, NULL, 22, &revalidated));
    CHECK(browser_session_cache_match_module(
        &session, request_url, origin, "https://document.test/page", false,
        TILEFINCH_CREDENTIALS_SAME_ORIGIN,
        23, &entry) == BROWSER_CACHE_FRESH
          && strcmp(entry->module_response_referrer_policy,
                    "no-referrer") == 0);
    revalidated.response_referrer_policy = "";
    CHECK(browser_session_cache_revalidate_module(
        &session, request_url, NULL, NULL, 24, &revalidated));
    CHECK(browser_session_cache_match_module(
        &session, request_url, origin, "https://document.test/page", false,
        TILEFINCH_CREDENTIALS_SAME_ORIGIN,
        25, &entry) == BROWSER_CACHE_FRESH
          && entry->module_response_referrer_policy[0] == '\0');
    revalidated.response_referrer_policy = "invalid-policy";
    CHECK(!browser_session_cache_revalidate_module(
        &session, request_url, NULL, NULL, 26, &revalidated));

    CHECK(browser_session_cache_revalidate(
        &session, request_url, "max-age=120", NULL, 30));
    CHECK(browser_session_cache_match_module(
        &session, request_url, origin, "https://document.test/page", false,
        TILEFINCH_CREDENTIALS_SAME_ORIGIN,
        31, NULL) == BROWSER_CACHE_MISS);
    CHECK(!browser_session_cache_put_http_module(
        &session, request_url, source, sizeof(source) - 1,
        NULL, NULL, "text/javascript", "max-age=60",
        "Origin, X-Unsupported", 40, &revalidated));

    BrowserModuleCacheProvenance fragment_provenance = {
        .effective_url = "https://cdn.test/final/root.js#response-a",
        .initiator_origin = origin,
        .top_level_url = "https://document.test/page",
        .credentials = TILEFINCH_CREDENTIALS_SAME_ORIGIN,
        .cors_validated = true,
        .javascript_mime_validated = true
    };
    CHECK(browser_session_cache_put_http_module(
        &session, "https://cdn.test/root.js#a", source,
        sizeof(source) - 1, NULL, NULL, "text/javascript",
        "immutable", NULL, 50, &fragment_provenance));
    CHECK(browser_session_cache_match_module(
        &session, "https://cdn.test/root.js#a", origin,
        "https://document.test/page", false,
        TILEFINCH_CREDENTIALS_SAME_ORIGIN, 51,
        &entry) == BROWSER_CACHE_FRESH
          && entry != NULL
          && strcmp(entry->module_effective_url,
                    fragment_provenance.effective_url) == 0);
    CHECK(browser_session_cache_match_module(
        &session, "https://cdn.test/root.js#b", origin,
        "https://document.test/page", false,
        TILEFINCH_CREDENTIALS_SAME_ORIGIN, 51,
        NULL) == BROWSER_CACHE_MISS);
    browser_session_destroy(&session);
    CHECK(budget.current == 0 && budget.external_reserved == 0);
    return 0;
}

static int test_response_cache_provenance(void)
{
    Budget budget;
    budget_init(&budget, 512u * 1024u);
    BrowserSession session;
    CHECK(browser_session_init(&session, &budget, 16u * 1024u));
    static const unsigned char body[] = "stylesheet-body";
    const char *request_url = "https://document.test/assets/site.css";
    CHECK(browser_session_cache_put_http(
        &session, request_url, body, sizeof(body) - 1u,
        "\"style-v1\"", NULL, "text/css", "max-age=60", NULL, 1));

    const BrowserCacheEntry *entry = browser_session_cache_lookup(
        &session, request_url);
    CHECK(entry != NULL && !entry->response_url_known
          && !entry->response_referrer_policy_known
          && entry->response_url == NULL
          && entry->response_referrer_policy[0] == '\0');
    unsigned char *retained_data = entry->data;
    BrowserSharedBody *retained_body = entry->body;

    /* The overwhelmingly common no-redirect case retains exact provenance
       without allocating, even when the next allocation is forced to fail. */
    budget_inject_failure_after(&budget, 0);
    CHECK(browser_session_cache_set_response_provenance(
        &session, request_url, request_url, ""));
    budget_clear_failure_injection(&budget);
    entry = browser_session_cache_lookup(&session, request_url);
    CHECK(entry != NULL && entry->response_url_known
          && entry->response_referrer_policy_known
          && entry->response_url == NULL
          && entry->response_referrer_policy[0] == '\0'
          && entry->data == retained_data && entry->body == retained_body);

    char first_redirect[] =
        "https://static.test/styles/first/site.css";
    CHECK(browser_session_cache_set_response_provenance(
        &session, request_url, first_redirect, "origin"));
    first_redirect[8] = 'X';
    entry = browser_session_cache_lookup(&session, request_url);
    CHECK(entry != NULL && entry->response_url_known
          && entry->response_referrer_policy_known
          && strcmp(entry->response_url,
                    "https://static.test/styles/first/site.css") == 0
          && strcmp(entry->response_referrer_policy, "origin") == 0);

    const char *second_redirect =
        "https://static.test/styles/second/site.css";
    CHECK(browser_session_cache_set_response_provenance(
        &session, request_url, second_redirect, "no-referrer"));
    entry = browser_session_cache_lookup(&session, request_url);
    CHECK(entry != NULL
          && strcmp(entry->response_url, second_redirect) == 0
          && strcmp(entry->response_referrer_policy, "no-referrer") == 0);

    /* Ordinary HTTP revalidation updates freshness but retains the response
       provenance for the combined representation. */
    CHECK(browser_session_cache_revalidate(
        &session, request_url, "max-age=120", NULL, 20));
    entry = browser_session_cache_lookup(&session, request_url);
    CHECK(entry != NULL && entry->response_url_known
          && entry->response_referrer_policy_known
          && strcmp(entry->response_url, second_redirect) == 0
          && strcmp(entry->response_referrer_policy, "no-referrer") == 0
          && entry->data == retained_data && entry->body == retained_body);

    /* The compatibility URL-only API can retain its historical URL evidence,
       but must explicitly make response-policy provenance unknown. */
    CHECK(browser_session_cache_set_response_url(
        &session, request_url, second_redirect));
    entry = browser_session_cache_lookup(&session, request_url);
    CHECK(entry != NULL && entry->response_url_known
          && !entry->response_referrer_policy_known
          && strcmp(entry->response_url, second_redirect) == 0
          && entry->response_referrer_policy[0] == '\0');

    CHECK(browser_session_cache_set_response_provenance(
        &session, request_url, second_redirect, "strict-origin"));
    CHECK(!browser_session_cache_set_response_provenance(
        &session, request_url, second_redirect, "STRICT-ORIGIN"));
    entry = browser_session_cache_lookup(&session, request_url);
    CHECK(entry != NULL && !entry->response_url_known
          && !entry->response_referrer_policy_known
          && entry->response_url == NULL
          && entry->response_referrer_policy[0] == '\0'
          && entry->data == retained_data && entry->body == retained_body);

    CHECK(browser_session_cache_set_response_provenance(
        &session, request_url, second_redirect, "same-origin"));
    CHECK(!browser_session_cache_set_response_provenance(
        &session, request_url, "data:text/css,body{}", "origin"));
    entry = browser_session_cache_lookup(&session, request_url);
    CHECK(entry != NULL && !entry->response_url_known
          && !entry->response_referrer_policy_known
          && entry->response_url == NULL
          && entry->response_referrer_policy[0] == '\0');

    /* A changed redirect requires one URL copy.  If it cannot be made, old
       URL and policy evidence are both discarded while the body survives. */
    CHECK(browser_session_cache_set_response_provenance(
        &session, request_url, second_redirect, "origin"));
    budget_inject_failure_after(&budget, 0);
    CHECK(!browser_session_cache_set_response_provenance(
        &session, request_url,
        "https://static.test/styles/third/site.css", "no-referrer"));
    budget_clear_failure_injection(&budget);
    entry = browser_session_cache_lookup(&session, request_url);
    CHECK(entry != NULL && !entry->response_url_known
          && !entry->response_referrer_policy_known
          && entry->response_url == NULL
          && entry->response_referrer_policy[0] == '\0'
          && entry->data == retained_data && entry->body == retained_body
          && entry->length == sizeof(body) - 1u
          && memcmp(entry->data, body, sizeof(body) - 1u) == 0);

    CHECK(browser_session_cache_set_response_provenance(
        &session, request_url, request_url,
        "strict-origin-when-cross-origin"));
    CHECK(browser_session_cache_clear_response_provenance(
        &session, request_url));
    entry = browser_session_cache_lookup(&session, request_url);
    CHECK(entry != NULL && !entry->response_url_known
          && !entry->response_referrer_policy_known
          && entry->response_url == NULL
          && entry->response_referrer_policy[0] == '\0'
          && !browser_session_cache_clear_response_provenance(
                 &session, "https://missing.test/style.css"));

    browser_session_destroy(&session);
    CHECK(budget.current == 0 && budget.external_reserved == 0);
    return 0;
}

static int test_bounded_site_adapter_state(Budget *budget)
{
    BrowserSession session;
    static const unsigned char payload[] = {
        0x01, 0x42, 0x00, 0x7f
    };
    unsigned char copy[sizeof(payload)] = {0};
    size_t length = 0;
    CHECK(browser_session_init(&session, budget, 16u * 1024u)
          && browser_session_site_adapter_state_put(
              &session, "fixture-adapter", payload, sizeof(payload), 100)
          && browser_session_site_adapter_state_get(
              &session, "fixture-adapter", copy, sizeof(copy), &length,
              125, 50)
          && length == sizeof(payload)
          && memcmp(copy, payload, sizeof(payload)) == 0);
    CHECK(browser_session_cookie_set_http(
              &session, "https://fixture.test/",
              "sid=changed; Path=/; Secure")
          && !browser_session_site_adapter_state_get(
              &session, "fixture-adapter", copy, sizeof(copy), &length,
              126, 50));
    CHECK(browser_session_site_adapter_state_put(
              &session, "fixture-adapter", payload, sizeof(payload), 200)
          && !browser_session_site_adapter_state_get(
              &session, "fixture-adapter", copy, sizeof(copy), &length,
              251, 50));
    /* A caller binding replaces the jar fingerprint: cookie changes keep
       the state, a different binding or a cookie clear drops it. */
    CHECK(browser_session_site_adapter_state_put_bound(
              &session, "fixture-adapter", payload, sizeof(payload), 300, 7)
          && browser_session_cookie_set_http(
              &session, "https://fixture.test/",
              "sid=again; Path=/; Secure")
          && browser_session_site_adapter_state_get_bound(
              &session, "fixture-adapter", copy, sizeof(copy), &length,
              301, 50, 7)
          && !browser_session_site_adapter_state_get_bound(
              &session, "fixture-adapter", copy, sizeof(copy), &length,
              301, 50, 8));
    browser_session_cookie_clear(&session);
    CHECK(!browser_session_site_adapter_state_get_bound(
        &session, "fixture-adapter", copy, sizeof(copy), &length, 302, 50, 7));
    browser_session_site_adapter_state_remove(
        &session, "fixture-adapter");
    CHECK(!browser_session_site_adapter_state_get(
        &session, "fixture-adapter", copy, sizeof(copy), &length,
        200, 0));
    browser_session_destroy(&session);
    return 0;
}

static int test_bounded_site_adapter_document_cache(Budget *budget)
{
    BrowserSession session;
    static const unsigned char first[] = "first generated page";
    static const unsigned char second[] = "second generated page";
    static const unsigned char third[] = "third generated page";
    BrowserSiteAdapterDocumentCacheView view = {0};
    TilefinchRequestContext authority = {
        .target_url = "https://fixture.test/",
        .top_level_url = "https://fixture.test/",
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_NAVIGATE,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_DOCUMENT,
        .top_level_navigation = true,
        .user_activated = true
    };
    CHECK(browser_session_init(&session, budget, 16u * 1024u)
          && browser_session_site_adapter_document_cache_put(
              &session, "fixture", "https://fixture.test/one", 1,
              &authority,
              first, sizeof(first), 100, 2, 200, "fixture", "", 100)
          && browser_session_site_adapter_document_cache_put(
              &session, "fixture", "https://fixture.test/two", 1,
              &authority,
              second, sizeof(second), 200, 3, 200, "fixture", "", 110)
          && browser_session_site_adapter_document_cache_get(
              &session, "fixture", "https://fixture.test/one", 1,
              &authority,
              120, 50, &view)
          && view.length == sizeof(first)
          && view.source_bytes == 100 && view.result_count == 2
          && memcmp(view.data, first, sizeof(first)) == 0);
    /* Touching the first entry makes the second the LRU victim. */
    CHECK(browser_session_site_adapter_document_cache_put(
              &session, "fixture", "https://fixture.test/three", 1,
              &authority,
              third, sizeof(third), 300, 4, 200, "fixture", "", 125)
          && !browser_session_site_adapter_document_cache_get(
              &session, "fixture", "https://fixture.test/two", 1,
              &authority,
              126, 50, &view)
          && browser_session_site_adapter_document_cache_get(
              &session, "fixture", "https://fixture.test/one", 1,
              &authority,
              126, 50, &view));
    /* An unrelated origin does not alter this request's Cookie header and
       therefore must not defeat an otherwise reusable provider document. */
    CHECK(browser_session_cookie_set_http(
              &session, "https://unrelated.test/",
              "other=present; Path=/; Secure")
          && browser_session_site_adapter_document_cache_get(
              &session, "fixture", "https://fixture.test/one", 1,
              &authority,
              127, 50, &view));
    CHECK(browser_session_cookie_set_http(
              &session, "https://fixture.test/",
              "sid=changed; Path=/; Secure")
          && !browser_session_site_adapter_document_cache_get(
              &session, "fixture", "https://fixture.test/one", 1,
              &authority,
              128, 50, &view));
    /* The removed first slot leaves a hole before the surviving entry. Exact
       replacement must still scan past that hole instead of retaining two
       entries with the same key. */
    CHECK(browser_session_site_adapter_document_cache_put(
              &session, "fixture", "https://fixture.test/three", 1,
              &authority,
              second, sizeof(second), 220, 5, 200, "fixture", "", 190));
    size_t matching_entries = 0;
    for (size_t i = 0;
         i < BROWSER_SITE_ADAPTER_DOCUMENT_CACHE_ENTRIES; i++) {
        BrowserSiteAdapterDocumentCacheEntry *entry =
            &session.site_adapter_document_cache[i];
        if (entry->valid
            && strcmp(entry->key, "https://fixture.test/three") == 0) {
            matching_entries++;
        }
    }
    CHECK(matching_entries == 1);
    CHECK(browser_session_site_adapter_document_cache_put(
              &session, "fixture", "https://fixture.test/fresh", 0,
              &authority,
              first, sizeof(first), 100, 2, 200, "fixture", "", 200)
          && !browser_session_site_adapter_document_cache_get(
              &session, "fixture", "https://fixture.test/fresh", 0,
              &authority,
              251, 50, &view));
    size_t reclaimed = browser_session_cache_reclaim(&session, SIZE_MAX);
    CHECK(reclaimed != 0);
    for (size_t i = 0;
         i < BROWSER_SITE_ADAPTER_DOCUMENT_CACHE_ENTRIES; i++) {
        CHECK(!session.site_adapter_document_cache[i].valid);
    }
    CHECK(browser_session_site_adapter_document_cache_put(
              &session, "fixture", "https://fixture.test/clear", 0,
              &authority,
              first, sizeof(first), 100, 2, 200, "fixture", "", 300));
    browser_session_cache_clear(&session);
    CHECK(!browser_session_site_adapter_document_cache_get(
              &session, "fixture", "https://fixture.test/clear", 0,
              &authority, 301, 50, &view));
    CHECK(browser_session_site_adapter_document_cache_put(
        &session, "facts", "https://fixture.test/one", 0, &authority,
        first, sizeof(first), 100, 2, 200, "fixture", "", 300)
        && browser_session_site_adapter_document_cache_put(
        &session, "pages", "https://fixture.test/one", 0, &authority,
        second, sizeof(second), 100, 2, 200, "fixture", "", 300));
    browser_session_site_adapter_document_cache_remove(
        &session, "facts", "https://fixture.test/one");
    CHECK(!browser_session_site_adapter_document_cache_get(
        &session, "facts", "https://fixture.test/one", 0, &authority, 301, 50, &view)
        && browser_session_site_adapter_document_cache_get(
        &session, "pages", "https://fixture.test/one", 0, &authority, 301, 50, &view)
        && view.length == sizeof(second));
    browser_session_destroy(&session);
    return 0;
}

/* The HttpOnly and Secure overwrite guards run on the exact-key path only.
   Eviction re-points an entry at a victim chosen by age, so victim selection
   has to apply the same two rules; otherwise a caller that may not overwrite
   a protected cookie directly can simply push it out of the jar and then
   create it fresh.  Both halves below drive the per-domain limit, which is
   the cheaper of the two eviction paths to reach from script. */
static int test_cookie_eviction_guard(Budget *budget)
{
    /* Script (from_http == false) must not retire an HttpOnly cookie. */
    BrowserSession http_only_session;
    static char header[BROWSER_COOKIE_HEADER_CAPACITY];
    static char script_view[BROWSER_COOKIE_HEADER_CAPACITY];
    char cookie[96];
    static const char *const http_only_url = "https://evict.test/";
    CHECK(browser_session_init(&http_only_session, budget, 32u * 1024u));
    CHECK(browser_session_cookie_set_http(
        &http_only_session, http_only_url,
        "sid=secret; Path=/; Secure; HttpOnly"));
    /* Enough scripted writes to overrun the per-domain limit several times:
       one slot is already held by the protected cookie. */
    for (size_t i = 0; i < BROWSER_COOKIE_PER_DOMAIN_LIMIT + 4u; i++) {
        int written = snprintf(cookie, sizeof(cookie),
                               "pad%02zu=v; Path=/", i);
        CHECK(written > 0 && (size_t) written < sizeof(cookie));
        CHECK(browser_session_cookie_set(
            &http_only_session, http_only_url, cookie));
    }
    CHECK(browser_session_cookie_header(
        &http_only_session, http_only_url, header, sizeof(header)));
    /* The eviction path really ran: the oldest scripted cookies are gone and
       the newest survive, yet the HttpOnly entry is untouched. */
    CHECK(!contains_cookie(header, "pad00")
          && contains_cookie(header, "pad11")
          && contains_cookie(header, "sid")
          && strstr(header, "sid=secret") != NULL);
    CHECK(browser_session_cookie_get(
              &http_only_session, http_only_url, script_view,
              sizeof(script_view))
          && !contains_cookie(script_view, "sid"));
    /* With the cookie still present the exact-key guard applies again, so
       script cannot forge a replacement value. */
    CHECK(!browser_session_cookie_set(
              &http_only_session, http_only_url,
              "sid=forged; Path=/; Secure")
          && browser_session_cookie_header(
              &http_only_session, http_only_url, header, sizeof(header))
          && strstr(header, "sid=secret") != NULL
          && strstr(header, "forged") == NULL);
    browser_session_destroy(&http_only_session);

    /* An insecure origin must not retire a Secure cookie. */
    BrowserSession secure_session;
    static const char *const secure_url = "https://secure-evict.test/";
    static const char *const insecure_url = "http://secure-evict.test/";
    CHECK(browser_session_init(&secure_session, budget, 32u * 1024u));
    CHECK(browser_session_cookie_set_http(
        &secure_session, secure_url, "sid=locked; Path=/; Secure"));
    for (size_t i = 0; i < BROWSER_COOKIE_PER_DOMAIN_LIMIT + 4u; i++) {
        int written = snprintf(cookie, sizeof(cookie),
                               "pad%02zu=v; Path=/", i);
        CHECK(written > 0 && (size_t) written < sizeof(cookie));
        CHECK(browser_session_cookie_set(
            &secure_session, insecure_url, cookie));
    }
    CHECK(browser_session_cookie_header(
        &secure_session, secure_url, header, sizeof(header)));
    CHECK(!contains_cookie(header, "pad00")
          && contains_cookie(header, "pad11")
          && strstr(header, "sid=locked") != NULL);
    CHECK(!browser_session_cookie_set(
              &secure_session, insecure_url, "sid=forged; Path=/")
          && browser_session_cookie_header(
              &secure_session, secure_url, header, sizeof(header))
          && strstr(header, "sid=locked") != NULL
          && strstr(header, "forged") == NULL);
    browser_session_destroy(&secure_session);
    return 0;
}

static int test_active_mixed_content_block(Budget *budget)
{
    size_t baseline = budget->current;
    FetchRequest request = {
        .method = "GET",
        .sec_fetch_dest = "script",
        .sec_fetch_mode = "no-cors",
        .sec_fetch_site = "cross-site",
        .credentials = FETCH_CREDENTIALS_OMIT,
        .initiator_url = "https://secure.test/page"
    };
    FetchResult result = {0};
    CHECK(!fetch_request_cancelable(
              budget, "http://insecure.test/app.js", &request,
              1024, 1000, NULL, NULL, &result)
          && strcmp(result.error, "blocked active mixed content") == 0);
    fetch_result_destroy(&result);
    request.sec_fetch_dest = "document";
    memset(&result, 0, sizeof(result));
    CHECK(!fetch_request_cancelable(
              budget, "http://insecure.test/forged-document", &request,
              1024, 1000, NULL, NULL, &result)
          && strcmp(result.error, "blocked active mixed content") == 0);
    fetch_result_destroy(&result);
    CHECK(budget->current == baseline);
    return 0;
}

static int test_global_site_data_policy(Budget *budget)
{
    BrowserSession session;
    char cookies[128];
    const char *value = NULL;
    size_t value_length = 0;
    static const char *url = "https://policy.test/page";
    CHECK(browser_session_init(&session, budget, 32u * 1024u)
          && browser_session_site_data_allowed(&session)
          && browser_session_cookie_set_http(
                 &session, url, "sid=retained; Path=/; Secure")
          && browser_session_storage_set(
                 &session, url, true, "local", "kept", 4)
          && browser_session_storage_set(
                 &session, url, false, "session", "kept", 4));
    browser_session_set_site_data_allowed(&session, false);
    BrowserCookieOverlay *blocked_overlay =
        browser_session_cookie_overlay_create(budget, &session);
    TilefinchRequestContext request_context = {
        .target_url = url, .initiator_url = url, .top_level_url = url,
        .method = "GET", .mode = TILEFINCH_REQUEST_MODE_SAME_ORIGIN,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_OTHER
    };
    CHECK(!browser_session_site_data_allowed(&session)
          && browser_session_cookie_header(
                 &session, url, cookies, sizeof(cookies))
          && cookies[0] == '\0'
          && !browser_session_cookie_set_http(
                 &session, url, "blocked=1; Path=/; Secure")
          && browser_session_storage_length(&session, url, true) == 0
          && browser_session_storage_length(&session, url, false) == 0
          && !browser_session_storage_get(
                 &session, url, true, "local", &value, &value_length)
          && !browser_session_storage_set(
                 &session, url, true, "new", "blocked", 7)
          && blocked_overlay != NULL
          && browser_cookie_overlay_header_context(
                 blocked_overlay, &request_context,
                 cookies, sizeof(cookies))
          && cookies[0] == '\0'
          && !browser_cookie_overlay_set_http_context(
                 blocked_overlay, &request_context,
                 "redirect=blocked; Path=/; Secure"));
    browser_cookie_overlay_destroy(blocked_overlay);
    browser_session_set_site_data_allowed(&session, true);
    CHECK(browser_session_cookie_header(
              &session, url, cookies, sizeof(cookies))
          && strcmp(cookies, "sid=retained") == 0
          && browser_session_storage_get(
                 &session, url, true, "local", &value, &value_length)
          && value_length == 4 && memcmp(value, "kept", 4) == 0
          && browser_session_storage_get(
                 &session, url, false, "session", &value, &value_length));
    browser_session_destroy(&session);
    return 0;
}

static int test_typed_resource_grants(void)
{
    TilefinchRequestContext context = {
        .target_url = "https://cdn.example.test/app.js",
        .initiator_url = "https://www.example.test/page",
        .top_level_url = "https://www.example.test/page",
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_SCRIPT
    };
    FetchResult result = {0};
    snprintf(result.effective_url, sizeof(result.effective_url), "%s",
             context.target_url);
    TilefinchResourceGrant grant;
    TilefinchResourceDeniedReason denied;
    CHECK(fetch_resource_grant_create(
              &result, &context, false, false, false, &grant, &denied)
          && denied == TILEFINCH_RESOURCE_DENIED_NONE
          && grant.final_same_site && !grant.final_same_origin
          && !grant.nosniff && !grant.mime_validated);

    snprintf(result.response_headers, sizeof(result.response_headers), "%s",
             "x-content-type-options: nosniff\n");
    result.response_headers_length = strlen(result.response_headers);
    CHECK(!fetch_resource_grant_create(
              &result, &context, false, false, false, &grant, &denied)
          && denied == TILEFINCH_RESOURCE_DENIED_MIME);
    CHECK(fetch_resource_grant_create(
              &result, &context, false, true, false, &grant, &denied)
          && grant.nosniff && grant.mime_validated);

    snprintf(result.response_headers, sizeof(result.response_headers), "%s",
             "cross-origin-resource-policy: same-origin\n");
    result.response_headers_length = strlen(result.response_headers);
    CHECK(!fetch_resource_grant_create(
              &result, &context, false, true, false, &grant, &denied)
          && denied == TILEFINCH_RESOURCE_DENIED_CORP);
    snprintf(result.response_headers, sizeof(result.response_headers), "%s",
             "cross-origin-resource-policy: same-site\n");
    result.response_headers_length = strlen(result.response_headers);
    CHECK(fetch_resource_grant_create(
              &result, &context, false, true, false, &grant, &denied)
          && grant.corp == TILEFINCH_CORP_SAME_SITE);

    context.mode = TILEFINCH_REQUEST_MODE_CORS;
    CHECK(fetch_resource_grant_create(
              &result, &context, true, true, false, &grant, &denied)
          && grant.cors_validated);
    context.mode = TILEFINCH_REQUEST_MODE_NO_CORS;
    context.initiator_opaque = true;
    CHECK(!fetch_resource_grant_create(
              &result, &context, false, true, false, &grant, &denied)
          && denied == TILEFINCH_RESOURCE_DENIED_CORP);
    context.initiator_opaque = false;

    snprintf(result.response_headers, sizeof(result.response_headers), "%s",
             "x-content-type-options: nosniff\n"
             "x-content-type-options: nosniff\n");
    result.response_headers_length = strlen(result.response_headers);
    CHECK(!fetch_resource_grant_create(
              &result, &context, false, true, false, &grant, &denied)
          && denied
                 == TILEFINCH_RESOURCE_DENIED_MALFORMED_SECURITY_HEADER);
    result.response_security_headers_truncated = true;
    CHECK(!fetch_resource_grant_create(
              &result, &context, false, true, false, &grant, &denied)
          && denied
                 == TILEFINCH_RESOURCE_DENIED_TRUNCATED_SECURITY_HEADER);

    result.response_security_headers_truncated = false;
    snprintf(result.response_headers, sizeof(result.response_headers), "%s",
             "cross-origin-resource-policy: sometimes\n");
    result.response_headers_length = strlen(result.response_headers);
    CHECK(!fetch_resource_grant_create(
              &result, &context, false, true, false, &grant, &denied)
          && denied
                 == TILEFINCH_RESOURCE_DENIED_MALFORMED_SECURITY_HEADER);
    snprintf(result.response_headers, sizeof(result.response_headers), "%s",
             "x-content-type-options: sniff-if-convenient\n");
    result.response_headers_length = strlen(result.response_headers);
    CHECK(!fetch_resource_grant_create(
              &result, &context, false, true, false, &grant, &denied)
          && denied
                 == TILEFINCH_RESOURCE_DENIED_MALFORMED_SECURITY_HEADER);
    snprintf(result.response_headers, sizeof(result.response_headers),
             "cross-origin-resource-policy: %040d\n", 1);
    result.response_headers_length = strlen(result.response_headers);
    CHECK(!fetch_resource_grant_create(
              &result, &context, false, true, false, &grant, &denied)
          && denied
                 == TILEFINCH_RESOURCE_DENIED_MALFORMED_SECURITY_HEADER);

    TilefinchResourceGrant cached = {
        .destination = TILEFINCH_DESTINATION_SCRIPT,
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .corp = TILEFINCH_CORP_CROSS_ORIGIN,
        .final_same_site = true
    };
    FetchResult revalidated = {.status_code = 304};
    snprintf(revalidated.effective_url, sizeof(revalidated.effective_url),
             "%s", context.target_url);
    CHECK(fetch_resource_grant_revalidate_304(
              &revalidated, &context, &cached, false, true, false,
              &grant, &denied)
          && denied == TILEFINCH_RESOURCE_DENIED_NONE
          && grant.corp == TILEFINCH_CORP_CROSS_ORIGIN);
    snprintf(revalidated.response_headers,
             sizeof(revalidated.response_headers), "%s",
             "cross-origin-resource-policy: same-origin\n");
    revalidated.response_headers_length = strlen(
        revalidated.response_headers);
    CHECK(!fetch_resource_grant_revalidate_304(
              &revalidated, &context, &cached, false, true, false,
              &grant, &denied)
          && denied == TILEFINCH_RESOURCE_DENIED_CORP);
    snprintf(revalidated.response_headers,
             sizeof(revalidated.response_headers), "%s",
             "x-content-type-options: nosniff\n");
    revalidated.response_headers_length = strlen(
        revalidated.response_headers);
    CHECK(!fetch_resource_grant_revalidate_304(
              &revalidated, &context, &cached, false, false, false,
              &grant, &denied)
          && denied == TILEFINCH_RESOURCE_DENIED_MIME);
    revalidated.response_security_headers_truncated = true;
    CHECK(!fetch_resource_grant_revalidate_304(
              &revalidated, &context, &cached, false, true, false,
              &grant, &denied)
          && denied
                 == TILEFINCH_RESOURCE_DENIED_TRUNCATED_SECURITY_HEADER);

    FetchResult cors = {0};
    snprintf(cors.response_headers, sizeof(cors.response_headers), "%s",
             "access-control-allow-origin: https://www.example.test\n");
    cors.response_headers_length = strlen(cors.response_headers);
    CHECK(fetch_cors_response_allows(
              &cors, "https://www.example.test", false));
    cors.response_security_headers_truncated = true;
    CHECK(!fetch_cors_response_allows(
        &cors, "https://www.example.test", false));
    return 0;
}

static int test_resource_cache_partitioning(Budget *budget)
{
    size_t baseline = budget->current;
    BrowserSession session;
    CHECK(browser_session_init(&session, budget, 32u * 1024u));
    static const unsigned char source[] = "globalThis.partitioned=1";
    unsigned char *copy = budget_malloc(
        budget, sizeof(source) - 1u);
    CHECK(copy != NULL);
    memcpy(copy, source, sizeof(source) - 1u);
    BrowserSharedBody *body = browser_shared_body_take(
        budget, copy, sizeof(source) - 1u);
    CHECK(body != NULL);
    TilefinchRequestContext first = {
        .target_url = "https://cdn.test/shared.js",
        .initiator_url = "https://page-a.test/article",
        .top_level_url = "https://page-a.test/article",
        .method = "GET", .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_SCRIPT
    };
    TilefinchRequestContext second = first;
    second.initiator_url = "https://page-b.test/article";
    second.top_level_url = second.initiator_url;
    TilefinchResourceGrant first_grant = {
        .destination = TILEFINCH_DESTINATION_SCRIPT,
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .corp = TILEFINCH_CORP_CROSS_ORIGIN
    };
    CHECK(browser_session_cache_put_http_shared_resource(
        &session, first.target_url, body, NULL, NULL,
        "application/javascript", "max-age=60", NULL, 1,
        &first, &first_grant));
    const BrowserCacheEntry *matched = NULL;
    CHECK(browser_session_cache_match_resource(
              &session, first.target_url, &first, 2, &matched)
              == BROWSER_CACHE_FRESH
          && matched != NULL
          && browser_session_cache_match_resource(
              &session, second.target_url, &second, 2, &matched)
              == BROWSER_CACHE_MISS
          && matched == NULL);
    TilefinchResourceGrant second_grant = first_grant;
    CHECK(browser_session_cache_put_http_shared_resource(
              &session, second.target_url, body, NULL, NULL,
              "application/javascript", "max-age=60", NULL, 2,
              &second, &second_grant)
          && browser_session_cache_match_resource(
              &session, first.target_url, &first, 3, &matched)
              == BROWSER_CACHE_FRESH
          && browser_session_cache_match_resource(
              &session, second.target_url, &second, 3, &matched)
              == BROWSER_CACHE_FRESH);
    TilefinchRequestContext opaque = first;
    opaque.target_url = "https://cdn.test/opaque.js";
    opaque.initiator_url = "https://page-a.test/sandboxed-frame";
    opaque.initiator_opaque = true;
    TilefinchResourceGrant opaque_grant = first_grant;
    opaque_grant.initiator_opaque = true;
    CHECK(!browser_session_cache_put_http_shared_resource(
              &session, opaque.target_url, body, NULL, NULL,
              "application/javascript", "max-age=60", NULL, 3,
              &opaque, &opaque_grant)
          && browser_session_cache_match_resource(
                 &session, opaque.target_url, &opaque, 4, &matched)
                 == BROWSER_CACHE_MISS
          && matched == NULL);
    browser_shared_body_release(body);
    browser_session_destroy(&session);
    CHECK(budget->current == baseline);
    return 0;
}

static int test_stylesheet_cache_signature_tracks_ram_authority(Budget *budget)
{
    size_t baseline = budget->current;
    BrowserSession session;
    CHECK(browser_session_init(&session, budget, 32u * 1024u));
    uint64_t empty = browser_session_stylesheet_cache_signature(&session, 1);
    static const unsigned char generic[] = "not a stylesheet";
    CHECK(browser_session_cache_put_http(
              &session, "https://page.test/data", generic,
              sizeof(generic) - 1u, NULL, NULL, "text/plain",
              "max-age=60", NULL, 1)
          && browser_session_stylesheet_cache_signature(&session, 1)
                 == empty);

    TilefinchRequestContext context = {
        .target_url = "https://cdn.test/site.css",
        .initiator_url = "https://page.test/article",
        .top_level_url = "https://page.test/article",
        .method = "GET", .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_STYLE
    };
    TilefinchResourceGrant grant = {
        .destination = TILEFINCH_DESTINATION_STYLE,
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .corp = TILEFINCH_CORP_CROSS_ORIGIN
    };
    static const unsigned char first_css[] = "body{color:#123}";
    static const unsigned char second_css[] = "body{color:#456}";
    unsigned char *first_copy = budget_malloc(
        budget, sizeof(first_css) - 1u);
    unsigned char *second_copy = budget_malloc(
        budget, sizeof(second_css) - 1u);
    CHECK(first_copy != NULL && second_copy != NULL);
    memcpy(first_copy, first_css, sizeof(first_css) - 1u);
    memcpy(second_copy, second_css, sizeof(second_css) - 1u);
    BrowserSharedBody *first_body = browser_shared_body_take(
        budget, first_copy, sizeof(first_css) - 1u);
    BrowserSharedBody *second_body = browser_shared_body_take(
        budget, second_copy, sizeof(second_css) - 1u);
    CHECK(first_body != NULL && second_body != NULL);
    CHECK(browser_session_cache_put_http_shared_resource(
        &session, context.target_url, first_body, NULL, NULL, "text/css",
        "max-age=60", NULL, 2, &context, &grant));
    uint64_t first_signature =
        browser_session_stylesheet_cache_signature(&session, 2);
    CHECK(first_signature != empty);
    CHECK(browser_session_cache_put_http_shared_resource(
        &session, context.target_url, second_body, NULL, NULL, "text/css",
        "max-age=60", NULL, 3, &context, &grant));
    uint64_t second_signature =
        browser_session_stylesheet_cache_signature(&session, 3);
    CHECK(second_signature != empty && second_signature != first_signature);
    CHECK(browser_session_stylesheet_cache_signature(&session, UINT64_MAX)
          == 0);
    browser_shared_body_release(first_body);
    browser_shared_body_release(second_body);
    browser_session_destroy(&session);
    CHECK(budget->current == baseline);
    return 0;
}

static int test_typed_response_security_and_request_authority(Budget *budget)
{
    FetchResponseSecurityMetadata metadata;
    fetch_response_security_metadata_reset(&metadata);
    CHECK(fetch_response_security_metadata_collect(
              &metadata, "access-control-allow-origin", 27,
              "https://page.test", 17, false)
          && fetch_response_security_metadata_collect(
              &metadata, "access-control-allow-credentials", 32,
              "true", 4, false)
          && fetch_response_security_metadata_collect(
              &metadata, "cross-origin-resource-policy", 28,
              "same-origin", 11, false)
          && fetch_response_security_metadata_collect(
              &metadata, "x-content-type-options", 22,
              "nosniff", 7, false)
          && fetch_response_security_metadata_collect(
              &metadata, "strict-transport-security", 25,
              "max-age=3600; includeSubDomains", 31, false));
    CHECK(metadata.allow_origin_state == FETCH_SECURITY_FIELD_VALID
          && strcmp(metadata.allow_origin, "https://page.test") == 0
          && metadata.allow_credentials_state == FETCH_SECURITY_FIELD_VALID
          && metadata.allow_credentials
          && metadata.corp_state == FETCH_SECURITY_FIELD_VALID
          && metadata.corp == TILEFINCH_CORP_SAME_ORIGIN
          && metadata.nosniff_state == FETCH_SECURITY_FIELD_VALID
          && metadata.nosniff
          && metadata.hsts_state == FETCH_SECURITY_FIELD_VALID
          && metadata.hsts_max_age == 3600
          && metadata.hsts_include_subdomains);
    CHECK(fetch_response_security_metadata_collect(
              &metadata, "access-control-allow-origin", 27,
              "https://other.test", 18, true)
          && metadata.allow_origin_state == FETCH_SECURITY_FIELD_DUPLICATE
          && metadata.allow_origin[0] == '\0');

    BrowserSession session;
    CHECK(browser_session_init(&session, budget, 32u * 1024u));
    TilefinchRequestContext cookie_context = {
        .target_url = "https://page.test/article",
        .initiator_url = "https://page.test/",
        .top_level_url = "https://page.test/",
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_SAME_ORIGIN,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_FETCH
    };
    CHECK(browser_session_cookie_set_http(
        &session, cookie_context.target_url,
        "builder=shared; Path=/; Secure; SameSite=Lax"));
    TilefinchRequestFacts cookie_facts;
    char regular_cookie[128], analyzed_cookie[128];
    CHECK(tilefinch_request_context_analyze(
              &cookie_context, &cookie_facts)
          && browser_session_cookie_header_context(
              &session, &cookie_context,
              regular_cookie, sizeof(regular_cookie))
          && browser_session_cookie_header_request_facts(
              &session, &cookie_context, &cookie_facts,
              analyzed_cookie, sizeof(analyzed_cookie))
          && strcmp(regular_cookie, analyzed_cookie) == 0
          && strcmp(regular_cookie, "builder=shared") == 0);
    fetch_response_security_metadata_reset(&metadata);
    CHECK(fetch_response_security_metadata_collect(
              &metadata, "strict-transport-security", 25,
              "max-age=60", 10, false)
          && browser_session_hsts_observe_metadata(
              &session, "https://typed.test/", &metadata));
    char upgraded[TILEFINCH_URL_SERIALIZED_LIMIT];
    CHECK(browser_session_hsts_upgrade_url(
              &session, "http://typed.test/a", upgraded, sizeof(upgraded))
          && strcmp(upgraded, "https://typed.test/a") == 0);

    TilefinchRequestContext context = {
        .target_url = "https://api.other.test/data",
        .initiator_url = "https://page.test/article",
        .top_level_url = "https://page.test/",
        .method = "POST",
        .mode = TILEFINCH_REQUEST_MODE_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_FETCH
    };
    FetchRequest transport = {
        .body = "x", .body_length = 1,
        .content_type = "text/plain", .accept = "application/json"
    };
    FetchPreparedPageRequest prepared;
    CHECK(fetch_prepare_page_request_context(
        &context, context.initiator_url, "strict-origin-when-cross-origin",
        &session, NULL, NULL, &transport, &prepared, NULL));
    const FetchRequest *request = fetch_prepared_page_request(&prepared);
    CHECK(request != NULL && request->page_context != NULL
          && request->prepared_page_version
                 == FETCH_PREPARED_PAGE_REQUEST_VERSION
          && strcmp(request->origin, "https://page.test") == 0
          && strcmp(request->referer, "https://page.test/") == 0
          && strcmp(request->sec_fetch_dest, "empty") == 0
          && strcmp(request->sec_fetch_mode, "cors") == 0
          && strcmp(request->sec_fetch_site, "cross-site") == 0
          && request->enforce_cors
          && fetch_request_validate(request, NULL));

    /* A cross-site frame or subresource cannot cause high-entropy hints to
       follow it away from the top-level site. */
    CHECK(browser_session_client_hints_put(
        &session, context.target_url,
        "Sec-CH-UA-Arch, Sec-CH-UA-Bitness"));
    transport.send_low_client_hints = true;
    transport.send_client_hints = true;
    transport.client_hint_tokens = "Sec-CH-UA-Arch";
    transport.client_hint_origin = "https://api.other.test";
    CHECK(fetch_prepare_page_request_context(
        &context, context.initiator_url, "strict-origin-when-cross-origin",
        &session, NULL, NULL, &transport, &prepared, NULL));
    request = fetch_prepared_page_request(&prepared);
    CHECK(request != NULL && !request->send_client_hints
          && request->client_hint_origin == NULL
          && request->client_hint_tokens == NULL);
    transport.send_client_hints = false;
    transport.client_hint_tokens = NULL;
    transport.client_hint_origin = NULL;
    context.target_url = "https://assets.page.test/data";
    CHECK(browser_session_client_hints_put(
              &session, context.target_url,
              "Sec-CH-UA-Arch, Sec-CH-UA-Bitness")
          && fetch_prepare_page_request_context(
              &context, context.initiator_url,
              "strict-origin-when-cross-origin", &session, NULL, NULL,
              &transport, &prepared, NULL));
    request = fetch_prepared_page_request(&prepared);
    CHECK(request != NULL && request->send_client_hints
          && strcmp(request->client_hint_origin,
                    "https://assets.page.test") == 0
          && strcmp(request->client_hint_tokens,
                    "Sec-CH-UA-Arch, Sec-CH-UA-Bitness") == 0);
    context.target_url = "https://unhinted.test/data";
    CHECK(fetch_prepare_page_request_context(
        &context, context.initiator_url, "strict-origin-when-cross-origin",
        &session, NULL, NULL, &transport, &prepared, NULL));
    request = fetch_prepared_page_request(&prepared);
    CHECK(request != NULL && !request->send_client_hints
          && request->client_hint_tokens == NULL
          && request->client_hint_origin == NULL);
    context.target_url = "https://api.other.test/data";

    FetchRequest forged = *request;
    forged.prepared_page_version = 0;
    CHECK(!fetch_request_validate(&forged, NULL));
    transport.origin = "https://attacker.test";
    CHECK(!fetch_prepare_page_request_context(
        &context, context.initiator_url, NULL, &session, NULL, NULL,
        &transport, &prepared, NULL));
    /* A failed rebuild must invalidate an envelope that previously held a
       valid request; callers must never observe stale authority. */
    CHECK(fetch_prepared_page_request(&prepared) == NULL);
    TilefinchRequestContext impossible = context;
    impossible.mode = TILEFINCH_REQUEST_MODE_NAVIGATE;
    CHECK(!tilefinch_request_context_valid(&impossible));

    browser_session_destroy(&session);
    return 0;
}

static int test_site_data_inspection_and_clear(Budget *budget)
{
    BrowserSession session;
    CHECK(browser_session_init(&session, budget, 64u * 1024u));
    CHECK(browser_session_cookie_set_http(
              &session, "https://www.example.test/page",
              "sid=abc; Path=/; Secure; HttpOnly")
          && browser_session_cookie_set_http(
              &session, "https://other.test/", "other=1; Path=/; Secure")
          && browser_session_storage_set(
              &session, "https://www.example.test/page", true,
              "local", "value", 5)
          && browser_session_storage_set(
              &session, "https://www.example.test/page", false,
              "session", "value", 5));
    CHECK(browser_session_client_hints_put(
              &session, "https://www.example.test/page",
              "Sec-CH-UA-Arch")
          && browser_session_client_hints_put(
              &session, "https://other.test/", "Sec-CH-UA-Bitness"));
    BrowserSiteDataUsage usage = {0};
    CHECK(browser_session_site_data_usage(
              &session, "https://www.example.test/elsewhere", &usage)
          && usage.cookie_count == 1
          && usage.local_storage_count == 1
          && usage.session_storage_count == 1
          && usage.cookie_bytes != 0 && usage.storage_bytes != 0);
    CHECK(browser_session_clear_site_data(
              &session, "https://www.example.test/elsewhere")
          && browser_session_site_data_usage(
              &session, "https://www.example.test/", &usage)
          && usage.cookie_count == 0
          && usage.local_storage_count == 0
          && usage.session_storage_count == 0);
    char hint_tokens[64], hint_origin[128];
    CHECK(!browser_session_client_hints_get(
              &session, "https://www.example.test/", hint_tokens,
              sizeof(hint_tokens), hint_origin, sizeof(hint_origin))
          && browser_session_client_hints_get(
              &session, "https://other.test/", hint_tokens,
              sizeof(hint_tokens), hint_origin, sizeof(hint_origin)));
    char cookies[64];
    CHECK(browser_session_cookie_header(
              &session, "https://other.test/", cookies, sizeof(cookies))
          && strstr(cookies, "other=1") != NULL);
    browser_session_destroy(&session);
    return 0;
}

static int test_websocket_policy_and_close_payload(Budget *budget)
{
    size_t baseline = budget->current;
    BrowserSession session;
    CHECK(browser_session_init(&session, budget, 32u * 1024u));
    static const char csp_headers[] =
        "content-security-policy: connect-src https://socket.test\n";
    TilefinchContentSecurityPolicy csp;
    CHECK(tilefinch_csp_parse_response_headers(
        &csp, "https://page.test/", csp_headers,
        sizeof(csp_headers) - 1u, false));

    TilefinchRequestContext context = {
        .target_url = "https://socket.test/chat",
        .initiator_url = "https://page.test/game",
        .top_level_url = "https://page.test/",
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_FETCH
    };
    FetchPreparedPageRequest prepared;
    CHECK(fetch_prepare_page_request_context(
        &context, context.initiator_url, NULL, &session, &csp, NULL,
        NULL, &prepared, NULL));
    const FetchRequest *request = fetch_prepared_page_request(&prepared);
    char admitted[TILEFINCH_URL_SERIALIZED_LIMIT];
    bool protect_private = false;
    CHECK(request != NULL && !request->block_private_network
          && fetch_websocket_prepare_admission(
              "wss://SOCKET.test:443/chat", request,
              admitted, &protect_private)
          && strcmp(admitted, "wss://socket.test/chat") == 0
          && protect_private);
    /* The independently supplied wire URL cannot escape its prepared target,
       even through an equivalent-looking alternate host or a fragment. */
    CHECK(!fetch_websocket_prepare_admission(
              "wss://other.test/chat", request,
              admitted, &protect_private)
          && !fetch_websocket_prepare_admission(
              "wss://socket.test/chat#secret", request,
              admitted, &protect_private));

    context.target_url = "https://blocked.test/chat";
    CHECK(fetch_prepare_page_request_context(
        &context, context.initiator_url, NULL, &session, &csp, NULL,
        NULL, &prepared, NULL));
    request = fetch_prepared_page_request(&prepared);
    CHECK(request != NULL
          && !fetch_websocket_prepare_admission(
              "wss://blocked.test/chat", request,
              admitted, &protect_private));

    /* connect-src names sockets by ws/wss sources (NW-07). Each policy:
       its socket, then a target it must not cover. */
    static const struct {
        const char *header;
        const char *allowed_socket;
        const char *refused_socket;
        bool fetch_allowed;
    } socket_policies[] = {
        { "content-security-policy: connect-src 'self' "
              "wss://realtime.test\n",
          "wss://realtime.test/chat", "wss://other.test/chat", false },
        { "content-security-policy: connect-src wss:\n",
          "wss://any.test/chat", NULL, false },
        { "content-security-policy: connect-src ws://lan.test\n",
          "wss://lan.test/chat", "wss://other.test/chat", false },
        { "content-security-policy: connect-src https://socket.test\n",
          "wss://socket.test/chat", "wss://realtime.test/chat", true },
    };
    for (size_t i = 0;
         i < sizeof(socket_policies) / sizeof(socket_policies[0]); i++) {
        TilefinchContentSecurityPolicy socket_csp;
        CHECK(tilefinch_csp_parse_response_headers(
            &socket_csp, "https://page.test/", socket_policies[i].header,
            strlen(socket_policies[i].header), false));
        const char *sockets[2] = {
            socket_policies[i].allowed_socket,
            socket_policies[i].refused_socket
        };
        for (size_t j = 0; j < 2 && sockets[j] != NULL; j++) {
            char http_target[TILEFINCH_URL_SERIALIZED_LIMIT];
            snprintf(http_target, sizeof(http_target), "https%s",
                     sockets[j] + 3);
            context.target_url = http_target;
            CHECK(fetch_prepare_page_request_context(
                &context, context.initiator_url, NULL, &session,
                &socket_csp, NULL, NULL, &prepared, NULL));
            request = fetch_prepared_page_request(&prepared);
            bool admitted_socket = request != NULL
                && fetch_websocket_prepare_admission(
                    sockets[j], request, admitted, &protect_private);
            if (admitted_socket != (j == 0)) {
                fprintf(stderr, "websocket csp %s socket=%s admitted=%d\n",
                        socket_policies[i].header, sockets[j],
                        admitted_socket ? 1 : 0);
                return 1;
            }
            /* A ws/wss source does not admit a plain fetch. */
            if (j == 0) {
                CHECK(fetch_request_security_allows_target(
                          request, http_target)
                      == socket_policies[i].fetch_allowed);
            }
        }
    }
    /* A policy from <meta http-equiv="Content-Security-Policy"> (no
       header) gates sockets through the same admission. */
    TilefinchContentSecurityPolicy meta_csp = {0};
    tilefinch_csp_bind_document_origin(&meta_csp, "https://page.test/");
    static const char meta_policy[] = "connect-src wss://realtime.test";
    CHECK(tilefinch_csp_add_meta_policy(&meta_csp, meta_policy,
                                        sizeof(meta_policy) - 1u));
    static const char *const meta_sockets[2] = {
        "wss://realtime.test/chat", "wss://other.test/chat"
    };
    for (size_t j = 0; j < 2; j++) {
        char http_target[TILEFINCH_URL_SERIALIZED_LIMIT];
        snprintf(http_target, sizeof(http_target), "https%s",
                 meta_sockets[j] + 3);
        context.target_url = http_target;
        CHECK(fetch_prepare_page_request_context(
            &context, context.initiator_url, NULL, &session, &meta_csp,
            NULL, NULL, &prepared, NULL));
        request = fetch_prepared_page_request(&prepared);
        bool admitted_socket = request != NULL
            && fetch_websocket_prepare_admission(
                meta_sockets[j], request, admitted, &protect_private);
        if (admitted_socket != (j == 0)) {
            fprintf(stderr, "websocket meta csp socket=%s admitted=%d\n",
                    meta_sockets[j], admitted_socket ? 1 : 0);
            return 1;
        }
    }
    context.target_url = "https://blocked.test/chat";

    /* HTTPS documents may not open plaintext sockets unless the existing
       explicit per-site compatibility control grants that same target. */
    context.target_url = "http://socket.test/chat";
    CHECK(fetch_prepare_page_request_context(
        &context, context.initiator_url, NULL, &session, NULL, NULL,
        NULL, &prepared, NULL));
    request = fetch_prepared_page_request(&prepared);
    CHECK(request != NULL
          && !fetch_websocket_prepare_admission(
              "ws://socket.test/chat", request,
              admitted, &protect_private)
          && browser_session_set_mixed_content_site_allowed(
              &session, context.top_level_url, true)
          && fetch_websocket_prepare_admission(
              "ws://socket.test/chat", request,
              admitted, &protect_private)
          && strcmp(admitted, "ws://socket.test/chat") == 0
          && protect_private
          && browser_session_set_mixed_content_site_allowed(
              &session, context.top_level_url, false));

    /* Public pages always install the resolved-peer PNA guard. Local pages
       retain the intended LAN game/appliance workflow. */
    context = (TilefinchRequestContext) {
        .target_url = "http://127.0.0.1:9000/chat",
        .initiator_url = "http://public.test/game",
        .top_level_url = "http://public.test/",
        .method = "GET", .mode = TILEFINCH_REQUEST_MODE_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_FETCH
    };
    CHECK(fetch_prepare_page_request_context(
        &context, context.initiator_url, NULL, &session, NULL, NULL,
        NULL, &prepared, NULL));
    request = fetch_prepared_page_request(&prepared);
    CHECK(request != NULL
          && fetch_websocket_prepare_admission(
              "ws://127.0.0.1:9000/chat", request,
              admitted, &protect_private)
          && protect_private);
    context.target_url = "http://192.168.1.3:9000/chat";
    context.initiator_url = "http://192.168.1.2/game";
    context.top_level_url = "http://192.168.1.2/";
    CHECK(fetch_prepare_page_request_context(
        &context, context.initiator_url, NULL, &session, NULL, NULL,
        NULL, &prepared, NULL));
    request = fetch_prepared_page_request(&prepared);
    CHECK(request != NULL
          && fetch_websocket_prepare_admission(
              "ws://192.168.1.3:9000/chat", request,
              admitted, &protect_private)
          && !protect_private);

    /* HSTS transforms both policy and wire representations atomically. */
    static const char hsts[] =
        "strict-transport-security: max-age=3600\n";
    CHECK(browser_session_hsts_observe(
        &session, "https://socket.test/", hsts, sizeof(hsts) - 1u));
    context.target_url = "http://socket.test/chat";
    context.initiator_url = "http://page.test/game";
    context.top_level_url = "http://page.test/";
    CHECK(fetch_prepare_page_request_context(
        &context, context.initiator_url, NULL, &session, NULL, NULL,
        NULL, &prepared, NULL));
    request = fetch_prepared_page_request(&prepared);
    CHECK(request != NULL
          && fetch_websocket_prepare_admission(
              "ws://socket.test/chat", request,
              admitted, &protect_private)
          && strcmp(admitted, "wss://socket.test/chat") == 0);

    /* Portal isolation admits only the bounded origin chain recorded by the
       sign-in session; an arbitrary public socket never reaches the worker. */
    CHECK(browser_session_captive_portal_begin(
        &session, "http://192.168.4.1/login"));
    context = (TilefinchRequestContext) {
        .target_url = "http://192.168.4.1/socket",
        .initiator_url = "http://192.168.4.1/login",
        .top_level_url = "http://192.168.4.1/login",
        .method = "GET", .mode = TILEFINCH_REQUEST_MODE_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_FETCH
    };
    CHECK(fetch_prepare_page_request_context(
        &context, context.initiator_url, NULL, &session, NULL, NULL,
        NULL, &prepared, NULL));
    request = fetch_prepared_page_request(&prepared);
    CHECK(request != NULL
          && fetch_websocket_prepare_admission(
              "ws://192.168.4.1/socket", request,
              admitted, &protect_private)
          && !protect_private);
    context.target_url = "https://outside.test/socket";
    CHECK(fetch_prepare_page_request_context(
        &context, context.initiator_url, NULL, &session, NULL, NULL,
        NULL, &prepared, NULL));
    request = fetch_prepared_page_request(&prepared);
    CHECK(request != NULL
          && !fetch_websocket_prepare_admission(
              "wss://outside.test/socket", request,
              admitted, &protect_private));
    browser_session_captive_portal_end(&session);

    static const unsigned char valid_text[] = {
        'A', 0xe2u, 0x82u, 0xacu, 0xf0u, 0x9fu, 0x92u, 0xa9u
    };
    static const unsigned char overlong_text[] = {0xc0u, 0xafu};
    static const unsigned char surrogate_text[] = {0xedu, 0xa0u, 0x80u};
    static const unsigned char truncated_text[] = {0xe2u, 0x82u};
    static const unsigned char excessive_text[] = {0xf4u, 0x90u, 0x80u, 0x80u};
    CHECK(fetch_websocket_text_payload_valid(NULL, 0u)
          && fetch_websocket_text_payload_valid(
              valid_text, sizeof(valid_text))
          && !fetch_websocket_text_payload_valid(
              overlong_text, sizeof(overlong_text))
          && !fetch_websocket_text_payload_valid(
              surrogate_text, sizeof(surrogate_text))
          && !fetch_websocket_text_payload_valid(
              truncated_text, sizeof(truncated_text))
          && !fetch_websocket_text_payload_valid(
              excessive_text, sizeof(excessive_text)));

    FetchWebSocketCloseAccumulator accumulator = {0};
    FetchWebSocketClosePayload parsed;
    static const unsigned char normal[] = {0x03u, 0xe8u, 'o', 'k'};
    CHECK(fetch_websocket_close_payload_accumulate(
              &accumulator, normal, 1u, 3u, &parsed)
              == FETCH_WEBSOCKET_CLOSE_PAYLOAD_INCOMPLETE
          && accumulator.active && accumulator.length == 1u
          && fetch_websocket_close_payload_accumulate(
              &accumulator, normal + 1u, 3u, 0u, &parsed)
              == FETCH_WEBSOCKET_CLOSE_PAYLOAD_VALID
          && !accumulator.active && parsed.has_code
          && parsed.code == 1000u && parsed.reason_length == 2u
          && memcmp(parsed.reason, "ok", 2u) == 0);
    CHECK(fetch_websocket_close_payload_accumulate(
              &accumulator, NULL, 0u, 0u, &parsed)
              == FETCH_WEBSOCKET_CLOSE_PAYLOAD_VALID
          && !parsed.has_code && parsed.code == 1005u);
    static const unsigned char nul_reason[] = {
        0x03u, 0xe8u, 'a', 0x00u, 'b'
    };
    CHECK(fetch_websocket_close_payload_parse(
              nul_reason, sizeof(nul_reason), &parsed)
              == FETCH_WEBSOCKET_CLOSE_PAYLOAD_VALID
          && parsed.reason_length == 3u
          && memcmp(parsed.reason, "a\0b", 3u) == 0);
    static const unsigned char missing_code[] = {0x03u};
    static const unsigned char reserved_code[] = {0x03u, 0xedu};
    static const unsigned char invalid_utf8[] = {
        0x03u, 0xe8u, 0xc0u, 0xafu
    };
    CHECK(fetch_websocket_close_payload_parse(
              missing_code, sizeof(missing_code), &parsed)
              == FETCH_WEBSOCKET_CLOSE_PAYLOAD_PROTOCOL_ERROR
          && fetch_websocket_close_payload_parse(
              reserved_code, sizeof(reserved_code), &parsed)
              == FETCH_WEBSOCKET_CLOSE_PAYLOAD_PROTOCOL_ERROR
          && fetch_websocket_close_payload_parse(
              invalid_utf8, sizeof(invalid_utf8), &parsed)
              == FETCH_WEBSOCKET_CLOSE_PAYLOAD_INVALID_UTF8);
    unsigned char bounded[125] = {0x03u, 0xe8u};
    CHECK(fetch_websocket_close_payload_accumulate(
              &accumulator, bounded, sizeof(bounded), 1u, &parsed)
              == FETCH_WEBSOCKET_CLOSE_PAYLOAD_PROTOCOL_ERROR
          && !accumulator.active && accumulator.length == 0);

    browser_session_destroy(&session);
    CHECK(budget->current == baseline);
    return 0;
}

static int test_bounded_origin_private_file_system(Budget *budget)
{
    size_t baseline = budget->current;
    BrowserSession session;
    CHECK(browser_session_init(&session, budget, 32u * 1024u));
    size_t initialized = budget->current;
    BrowserOpfsView view = {0};
    CHECK(session.site_store == NULL
          && browser_session_opfs_stat(
                 &session, "https://files.test/page", "/", &view)
                 == BROWSER_OPFS_OK
          && view.kind == BROWSER_OPFS_DIRECTORY
          && session.site_store == NULL && budget->current == initialized);
    budget_inject_failure_after(budget, 0);
    CHECK(browser_session_opfs_create(
              &session, "https://files.test/page", "/refused",
              BROWSER_OPFS_FILE) == BROWSER_OPFS_QUOTA_EXCEEDED
          && session.site_store == NULL && budget->current == initialized);
    budget_clear_failure_injection(budget);
    CHECK(browser_session_opfs_create(
              &session, "https://files.test/page", "/saves",
              BROWSER_OPFS_DIRECTORY) == BROWSER_OPFS_OK
          && session.site_store != NULL
          && browser_session_opfs_create(
                 &session, "https://files.test/page", "/saves/state.bin",
                 BROWSER_OPFS_FILE) == BROWSER_OPFS_OK);
    static const unsigned char payload[] = {1u, 3u, 5u, 7u};
    CHECK(browser_session_opfs_write(
              &session, "https://files.test/page", "/saves/state.bin",
              payload, sizeof(payload)) == BROWSER_OPFS_OK
          && browser_session_opfs_stat(
                 &session, "https://files.test/other", "/saves/state.bin",
                 &view) == BROWSER_OPFS_OK
          && view.kind == BROWSER_OPFS_FILE
          && view.data_length == sizeof(payload)
          && view.generation != 0
          && memcmp(view.data, payload, sizeof(payload)) == 0
          && browser_session_opfs_stat(
                 &session, "https://other.test/", "/saves/state.bin",
                 &view) == BROWSER_OPFS_NOT_FOUND);
    const char *name = NULL;
    CHECK(browser_session_opfs_child(
              &session, "https://files.test/", "/saves", 0,
              &name, &view) == BROWSER_OPFS_OK
          && strcmp(name, "state.bin") == 0
          && view.kind == BROWSER_OPFS_FILE
          && browser_session_opfs_remove(
                 &session, "https://files.test/", "/saves", false)
                 == BROWSER_OPFS_NOT_EMPTY);
    unsigned char too_large[BROWSER_OPFS_FILE_BYTE_LIMIT + 1u];
    memset(too_large, 0xa5, sizeof(too_large));
    CHECK(browser_session_opfs_write(
              &session, "https://files.test/", "/saves/state.bin",
              too_large, sizeof(too_large)) == BROWSER_OPFS_QUOTA_EXCEEDED
          && browser_session_opfs_stat(
                 &session, "https://files.test/", "/saves/state.bin",
                 &view) == BROWSER_OPFS_OK
          && view.data_length == sizeof(payload)
          && memcmp(view.data, payload, sizeof(payload)) == 0);
    uint64_t old_generation = view.generation;
    CHECK(browser_session_opfs_remove(
              &session, "https://files.test/", "/saves/state.bin", false)
              == BROWSER_OPFS_OK
          && browser_session_opfs_create(
                 &session, "https://files.test/", "/saves/state.bin",
                 BROWSER_OPFS_FILE) == BROWSER_OPFS_OK
          && browser_session_opfs_write(
                 &session, "https://files.test/", "/saves/state.bin",
                 payload, sizeof(payload)) == BROWSER_OPFS_OK
          && browser_session_opfs_stat(
                 &session, "https://files.test/", "/saves/state.bin", &view)
                 == BROWSER_OPFS_OK
          && view.generation != old_generation);
    BrowserSiteDataUsage usage = {0};
    CHECK(browser_session_site_data_usage(
              &session, "https://files.test/", &usage)
          && usage.opfs_entry_count == 2
          && usage.opfs_bytes == sizeof(payload));
    browser_session_set_site_data_allowed(&session, false);
    CHECK(browser_session_opfs_stat(
              &session, "https://files.test/", "/", &view)
              == BROWSER_OPFS_UNAVAILABLE);
    browser_session_set_site_data_allowed(&session, true);
    CHECK(browser_session_captive_portal_begin(
              &session, "http://portal.test/")
          && browser_session_opfs_stat(
                 &session, "http://portal.test/", "/", &view)
                 == BROWSER_OPFS_UNAVAILABLE);
    browser_session_captive_portal_end(&session);
    CHECK(browser_session_opfs_stat(
              &session, "https://files.test/", "/saves/state.bin", &view)
              == BROWSER_OPFS_OK
          && browser_session_clear_site_data(
                 &session, "https://files.test/")
          && browser_session_opfs_stat(
                 &session, "https://files.test/", "/saves/state.bin", &view)
                 == BROWSER_OPFS_NOT_FOUND);
    CHECK(browser_session_opfs_create(
              &session, "https://files.test/", "/session.bin",
              BROWSER_OPFS_FILE) == BROWSER_OPFS_OK);
    browser_session_opfs_clear_all(&session);
    CHECK(session.site_store == NULL
          && browser_session_opfs_stat(
                 &session, "https://files.test/", "/session.bin", &view)
                 == BROWSER_OPFS_NOT_FOUND);
    browser_session_destroy(&session);
    CHECK(budget->current == baseline);
    return 0;
}

static TilefinchRequestContext overlay_test_context(const char *url)
{
    return (TilefinchRequestContext) {
        .target_url = url, .initiator_url = url, .top_level_url = url,
        .method = "GET", .mode = TILEFINCH_REQUEST_MODE_NAVIGATE,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_DOCUMENT,
        .top_level_navigation = true
    };
}

/* Every request carries a private overlay of the jar. It must cost only
   what it copies, yet stage Set-Cookie exactly as the jar would, through
   the per-domain and global eviction limits. */
static int test_cookie_overlay_footprint_and_equivalence(Budget *budget)
{
    size_t baseline = budget->current;
    BrowserSession session, mirror;
    static char overlay_header[8192], jar_header[8192];
    static const char *const urls[] = {
        "https://www.a.test/", "https://www.b.test/", "https://www.c.test/"
    };
    CHECK(browser_session_init(&session, budget, 32u * 1024u)
          && browser_session_init(&mirror, budget, 32u * 1024u));
    size_t before = budget->current;
    BrowserCookieOverlay *empty =
        browser_session_cookie_overlay_create(budget, &session);
    size_t empty_cost = budget->current - before;
    browser_cookie_overlay_destroy(empty);
    fprintf(stderr, "cookie overlay: empty jar %zu bytes\n", empty_cost);
    CHECK(empty != NULL && empty_cost < 1024u);
    for (unsigned i = 0; i < 40u; ++i) {
        char cookie[96];
        const char *url = urls[i % 2u];
        snprintf(cookie, sizeof(cookie), "seed%u=v%u; Domain=%s; Path=/",
                 i, i, i % 2u ? "b.test" : "a.test");
        TilefinchRequestContext context = overlay_test_context(url);
        CHECK(browser_session_cookie_set_http_context(&session, &context, cookie)
              && browser_session_cookie_set_http_context(&mirror, &context, cookie));
    }
    before = budget->current;
    BrowserCookieOverlay *overlay =
        browser_session_cookie_overlay_create(budget, &session);
    size_t populated_cost = budget->current - before;
    fprintf(stderr, "cookie overlay: 40 cookies %zu bytes (table entry %zu)\n",
            populated_cost, sizeof(BrowserCookieEntry));
    CHECK(overlay != NULL
          && populated_cost < 40u * sizeof(BrowserCookieEntry) + 4096u);
    /* Grow through both limits: a.test past its per-domain bound, then a new
       domain past the global table. */
    for (unsigned i = 0; i < 48u; ++i) {
        char cookie[96];
        const char *url = urls[i < 24u ? 0 : 2];
        snprintf(cookie, sizeof(cookie), "staged%u=w%u; Domain=%s; Path=/",
                 i, i, i < 24u ? "a.test" : "c.test");
        TilefinchRequestContext context = overlay_test_context(url);
        bool staged = browser_cookie_overlay_set_http_context(
            overlay, &context, cookie);
        bool published = browser_session_cookie_set_http_context(
            &mirror, &context, cookie);
        CHECK(staged == published);
        for (size_t u = 0; u < 3u; ++u) {
            TilefinchRequestContext read = overlay_test_context(urls[u]);
            CHECK(browser_cookie_overlay_header_context(
                      overlay, &read, overlay_header, sizeof(overlay_header))
                  && browser_session_cookie_header_context(
                      &mirror, &read, jar_header, sizeof(jar_header))
                  && strcmp(overlay_header, jar_header) == 0);
        }
    }
    CHECK(contains_cookie(overlay_header, "staged47"));
    /* A missing session still has no jar to read. */
    CHECK(!browser_session_cookie_get(
              NULL, urls[0], jar_header, sizeof(jar_header))
          && !browser_session_cookie_header(
              NULL, urls[0], jar_header, sizeof(jar_header)));
    browser_cookie_overlay_destroy(overlay);
    browser_session_destroy(&mirror);
    browser_session_destroy(&session);
    CHECK(budget->current == baseline);
    return 0;
}

/* A jar whose matching cookies outgrow BROWSER_COOKIE_HEADER_CAPACITY sends a
   bounded header that keeps the site's credentials, rather than going out
   with no cookies at all (review 2026-10-21 M4). */
static int test_cookie_header_bound(Budget *budget)
{
    size_t baseline = budget->current;
    BrowserSession session;
    BrowserCookieDiagnostics diagnostics;
    static char header[BROWSER_COOKIE_HEADER_CAPACITY];
    static char overlay_header[BROWSER_COOKIE_HEADER_CAPACITY];
    static const char *const credentials[] = {"account", "sid"};
    char small[512] = "stale";
    TilefinchRequestContext context =
        overlay_test_context("https://www.bound.test/");
    CHECK(browser_session_init(&session, budget, 32u * 1024u));
    browser_session_set_credential_cookies(&session, "bound.test",
                                           credentials, 2);
    browser_session_cookie_diagnostics(&session, true, NULL);
    /* 26 older cookies of 161 bytes each: about 4.2 KB of header from
       3.1 KB of values, inside the default 4 KiB jar. */
    for (unsigned i = 0; i < 26u; ++i) {
        char cookie[256];
        snprintf(cookie, sizeof(cookie),
                 "filler-cookie-with-a-long-name-number-%02u=%0120u; "
                 "Domain=bound.test; Path=/", i, i);
        CHECK(browser_session_cookie_set_http_context(
            &session, &context, cookie));
    }
    CHECK(browser_session_cookie_set_http_context(
              &session, &context, "account=a1b2c3; Domain=bound.test; Path=/")
          && browser_session_cookie_set_http_context(
              &session, &context, "sid=s1d; Domain=bound.test; Path=/")
          && browser_session_cookie_set_http_context(
              &session, &context, "session=x9; Path=/; HttpOnly")
          && browser_session_cookie_set_http_context(
              &session, &context, "__Secure-token=t0k; Path=/; Secure"));
    CHECK(browser_session_cookie_header_context(
        &session, &context, header, sizeof(header)));
    CHECK(strlen(header) < BROWSER_COOKIE_HEADER_CAPACITY
          && contains_cookie(header, "account")
          && contains_cookie(header, "sid")
          && contains_cookie(header, "session")
          && contains_cookie(header, "__Secure-token"));
    /* The credentials take 55 bytes; 24 fillers fill the rest in header
       order, and kept cookies keep that order. */
    CHECK(contains_cookie(header, "filler-cookie-with-a-long-name-number-23")
          && !contains_cookie(header, "filler-cookie-with-a-long-name-number-24")
          && !contains_cookie(header, "filler-cookie-with-a-long-name-number-25")
          && strstr(header, "filler-cookie-with-a-long-name-number-23")
                 < strstr(header, "account=")
          && strncmp(header, "filler-cookie-with-a-long-name-number-00=", 41)
                 == 0);
    /* Only the header the transport sends counts omissions: neither a
       header built from the jar nor a document.cookie read does. */
    char *script_cookies = budget_malloc(budget, BROWSER_COOKIE_HEADER_CAPACITY);
    CHECK(script_cookies != NULL
          && browser_session_cookie_get(&session, "https://www.bound.test/",
              script_cookies, BROWSER_COOKIE_HEADER_CAPACITY));
    budget_free(budget, script_cookies);
    browser_session_cookie_diagnostics(&session, false, &diagnostics);
    CHECK(diagnostics.header_omissions == 0u);
    /* The transport's request-private copy sends the same header. */
    BrowserCookieOverlay *overlay =
        browser_session_cookie_overlay_create(budget, &session);
    CHECK(overlay != NULL
          && browser_cookie_overlay_header_context(
              overlay, &context, overlay_header, sizeof(overlay_header))
          && strcmp(overlay_header, header) == 0);
    browser_cookie_overlay_destroy(overlay);
    browser_session_cookie_diagnostics(&session, false, &diagnostics);
    CHECK(diagnostics.header_omissions == 2u);
    /* A buffer below the bound still gets all or nothing. */
    CHECK(!browser_session_cookie_header_context(
              &session, &context, small, sizeof(small))
          && small[0] == '\0');
    /* One cookie no header could carry is left out on its own. */
    static char huge[4200];
    memcpy(huge, "huge=", 5);
    memset(huge + 5, 'h', 4092);
    snprintf(huge + 5 + 4092, sizeof(huge) - 5 - 4092, "; Path=/; Secure");
    session.maximum_cookie_bytes = 16u * 1024u;
    TilefinchRequestContext big = overlay_test_context("https://big.test/");
    CHECK(browser_session_cookie_set_http_context(&session, &big, huge)
          && browser_session_cookie_set_http_context(
              &session, &big, "small=1; Path=/; Secure")
          && browser_session_cookie_header_context(
              &session, &big, header, sizeof(header))
          && strcmp(header, "small=1") == 0);
    overlay = browser_session_cookie_overlay_create(budget, &session);
    CHECK(overlay != NULL
          && browser_cookie_overlay_header_context(
              overlay, &big, overlay_header, sizeof(overlay_header))
          && strcmp(overlay_header, "small=1") == 0);
    browser_cookie_overlay_destroy(overlay);
    browser_session_cookie_diagnostics(&session, false, &diagnostics);
    CHECK(diagnostics.header_omissions == 3u);
    /* Credentials read straight from the jar, whatever the header size. */
    const char *value = NULL;
    size_t length = 0;
    CHECK(browser_session_cookie_value_context(
              &session, &big, "huge", &value, &length)
          && length == 4092u && value[0] == 'h'
          && !browser_session_cookie_value_context(
              &session, &big, "account", &value, &length)
          && value == NULL && length == 0
          && browser_session_cookie_value_context(
              &session, &context, "sid", &value, &length)
          && length == 3u && memcmp(value, "s1d", 3) == 0);
    browser_session_destroy(&session);
    CHECK(budget->current == baseline);
    return 0;
}

/* When the bounded header leaves a cookie out, a less specific cookie of
   the same name must not be sent in its place: the server reads the first
   value of a name, which would then be the shadowed one (review 1021b
   NM2). */
static int test_cookie_header_bound_same_name(Budget *budget)
{
    size_t baseline = budget->current;
    BrowserSession session;
    static char header[BROWSER_COOKIE_HEADER_CAPACITY];
    static char large[4200];
    TilefinchRequestContext root = overlay_test_context("https://shadow.test/");
    TilefinchRequestContext app =
        overlay_test_context("https://shadow.test/app/page");
    CHECK(browser_session_init(&session, budget, 32u * 1024u));
    session.maximum_cookie_bytes = 16u * 1024u;
    /* Across ranks: an older HttpOnly id at / (rank 1) is shadowed by a
       script-visible id at /app (rank 2) too large for any header. */
    CHECK(browser_session_cookie_set_http_context(
              &session, &root, "id=stale; Path=/; HttpOnly")
          && browser_session_cookie_set_http_context(
              &session, &root, "other=1; Path=/"));
    memcpy(large, "id=", 3);
    memset(large + 3, 'n', 4094);
    snprintf(large + 3 + 4094, sizeof(large) - 3 - 4094, "; Path=/app");
    CHECK(browser_session_cookie_set_http_context(&session, &app, large));
    CHECK(browser_session_cookie_header_context(
              &session, &app, header, sizeof(header))
          && strcmp(header, "other=1") == 0);
    /* The page at / sees only its own id, which fits. */
    CHECK(browser_session_cookie_header_context(
              &session, &root, header, sizeof(header))
          && strcmp(header, "id=stale; other=1") == 0);
    /* Within one rank: neither id is HttpOnly. */
    CHECK(browser_session_cookie_set_http_context(
              &session, &root, "id=; Path=/; Max-Age=0")
          && browser_session_cookie_set_http_context(
              &session, &root, "id=stale; Path=/"));
    CHECK(browser_session_cookie_header_context(
              &session, &app, header, sizeof(header))
          && strcmp(header, "other=1") == 0);
    /* The most specific member may still go out alone when a later,
       shadowed one does not fit. */
    CHECK(browser_session_cookie_set_http_context(
              &session, &root, "id=; Path=/; Max-Age=0")
          && browser_session_cookie_set_http_context(
              &session, &app, "id=; Path=/app; Max-Age=0")
          && browser_session_cookie_set_http_context(
              &session, &app, "id=fresh; Path=/app"));
    large[3 + 4094] = '\0';
    CHECK(browser_session_cookie_set_http_context(&session, &root, large));
    CHECK(browser_session_cookie_header_context(
              &session, &app, header, sizeof(header))
          && strcmp(header, "id=fresh; other=1") == 0);
    browser_session_destroy(&session);
    CHECK(budget->current == baseline);
    return 0;
}

/* A request-private overlay is sized to the live cookies. It grows only
   for a cookie that passed its checks, and under budget pressure grows by
   the one slot the cookie needs (review 1021b NM6). */
static int test_cookie_overlay_growth_follows_checks(Budget *budget)
{
    size_t baseline = budget->current;
    BrowserSession session;
    static char header[BROWSER_COOKIE_HEADER_CAPACITY];
    static char large[1200];
    TilefinchRequestContext context =
        overlay_test_context("https://grow.test/");
    CHECK(browser_session_init(&session, budget, 32u * 1024u));
    session.maximum_cookie_bytes = 1024u;
    CHECK(browser_session_cookie_set_http_context(&session, &context, "a=1; Path=/")
          && browser_session_cookie_set_http_context(&session, &context, "b=2; Path=/"));
    BrowserCookieOverlay *overlay =
        browser_session_cookie_overlay_create(budget, &session);
    CHECK(overlay != NULL);
    /* Refused for its bytes: the full table must not grow. */
    memcpy(large, "big=", 4);
    memset(large + 4, 'x', 1100);
    snprintf(large + 4 + 1100, sizeof(large) - 4 - 1100, "; Path=/");
    size_t before = budget->current;
    CHECK(!browser_cookie_overlay_set_http_context(overlay, &context, large));
    CHECK(budget->current == before);
    /* Room for the value and one more slot, not for eight: still stored. */
    size_t limit = budget->limit;
    budget->limit = budget->current + 3u * sizeof(BrowserCookieEntry) + 256u;
    CHECK(browser_cookie_overlay_set_http_context(overlay, &context, "c=3; Path=/"));
    budget->limit = limit;
    CHECK(browser_cookie_overlay_header_context(
              overlay, &context, header, sizeof(header))
          && strcmp(header, "a=1; b=2; c=3") == 0);
    browser_cookie_overlay_destroy(overlay);
    browser_session_destroy(&session);
    CHECK(budget->current == baseline);
    return 0;
}

/* Servers send several cookie-date forms. An expiry we cannot read makes the
   cookie a session cookie, so a sign-out's "Expires in the past" left the old
   credential in the jar. */
static int test_cookie_date_forms(Budget *budget)
{
    static const struct { const char *text; int64_t epoch; } valid[] = {
        { "Tue, 07-Nov-2028 20:40:33 GMT", INT64_C(1857242433) },
        { "Tue, 07 Nov 2028 20:40:33 GMT", INT64_C(1857242433) },
        { "Tuesday, 07-Nov-28 20:40:33 GMT", INT64_C(1857242433) },
        { "Tue Nov 7 20:40:33 2028", INT64_C(1857242433) },
        { "7 nov 2028 20:40:33", INT64_C(1857242433) },
        { "Mon, 01-Jan-1990 00:00:00 GMT", INT64_C(631152000) },
        { "Thu, 01 Jan 1970 00:00:00 GMT", INT64_C(0) },
    };
    for (size_t i = 0; i < sizeof(valid) / sizeof(valid[0]); i++) {
        int64_t epoch = -1;
        bool parsed = browser_cookie_parse_date(
            valid[i].text, strlen(valid[i].text), &epoch);
        if (!parsed || epoch != valid[i].epoch)
            fprintf(stderr, "cookie date '%s' parsed=%d epoch=%lld\n",
                    valid[i].text, parsed, (long long) epoch);
        CHECK(parsed && epoch == valid[i].epoch);
    }
    static const char *const invalid[] = {
        "", "garbage", "Tue, 07-Nov-2028", "Tue, 32-Nov-2028 20:40:33 GMT",
        "Tue, 07-Foo-2028 20:40:33 GMT", "Tue, 07-Nov-1600 20:40:33 GMT",
        "Tue, 07-Nov-2028 24:40:33 GMT", "Tue, 07-Nov-2028 20:60:33 GMT",
        "Tue, 07-Nov-2028 20:40:60 GMT", "Tue, 31-Feb-2028 20:40:33 GMT",
        "Tue, 07-Nov-2 20:40:33 GMT",
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        int64_t epoch = -1;
        CHECK(!browser_cookie_parse_date(invalid[i], strlen(invalid[i]), &epoch));
    }

    size_t baseline = budget->current;
    BrowserSession session;
    char header[256];
    CHECK(browser_session_init(&session, budget, 32u * 1024u));
    TilefinchRequestContext context =
        overlay_test_context("https://dates.test/");
    CHECK(browser_session_cookie_set_http_context(
              &session, &context, "SID=old; Path=/; Secure")
          && browser_session_cookie_set_http_context(
              &session, &context,
              "SID=x; Path=/; Secure; Expires=Mon, 01-Jan-1990 00:00:00 GMT"));
    CHECK(!browser_session_cookie_header_context(
              &session, &context, header, sizeof(header))
          || header[0] == '\0');
    browser_session_destroy(&session);
    CHECK(budget->current == baseline);
    return 0;
}

/* A full jar makes room rather than dropping the newest cookie: a sign-in
   whose session cookie was refused because earlier browsing filled the jar
   only shows the sign-in page again. The eviction rules stay those of the slot
   table: script may not retire HttpOnly, nor an insecure origin Secure. */
static int test_cookie_batch_eviction(Budget *budget)
{
    size_t baseline = budget->current;
    BrowserSession session;
    char header[256];
    CHECK(browser_session_init(&session, budget, 32u * 1024u));
    session.maximum_cookie_bytes = 10;
    TilefinchRequestContext a = overlay_test_context("https://a.test/");
    TilefinchRequestContext b = overlay_test_context("https://b.test/");
    CHECK(browser_session_cookie_set_http_context(&session, &a, "empty="));
    CHECK(browser_session_cookie_set_http_context(&session, &a, "first=1234"));
    CHECK(browser_session_cookie_set_http_context(&session, &a, "keep=12"));
    CHECK(browser_session_cookie_set_http_context(&session, &b, "second=123"));
    CHECK(browser_session_cookie_set_http_context(&session, &b, "last=1"));
    size_t before = budget->current;
    budget_inject_failure_after(budget, 1);
    CHECK(!browser_session_cookie_set_http_context(&session, &b, "new=1234567"));
    budget_clear_failure_injection(budget);
    CHECK(budget->current == before && session.cookie_bytes == 10);
    CHECK(browser_session_cookie_header_context(&session, &a, header, sizeof(header))
          && strcmp(header, "empty=; first=1234; keep=12") == 0);
    CHECK(browser_session_cookie_header_context(&session, &b, header, sizeof(header))
          && strcmp(header, "second=123; last=1") == 0);
    /* After freeing four bytes, b outweighs a. Empty values reclaim
       nothing and should survive even if they are the oldest. */
    CHECK(browser_session_cookie_set_http_context(&session, &b, "new=1234567"));
    CHECK(session.cookie_bytes == 10);
    CHECK(browser_session_cookie_header_context(&session, &a, header, sizeof(header))
          && strcmp(header, "empty=; keep=12") == 0);
    CHECK(browser_session_cookie_header_context(&session, &b, header, sizeof(header))
          && strcmp(header, "last=1; new=1234567") == 0);
    browser_session_destroy(&session);
    CHECK(budget->current == baseline);
    return 0;
}

static int test_cookie_byte_quota_evicts_oldest(Budget *budget)
{
    size_t baseline = budget->current;
    BrowserSession session;
    char cookie[1400], header[4096];
    CHECK(browser_session_init(&session, budget, 32u * 1024u));
    /* The shipping jar holds a signed-in Google + YouTube cookie set. */
    CHECK(session.maximum_cookie_bytes >= 16u * 1024u);
    session.maximum_cookie_bytes = 4096u;
    TilefinchRequestContext ads = overlay_test_context("https://ads.test/");
    TilefinchRequestContext signin = overlay_test_context("https://signin.test/");
    for (unsigned i = 0; i < 4u; i++) {
        snprintf(cookie, sizeof(cookie), "old%u=%01000u; Path=/; Secure", i, i);
        CHECK(browser_session_cookie_set_http_context(&session, &ads, cookie));
    }
    CHECK(session.cookie_bytes == 4000u);
    snprintf(cookie, sizeof(cookie), "SID=%01200u; Path=/; Secure; HttpOnly", 7u);
    CHECK(browser_session_cookie_set_http_context(&session, &signin, cookie));
    /* Two oldest went; the newcomer and the rest stayed. */
    CHECK(session.cookie_bytes == 3200u);
    CHECK(browser_session_cookie_header_context(
              &session, &signin, header, sizeof(header))
          && strncmp(header, "SID=", 4) == 0);
    CHECK(browser_session_cookie_header_context(
              &session, &ads, header, sizeof(header))
          && strstr(header, "old0=") == NULL && strstr(header, "old1=") == NULL
          && strstr(header, "old2=") != NULL && strstr(header, "old3=") != NULL);

    /* Overwriting in place evicts nothing when the new size fits. */
    snprintf(cookie, sizeof(cookie), "old2=%01100u; Path=/; Secure", 2u);
    CHECK(browser_session_cookie_set_http_context(&session, &ads, cookie)
          && session.cookie_bytes == 3300u);

    /* A value larger than the whole quota is refused and evicts nothing. */
    memset(cookie, 'x', sizeof(cookie) - 1u);
    memcpy(cookie, "big=", 4);
    cookie[sizeof(cookie) - 1u] = '\0';
    session.maximum_cookie_bytes = 1300u;
    CHECK(!browser_session_cookie_set_http_context(&session, &ads, cookie)
          && session.cookie_bytes == 3300u);
    session.maximum_cookie_bytes = 4096u;

    /* An insecure origin cannot push out Secure cookies to make room. */
    TilefinchRequestContext plain = overlay_test_context("http://plain.test/");
    snprintf(cookie, sizeof(cookie), "p=%01000u; Path=/", 1u);
    CHECK(!browser_session_cookie_set_http_context(&session, &plain, cookie)
          && session.cookie_bytes == 3300u);
    browser_session_destroy(&session);
    CHECK(budget->current == baseline);
    return 0;
}

/* The cookie shapes a large account service's sign-in chain sets: host-locked
   and Secure prefixes, parent-domain credentials, extension attributes, dated
   expiries. All are stored and go out on the hosts they match. */
static int test_signin_shaped_cookies(Budget *budget)
{
    size_t baseline = budget->current;
    BrowserSession session;
    char header[4096];
    CHECK(browser_session_init(&session, budget, 32u * 1024u));
    TilefinchRequestContext accounts =
        overlay_test_context("https://accounts.sign.test/");
    TilefinchRequestContext www = overlay_test_context("https://www.sign.test/");
    static const char *const set_cookies[] = {
        "__Host-G=1:v; Expires=Tue, 07-Nov-2028 20:40:33 GMT; Path=/; Secure; "
        "HttpOnly; Priority=HIGH",
        "__Host-1L=v; Max-Age=63072000; Path=/; Secure; HttpOnly; SameSite=None",
        "__Secure-1S=v; Domain=.sign.test; Expires=Tue, 07-Nov-2028 20:40:33 GMT; "
        "Path=/; Secure; HttpOnly; Priority=HIGH; SameParty",
        "__Secure-3S=v; Domain=sign.test; Path=/; Secure; HttpOnly; "
        "SameSite=None; Partitioned",
        "SID=v; Domain=.sign.test; Path=/; Priority=HIGH",
        "HSID=v; Domain=.sign.test; Path=/; HttpOnly",
        "SIDCC=v; Domain=.sign.test; Path=/; Priority=HIGH; SameSite=lax",
        "LSID=v; Path=/; Secure; HttpOnly; SameSite=Strict",
    };
    for (size_t i = 0; i < sizeof(set_cookies) / sizeof(set_cookies[0]); i++) {
        bool stored = browser_session_cookie_set_http_context(
            &session, &accounts, set_cookies[i]);
        if (!stored) fprintf(stderr, "refused: %s\n", set_cookies[i]);
        CHECK(stored);
    }
    CHECK(browser_session_cookie_header_context(
              &session, &accounts, header, sizeof(header))
          && strstr(header, "__Host-G=1:v") != NULL
          && strstr(header, "__Host-1L=v") != NULL
          && strstr(header, "__Secure-1S=v") != NULL
          && strstr(header, "SID=v") != NULL
          && strstr(header, "HSID=v") != NULL
          && strstr(header, "SIDCC=v") != NULL
          && strstr(header, "LSID=v") != NULL);
    CHECK(browser_session_cookie_header_context(
              &session, &www, header, sizeof(header))
          && strstr(header, "__Secure-1S=v") != NULL
          && strstr(header, "SID=v") != NULL
          && strstr(header, "__Host-") == NULL
          && strstr(header, "LSID=") == NULL);
    /* A __Host- cookie may not name a domain; a __Secure- one must be Secure. */
    CHECK(!browser_session_cookie_set_http_context(
              &session, &accounts, "__Host-X=v; Domain=sign.test; Path=/; Secure"));
    CHECK(!browser_session_cookie_set_http_context(
              &session, &accounts, "__Secure-X=v; Path=/"));
    browser_session_destroy(&session);
    CHECK(budget->current == baseline);
    return 0;
}

static int test_cookie_service_handoff_retention(Budget *budget)
{
    size_t baseline = budget->current;
    BrowserSession session;
    char header[1024];
    CHECK(browser_session_init(&session, budget, 32u * 1024u));
    /* A service handoff can set several related credentials before its
       final redirect. Later preferences must not evict the first one. */
    for (unsigned i = 0; i < 26u; ++i) {
        char cookie[96];
        snprintf(cookie, sizeof(cookie),
                 "handoff%u=value; Secure; HttpOnly; Domain=service.test; Path=/", i);
        CHECK(browser_session_cookie_set_http(&session, "https://auth.service.test/", cookie));
    }
    for (unsigned i = 0; i < 20u; ++i) {
        char cookie[96];
        snprintf(cookie, sizeof(cookie),
                 "peer%u=value; Secure; HttpOnly; Domain=peer.test; Path=/", i);
        CHECK(browser_session_cookie_set_http(&session, "https://auth.peer.test/", cookie));
    }
    TilefinchRequestContext context = {
        .target_url = "https://service.test/complete",
        .top_level_url = "https://service.test/complete", .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_NAVIGATE,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_DOCUMENT,
        .top_level_navigation = true
    };
    BrowserCookieOverlay *overlay = browser_session_cookie_overlay_create(budget, &session);
    CHECK(overlay != NULL && browser_cookie_overlay_header_context(
              overlay, &context, header, sizeof(header)));
    for (unsigned i = 0; i < 26u; ++i) {
        char name[32];
        snprintf(name, sizeof(name), "handoff%u", i);
        CHECK(contains_cookie(header, name));
    }
    browser_cookie_overlay_destroy(overlay);
    browser_session_destroy(&session);
    CHECK(budget->current == baseline);
    return 0;
}

/* A site with more cookies than one fixed buffer holds keeps and sends them
   all, up to the header bound; script reads them at any length. A site that
   fills the jar makes room among its own cookies first. */
static int test_cookie_jar_grows_with_the_site(Budget *budget)
{
    size_t baseline = budget->current;
    BrowserSession session;
    TilefinchRequestContext site = overlay_test_context("https://many.test/");
    TilefinchRequestContext other = overlay_test_context("https://other.test/");
    char cookie[640], name[32];
    CHECK(browser_session_init(&session, budget, 32u * 1024u)
          && session.cookies == NULL && session.cookie_capacity == 0);
    CHECK(browser_session_cookie_set_http_context(
        &session, &other, "keep=1; Path=/"));
    for (unsigned i = 0; i < 150u; i++) {
        snprintf(cookie, sizeof(cookie), "many%u=%080u; Path=/", i, i);
        CHECK(browser_session_cookie_set_http_context(
            &session, &site, cookie));
    }
    BrowserCookieOverlay *overlay =
        browser_session_cookie_overlay_create(budget, &session);
    char *header = NULL, *script = NULL;
    CHECK(overlay != NULL && browser_cookie_overlay_header_copy(
                                 overlay, &site, budget, &header)
          && header != NULL && strlen(header) > 12000u
          && browser_session_cookie_get_copy(&session, &site, &script)
          && script != NULL && strcmp(script, header) == 0);
    for (unsigned i = 0; i < 150u; i++) {
        snprintf(name, sizeof(name), "many%u", i);
        CHECK(contains_cookie(header, name));
    }
    budget_free(budget, header);
    budget_free(budget, script);
    /* Past the bound the oldest still go first and the header is whole. */
    for (unsigned i = 0; i < 40u; i++) {
        snprintf(cookie, sizeof(cookie), "wide%u=%0400u; Path=/", i, i);
        CHECK(browser_cookie_overlay_set_http_context(
            overlay, &site, cookie));
    }
    CHECK(browser_cookie_overlay_header_copy(
              overlay, &site, budget, &header)
          && header != NULL && strlen(header) < BROWSER_COOKIE_HEADER_LIMIT
          && strlen(header) > BROWSER_COOKIE_HEADER_LIMIT - 600u);
    budget_free(budget, header);
    browser_cookie_overlay_destroy(overlay);
    /* A full byte quota: the busy site's oldest go, not the other site's
       older one. */
    session.maximum_cookie_bytes = session.cookie_bytes;
    CHECK(browser_session_cookie_set_http_context(
              &session, &site, "last=one; Path=/")
          && browser_session_cookie_get_copy(&session, &other, &script)
          && script != NULL && strcmp(script, "keep=1") == 0);
    budget_free(budget, script);
    CHECK(browser_session_cookie_get_copy(&session, &site, &script)
          && script != NULL && !contains_cookie(script, "many0")
          && contains_cookie(script, "many1")
          && contains_cookie(script, "last"));
    budget_free(budget, script);
    browser_session_cookie_clear(&session);
    CHECK(session.cookies == NULL && session.cookie_bytes == 0);
    browser_session_destroy(&session);
    CHECK(budget->current == baseline);
    return 0;
}

static int test_cookie_admission_diagnostics(Budget *budget)
{
    size_t baseline = budget->current;
    BrowserSession session;
    BrowserCookieDiagnostics diagnostics;
    CHECK(browser_session_init(&session, budget, 32u * 1024u));
    browser_session_cookie_diagnostics(&session, false, &diagnostics);
    CHECK(!diagnostics.enabled && diagnostics.http_attempts == 0);
    browser_session_cookie_diagnostics(&session, true, NULL);
    for (unsigned i = 0; i < BROWSER_COOKIE_PER_DOMAIN_LIMIT + 2u; ++i) {
        char cookie[80];
        snprintf(cookie, sizeof(cookie), "cookie%u=value; Secure; HttpOnly; Path=/", i);
        CHECK(browser_session_cookie_set_http(&session, "https://cookie.test/", cookie));
    }
    browser_session_cookie_diagnostics(&session, false, &diagnostics);
    CHECK(diagnostics.http_attempts == BROWSER_COOKIE_PER_DOMAIN_LIMIT + 2u
          && diagnostics.evictions == 2u && diagnostics.refused == 0
          && diagnostics.peak_value_bytes > 0);
    session.maximum_cookie_bytes = 1;
    CHECK(!browser_session_cookie_set_http(&session, "https://other.test/",
                                          "large=value; Secure; Path=/"));
    browser_session_cookie_diagnostics(&session, false, &diagnostics);
    CHECK(diagnostics.byte_refusals == 1u && diagnostics.refused == 1u);
    session.maximum_cookie_bytes = 4096;
    size_t limit = budget->limit;
    budget->limit = budget->current;
    CHECK(!browser_session_cookie_set_http(&session, "https://other.test/",
                                          "new=value; Secure; Path=/"));
    budget->limit = limit;
    browser_session_cookie_diagnostics(&session, false, &diagnostics);
    CHECK(diagnostics.allocation_refusals == 1u && diagnostics.refused == 2u);
    /* A path beyond the inline slot draws on the long-path allowance; its
       refusal is a byte refusal too. */
    char deep[BROWSER_ORIGIN_LIMIT + 64u];
    int used = snprintf(deep, sizeof(deep), "deep=value; Secure; Path=/");
    while ((size_t) used + 2u < sizeof(deep)) deep[used++] = 'd';
    deep[used] = '\0';
    session.maximum_cookie_long_path_bytes = 1;
    CHECK(!browser_session_cookie_set_http(&session, "https://other.test/", deep));
    browser_session_cookie_diagnostics(&session, false, &diagnostics);
    CHECK(diagnostics.byte_refusals == 2u && diagnostics.refused == 3u);
    browser_session_destroy(&session);
    CHECK(budget->current == baseline);
    browser_session_cookie_diagnostics(NULL, false, &diagnostics);
    CHECK(!diagnostics.enabled && diagnostics.http_attempts == 0);
    return 0;
}

int main(void)
{
    Budget budget;
    /* This test deliberately keeps two independent session tables alive. */
    budget_init(&budget, 1024u * 1024u);
    size_t empty_budget = budget.current;
    CHECK(test_cookie_admission_diagnostics(&budget) == 0);
    CHECK(test_cookie_jar_grows_with_the_site(&budget) == 0);
    CHECK(test_cookie_header_bound(&budget) == 0);
    CHECK(test_cookie_header_bound_same_name(&budget) == 0);
    CHECK(test_cookie_overlay_growth_follows_checks(&budget) == 0);
    CHECK(test_cookie_date_forms(&budget) == 0);
    CHECK(test_signin_shaped_cookies(&budget) == 0);
    CHECK(test_cookie_byte_quota_evicts_oldest(&budget) == 0);
    CHECK(test_cookie_batch_eviction(&budget) == 0);
    CHECK(test_cookie_service_handoff_retention(&budget) == 0);
    CHECK(test_cookie_overlay_footprint_and_equivalence(&budget) == 0);
    TilefinchRequestContext opaque_context = {
        .target_url = "https://opaque.test/api",
        .initiator_url = "https://opaque.test/frame",
        .top_level_url = "https://opaque.test/frame",
        .method = "GET", .mode = TILEFINCH_REQUEST_MODE_CORS,
        .credentials = TILEFINCH_CREDENTIALS_SAME_ORIGIN,
        .destination = TILEFINCH_DESTINATION_FETCH,
        .initiator_opaque = true
    };
    CHECK(tilefinch_request_context_valid(&opaque_context)
          && !tilefinch_request_same_origin(&opaque_context)
          && !tilefinch_request_same_site(&opaque_context)
          && !tilefinch_request_sends_credentials(&opaque_context)
          && strcmp(tilefinch_request_fetch_site(&opaque_context),
                    "cross-site") == 0);
    CHECK(test_bounded_site_adapter_state(&budget) == 0);
    CHECK(test_site_data_inspection_and_clear(&budget) == 0);
    CHECK(test_bounded_origin_private_file_system(&budget) == 0);
    CHECK(test_bounded_site_adapter_document_cache(&budget) == 0);
    CHECK(test_global_site_data_policy(&budget) == 0);
    CHECK(test_cookie_eviction_guard(&budget) == 0);
    CHECK(test_redacted_cookie_seed(&budget) == 0);
    CHECK(test_security_site_state(&budget) == 0);
    CHECK(test_active_mixed_content_block(&budget) == 0);
    CHECK(test_typed_resource_grants() == 0);
    CHECK(test_resource_cache_partitioning(&budget) == 0);
    CHECK(test_stylesheet_cache_signature_tracks_ram_authority(&budget) == 0);
    CHECK(test_module_cache_provenance() == 0);
    CHECK(test_module_cache_record_from_fetch() == 0);
    CHECK(test_response_cache_provenance() == 0);
    CHECK(test_typed_response_security_and_request_authority(&budget) == 0);
    CHECK(test_websocket_policy_and_close_payload(&budget) == 0);
    BrowserSession expiry_session;
    char expiry_cookie[160];
    static char expiry_header[BROWSER_COOKIE_HEADER_CAPACITY];
    CHECK(browser_session_init(
        &expiry_session, &budget, 32u * 1024u)
          && expiry_session.accounting_bytes
                 == sizeof(expiry_session.cache)
                    + sizeof(expiry_session.site_adapter_state)
                    + sizeof(expiry_session.site_adapter_document_cache)
                    + sizeof(expiry_session.client_hints)
          && budget.external_reserved == expiry_session.accounting_bytes
          && budget_categories_reconcile(&budget));
    for (size_t i = 0; i < BROWSER_COOKIE_ENTRIES; i++) {
        char expiry_url[96];
        int url_written = snprintf(
            expiry_url, sizeof(expiry_url),
            "https://expiry-%zu.test/", i / BROWSER_COOKIE_PER_DOMAIN_LIMIT);
        int written = snprintf(
            expiry_cookie, sizeof(expiry_cookie),
            "stale-%02zu=old; Path=/; Secure; Max-Age=3600", i);
        CHECK(url_written > 0
              && (size_t) url_written < sizeof(expiry_url)
              && written > 0 && (size_t) written < sizeof(expiry_cookie));
        CHECK(browser_session_cookie_set_http(
            &expiry_session, expiry_url, expiry_cookie));
    }
    CHECK(expiry_session.cookie_bytes == BROWSER_COOKIE_ENTRIES * 3u);
    for (size_t i = 0; i < expiry_session.cookie_capacity; i++) {
        CHECK(expiry_session.cookies[i].value != NULL);
        expiry_session.cookies[i].expires_at = 1;
    }
    CHECK(browser_session_cookie_set_http(
        &expiry_session, "https://expiry.test/",
        "fresh-name=fresh; Path=/; Secure; Max-Age=3600"));
    size_t occupied = 0;
    for (size_t i = 0; i < expiry_session.cookie_capacity; i++) {
        if (expiry_session.cookies[i].value != NULL) occupied++;
    }
    CHECK(occupied == 1 && expiry_session.cookie_bytes == 5
          && browser_session_cookie_header(
              &expiry_session, "https://expiry.test/", expiry_header,
              sizeof(expiry_header))
          && strcmp(expiry_header, "fresh-name=fresh") == 0);
    browser_session_destroy(&expiry_session);
    CHECK(budget.current == empty_budget && budget.external_reserved == 0
          && budget_categories_reconcile(&budget));

    puts("test: long cookie paths are on-demand and per-domain slots evict");
    CHECK(browser_session_init(
        &expiry_session, &budget, 32u * 1024u));
    char long_cookie_url[768] = "https://long.test/";
    size_t long_prefix = strlen(long_cookie_url);
    memset(long_cookie_url + long_prefix, 'a', 420);
    memcpy(long_cookie_url + long_prefix + 420, "/leaf", 6);
    CHECK(browser_session_cookie_set_http(
              &expiry_session, long_cookie_url,
              "long-path=ok; Secure")
          && expiry_session.cookie_long_path_bytes > BROWSER_ORIGIN_LIMIT
          && browser_session_cookie_header(
              &expiry_session, long_cookie_url, expiry_header,
              sizeof(expiry_header))
          && strcmp(expiry_header, "long-path=ok") == 0);
    for (size_t i = 0; i < BROWSER_COOKIE_PER_DOMAIN_LIMIT + 1u; i++) {
        int written = snprintf(
            expiry_cookie, sizeof(expiry_cookie),
            "bounded-%02zu=v; Path=/; Secure", i);
        CHECK(written > 0 && (size_t) written < sizeof(expiry_cookie)
              && browser_session_cookie_set_http(
                  &expiry_session, "https://bounded.test/",
                  expiry_cookie));
    }
    CHECK(browser_session_cookie_set_http(
              &expiry_session, "https://other.test/",
              "other=kept; Path=/; Secure")
          && browser_session_cookie_header(
              &expiry_session, "https://bounded.test/", expiry_header,
              sizeof(expiry_header))
          && strstr(expiry_header, "bounded-00=") == NULL
          && strstr(expiry_header, "bounded-01=v") != NULL
          && browser_session_cookie_header(
              &expiry_session, "https://other.test/", expiry_header,
              sizeof(expiry_header))
          && strcmp(expiry_header, "other=kept") == 0);
    browser_session_destroy(&expiry_session);
    CHECK(budget.current == empty_budget && budget.external_reserved == 0
          && budget_categories_reconcile(&budget));

    BrowserSession overlay_session;
    char overlay_header[512];
    CHECK(browser_session_init(
        &overlay_session, &budget, 32u * 1024u));
    CHECK(browser_session_cookie_set_http(
        &overlay_session, "https://target.test/",
        "sid=secret; Path=/; Secure; HttpOnly"));
    /* A deeper insecure cookie would serialize before the root Secure cookie
       and shadow it at the server. Reject creation and deletion attempts. */
    CHECK(!browser_session_cookie_set_http(
              &overlay_session, "http://target.test/login/index",
              "sid=attacker; Path=/login")
          && !browser_session_cookie_set_http(
              &overlay_session, "http://target.test/login/index",
              "sid=; Path=/login; Max-Age=0")
          && browser_session_cookie_header(
              &overlay_session, "https://target.test/login/index",
              overlay_header, sizeof(overlay_header))
          && strcmp(overlay_header, "sid=secret") == 0);
    /* Compatible parent/subdomain scopes receive the same protection. */
    CHECK(browser_session_cookie_set_http(
              &overlay_session, "https://target.test/",
              "domain-sid=secret; Domain=target.test; Path=/; Secure")
          && !browser_session_cookie_set_http(
              &overlay_session, "http://sub.target.test/login/index",
              "domain-sid=attacker; Path=/login"));
    /* Different names and disjoint paths cannot shadow the Secure entry. */
    CHECK(browser_session_cookie_set_http(
              &overlay_session, "http://target.test/login/index",
              "other-sid=allowed; Path=/login")
          && browser_session_cookie_set_http(
              &overlay_session, "https://target.test/admin/index",
              "area-sid=secret; Path=/admin; Secure")
          && browser_session_cookie_set_http(
              &overlay_session, "http://target.test/login/index",
              "area-sid=allowed; Path=/login"));
    /* Partitioned and unpartitioned cookies can co-serialize for a matching
       top-level site, so the conservative overlay guard crosses both jars. */
    TilefinchRequestContext partitioned_overlay = {
        .target_url = "https://target.test/",
        .initiator_url = "https://top-a.test/",
        .top_level_url = "https://top-a.test/",
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_FETCH
    };
    CHECK(browser_session_cookie_set_http_context(
        &overlay_session, &partitioned_overlay,
        "partition-sid=secret; Path=/; Secure; SameSite=None; Partitioned"));
    TilefinchRequestContext unpartitioned_overlay = partitioned_overlay;
    unpartitioned_overlay.target_url = "http://target.test/login/index";
    /* Ordinary cross-site cookies are ignored without exposing a storage
       oracle. Once the site grant exists, the overlay guard still prevents
       the insecure cookie from shadowing its Partitioned Secure peer. */
    CHECK(browser_session_cookie_set_http_context(
        &overlay_session, &unpartitioned_overlay,
        "partition-sid=allowed; Path=/login"));
    CHECK(browser_session_set_third_party_cookie_site_allowed(
        &overlay_session, "https://top-a.test/", true));
    CHECK(!browser_session_cookie_set_http_context(
        &overlay_session, &unpartitioned_overlay,
        "partition-sid=allowed; Path=/login"));

    /* Redirect following needs a private cookie jar, but must not duplicate
       the storage and cache tables from BrowserSession. This budget is large
       enough for the cookies and their table, yet too small for the
       historical full-session overlay. */
    Budget redirect_budget;
    budget_init(&redirect_budget, 16u * 1024u);
    BrowserCookieOverlay *redirect_overlay =
        browser_session_cookie_overlay_create(
            &redirect_budget, &overlay_session);
    CHECK(redirect_overlay != NULL);
    TilefinchRequestContext redirect_context = {
        .target_url = "https://target.test/login/index",
        .initiator_url = "https://target.test/start",
        .top_level_url = "https://target.test/start",
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_NAVIGATE,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_DOCUMENT,
        .top_level_navigation = true
    };
    size_t source_cookie_bytes = overlay_session.cookie_bytes;
    CHECK(browser_cookie_overlay_header_context(
              redirect_overlay, &redirect_context,
              overlay_header, sizeof(overlay_header))
          && contains_cookie(overlay_header, "sid")
          && browser_cookie_overlay_set_http_context(
              redirect_overlay, &redirect_context,
              "redirect-only=staged; Path=/; Secure; HttpOnly")
          && browser_cookie_overlay_header_context(
              redirect_overlay, &redirect_context,
              overlay_header, sizeof(overlay_header))
          && contains_cookie(overlay_header, "redirect-only")
          && overlay_session.cookie_bytes == source_cookie_bytes
          && browser_session_cookie_header_context(
              &overlay_session, &redirect_context,
              overlay_header, sizeof(overlay_header))
          && !contains_cookie(overlay_header, "redirect-only"));
    browser_cookie_overlay_destroy(redirect_overlay);
    CHECK(redirect_budget.current == 0);
    Budget redirect_failure_budget;
    budget_init(&redirect_failure_budget, 48u * 1024u);
    budget_inject_failure_after(&redirect_failure_budget, 2);
    CHECK(browser_session_cookie_overlay_create(
              &redirect_failure_budget, &overlay_session) == NULL
          && redirect_failure_budget.current == 0);
    browser_session_destroy(&overlay_session);
    CHECK(budget.current == empty_budget);

    BrowserSession domain_session;
    char domain_header[128];
    CHECK(browser_session_init(
        &domain_session, &budget, 32u * 1024u));
    /* Parent-domain cookies use the bundled PSL: valid registrable scopes
       reach siblings, while ICANN and PRIVATE suffixes remain isolated. */
    CHECK(browser_session_cookie_set_http(
              &domain_session, "https://www.example.com/",
              "parent=wide; Domain=.ExAmPlE.CoM; Path=/; Secure")
          && browser_session_cookie_set_http(
              &domain_session, "https://www.example.com/",
              "host=only; Path=/; Secure")
          && browser_session_cookie_header(
              &domain_session, "https://api.example.com/", domain_header,
              sizeof(domain_header))
          && contains_cookie(domain_header, "parent")
          && !contains_cookie(domain_header, "host")
          && !browser_session_cookie_set_http(
              &domain_session, "https://www.example.com/",
              "suffix=bad; Domain=com; Path=/; Secure")
          && !browser_session_cookie_set_http(
              &domain_session, "https://shop.example.co.uk/",
              "suffix=bad; Domain=co.uk; Path=/; Secure")
          && !browser_session_cookie_set_http(
              &domain_session, "https://alice.github.io/",
              "suffix=bad; Domain=github.io; Path=/; Secure")
          && !browser_session_cookie_set_http(
              &domain_session,
              "https://tenant.consent-portal.bedrock-agentcore.us-east-1.amazonaws.com/",
              "suffix=bad; Domain=consent-portal.bedrock-agentcore.us-east-1.amazonaws.com; Path=/; Secure")
          && !browser_session_cookie_set_http(
              &domain_session, "https://www.example.com/",
              "unrelated=bad; Domain=example.net; Path=/; Secure")
          && !browser_session_cookie_set_http(
              &domain_session, "https://127.0.0.1/",
              "numeric=bad; Domain=0.0.1; Path=/; Secure")
          && !browser_session_cookie_set_http(
              &domain_session, "https://www.example.com/",
              "__Host-invalid=value; Domain=example.com; Path=/; Secure"));
    /* An exact public-suffix host follows RFC 6265's safe exception and stays
       host-only; the Domain attribute is still visible to __Host- checks. */
    CHECK(browser_session_cookie_set_http(
              &domain_session, "https://test/",
              "suffix=exact; Domain=test; Path=/; Secure")
          && browser_session_cookie_header(
              &domain_session, "https://test/", domain_header,
              sizeof(domain_header))
          && strcmp(domain_header, "suffix=exact") == 0
          && browser_session_cookie_header(
              &domain_session, "https://sub.test/", domain_header,
              sizeof(domain_header))
          && domain_header[0] == '\0'
          && !browser_session_cookie_set_http(
              &domain_session, "https://test/",
              "__Host-invalid=value; Domain=test; Path=/; Secure"));
    browser_session_destroy(&domain_session);
    CHECK(budget.current == empty_budget);

    BrowserSession session;
    char header[1024];
    CHECK(browser_session_init(&session, &budget, 32u * 1024u));
    CHECK(!browser_session_storage_set(
        &session, "https://target.test/", true, "oversized", "x",
        SIZE_MAX));

    CHECK(browser_session_cookie_set_http(
        &session, "https://target.test/path/index",
        "strict=s; Path=/; Secure; SameSite=Strict"));
    CHECK(browser_session_cookie_set_http(
        &session, "https://target.test/path/index",
        "lax=l; Path=/; Secure; SameSite=Lax"));
    CHECK(browser_session_cookie_set_http(
        &session, "https://target.test/path/index",
        "none=n; Path=/; Secure; SameSite=None"));
    CHECK(!browser_session_cookie_set_http(
        &session, "https://target.test/",
        "bad-none=x; Path=/; SameSite=None"));
    CHECK(!browser_session_cookie_set_http(
        &session, "https://target.test/",
        "bad-domain=x; Domain=test; Path=/; Secure"));
    CHECK(!browser_session_cookie_set_http(
        &session, "https://target.test/",
        "__Host-bad=x; Domain=target.test; Path=/; Secure"));
    CHECK(!browser_session_cookie_set_http(
        &session, "https://target.test/", "bad name=x; Path=/; Secure"));
    CHECK(!browser_session_cookie_set_http(
        &session, "https://target.test/", "bad:name=x; Path=/; Secure"));
    CHECK(!browser_session_cookie_set_http(
        &session, "https://target.test/",
        "injected=x\r\nSet-Cookie: second=y; Path=/; Secure"));
    CHECK(!browser_session_cookie_set_http(
        &session, "https://target.test/", "nonascii=\xC3\xA9; Path=/; Secure"));
    CHECK(browser_session_cookie_set_http(
        &session, "https://target.test/",
        "server-only=secret; Path=/; Secure; HttpOnly"));
    CHECK(browser_session_cookie_set_http(
              &session, "https://target.test/", "ordered=root; Path=/; Secure")
          && browser_session_cookie_set_http(
              &session, "https://target.test/path/index",
              "ordered=deep; Path=/path; Secure")
          && browser_session_cookie_header(
              &session, "https://target.test/path/index", header,
              sizeof(header)));
    const char *deep_cookie = strstr(header, "ordered=deep");
    const char *root_cookie = strstr(header, "ordered=root");
    CHECK(deep_cookie != NULL && root_cookie != NULL
          && deep_cookie < root_cookie);
    char undersized_header[8] = "stale";
    CHECK(!browser_session_cookie_header(
              &session, "https://target.test/path/index",
              undersized_header, sizeof(undersized_header))
          && undersized_header[0] == '\0');
    CHECK(!browser_session_cookie_set(
        &session, "https://target.test/",
        "server-only=script; Path=/; Secure"));
    CHECK(!browser_session_cookie_set(
        &session, "https://target.test/",
        "server-only=; Path=/; Secure; Max-Age=0"));
    CHECK(browser_session_cookie_header(
        &session, "https://target.test/", header, sizeof(header))
          && strstr(header, "server-only=secret") != NULL);
    CHECK(!browser_session_cookie_set_http(
        &session, "http://target.test/",
        "server-only=insecure; Path=/"));

    TilefinchRequestContext request = {
        .target_url = "https://target.test/data",
        .initiator_url = "https://other.test/page",
        .top_level_url = "https://other.test/page",
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_FETCH
    };
    CHECK(browser_session_cookie_header_context(
        &session, &request, header, sizeof(header)));
    CHECK(!contains_cookie(header, "strict")
          && !contains_cookie(header, "lax")
          && !contains_cookie(header, "none"));
    CHECK(browser_session_set_third_party_cookie_site_allowed(
              &session, request.top_level_url, true)
          && browser_session_cookie_header_context(
              &session, &request, header, sizeof(header))
          && contains_cookie(header, "none"));

    /* NW-03: a cross-site frame (initiator other.test) in a target.test
       page requests target.test. The top-level site matches the target,
       but the requesting document is cross-site, so the site for cookies
       is null: Strict and Lax cookies stay home and SameSite=None goes. A
       same-site initiator in the same page gets all three. */
    TilefinchRequestContext cross_site_frame = {
        .target_url = "https://target.test/account/email",
        .initiator_url = "https://other.test/widget",
        .top_level_url = "https://target.test/",
        .method = "POST",
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_FETCH
    };
    CHECK(browser_session_cookie_header_context(
              &session, &cross_site_frame, header, sizeof(header))
          && !contains_cookie(header, "strict")
          && !contains_cookie(header, "lax")
          && contains_cookie(header, "none"));
    cross_site_frame.method = "GET";
    cross_site_frame.destination = TILEFINCH_DESTINATION_IMAGE;
    CHECK(browser_session_cookie_header_context(
              &session, &cross_site_frame, header, sizeof(header))
          && !contains_cookie(header, "strict")
          && !contains_cookie(header, "lax"));
    TilefinchRequestContext same_site_document = cross_site_frame;
    same_site_document.initiator_url = "https://www.target.test/page";
    CHECK(browser_session_cookie_header_context(
              &session, &same_site_document, header, sizeof(header))
          && contains_cookie(header, "strict")
          && contains_cookie(header, "lax")
          && contains_cookie(header, "none"));

    /* A Critical-CH restart is still the same frame request context. A
       default-SameSite response cookie is eligible for a same-site frame
       retry, but must remain withheld from an otherwise identical cross-site
       frame. */
    TilefinchRequestContext frame_retry = {
        .target_url = "https://frame.test/child",
        .initiator_url = "https://frame.test/parent",
        .top_level_url = "https://frame.test/parent",
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_NAVIGATE,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_FRAME
    };
    CHECK(browser_session_cookie_set_http_context(
              &session, &frame_retry,
              "frame-retry=seen; Path=/; Secure")
          && browser_session_cookie_header_context(
              &session, &frame_retry, header, sizeof(header))
          && contains_cookie(header, "frame-retry"));
    TilefinchRequestContext cross_site_frame_retry = frame_retry;
    cross_site_frame_retry.initiator_url = "https://other.test/parent";
    cross_site_frame_retry.top_level_url = "https://other.test/parent";
    CHECK(browser_session_cookie_header_context(
              &session, &cross_site_frame_retry, header, sizeof(header))
          && !contains_cookie(header, "frame-retry")
          && browser_session_cookie_header_context(
              &session, &frame_retry, header, sizeof(header))
          && contains_cookie(header, "frame-retry"));

    request.mode = TILEFINCH_REQUEST_MODE_NAVIGATE;
    request.destination = TILEFINCH_DESTINATION_DOCUMENT;
    request.top_level_navigation = true;
    CHECK(browser_session_cookie_header_context(
        &session, &request, header, sizeof(header)));
    CHECK(!contains_cookie(header, "strict")
          && contains_cookie(header, "lax")
          && contains_cookie(header, "none"));
    request.method = "POST";
    CHECK(browser_session_cookie_header_context(
        &session, &request, header, sizeof(header)));
    CHECK(!contains_cookie(header, "strict")
          && !contains_cookie(header, "lax")
          && contains_cookie(header, "none"));

    TilefinchRequestContext partition_set = {
        .target_url = "https://target.test/",
        .initiator_url = "https://top.test/",
        .top_level_url = "https://top.test/",
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_FETCH
    };
    CHECK(browser_session_cookie_set_http_context(
        &session, &partition_set,
        "part=p; Path=/; Secure; SameSite=None; Partitioned"));
    CHECK(!browser_session_cookie_set_http_context(
        &session, &partition_set,
        "bad-part=p; Path=/; SameSite=None; Partitioned"));
    CHECK(browser_session_cookie_header_context(
        &session, &partition_set, header, sizeof(header)));
    CHECK(contains_cookie(header, "part"));
    partition_set.top_level_url = "https://different.test/";
    CHECK(browser_session_cookie_header_context(
        &session, &partition_set, header, sizeof(header)));
    CHECK(!contains_cookie(header, "part"));

    request.credentials = TILEFINCH_CREDENTIALS_OMIT;
    CHECK(browser_session_cookie_header_context(
        &session, &request, header, sizeof(header)) && header[0] == '\0');
    CHECK(!browser_session_cookie_header_context(
              NULL, &request, header, sizeof(header))
          && header[0] == '\0');
    CHECK(!browser_session_cookie_set_http_context(
        &session, &request, "omitted=must-not-store; Path=/; Secure"));
    request.credentials = (TilefinchCredentialsMode) 99;
    CHECK(!browser_session_cookie_header_context(
              &session, &request, header, sizeof(header))
          && header[0] == '\0');
    request.credentials = TILEFINCH_CREDENTIALS_INCLUDE;
    CHECK(browser_session_cookie_header_context(
        &session, &request, header, sizeof(header))
          && !contains_cookie(header, "omitted"));

    TilefinchRequestContext default_port = {
        .target_url = "https://target.test:443/data",
        .initiator_url = "HTTPS://TARGET.TEST/page",
        .top_level_url = "https://target.test/",
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_CORS,
        .credentials = TILEFINCH_CREDENTIALS_SAME_ORIGIN,
        .destination = TILEFINCH_DESTINATION_FETCH
    };
    CHECK(browser_session_cookie_header_context(
        &session, &default_port, header, sizeof(header))
          && contains_cookie(header, "strict"));
    default_port.target_url = "https://other.test/data";
    CHECK(browser_session_cookie_header_context(
        &session, &default_port, header, sizeof(header))
          && header[0] == '\0');
    CHECK(!browser_session_cookie_set_http_context(
        &session, &default_port,
        "cross-origin-same-origin=must-not-store; Path=/; Secure"));
    default_port.credentials = TILEFINCH_CREDENTIALS_INCLUDE;
    CHECK(browser_session_cookie_header_context(
        &session, &default_port, header, sizeof(header))
          && !contains_cookie(header, "cross-origin-same-origin"));

    static const unsigned char cached[] = "canonical-cache";
    CHECK(browser_session_cache_put_response(
        &session, "HTTPS://Target.Test:443/a/../asset#one",
        cached, sizeof(cached) - 1, "\"v1\"", NULL, "text/plain"));
    CHECK(!browser_session_cache_put_response(
        &session, "https://user:secret@target.test/private",
        cached, sizeof(cached) - 1, "\"v1\"", NULL, "text/plain"));
    const BrowserCacheEntry *entry = browser_session_cache_lookup(
        &session, "https://target.test/asset#two");
    CHECK(entry != NULL
          && strcmp(entry->url, "https://target.test/asset") == 0
          && entry->length == sizeof(cached) - 1
          && memcmp(entry->data, cached, sizeof(cached) - 1) == 0);
    CHECK(browser_session_cache_put_http(
        &session, "https://target.test/invalid-age", cached,
        sizeof(cached) - 1, NULL, NULL, "text/plain",
        "max-age=5junk", NULL, 100));
    CHECK(browser_session_cache_match_http(
        &session, "https://target.test/invalid-age", 100, NULL)
          == BROWSER_CACHE_STALE);
    CHECK(browser_session_cache_put_http(
        &session, "https://target.test/negative-age", cached,
        sizeof(cached) - 1, NULL, NULL, "text/plain",
        "max-age=-1", NULL, 100));
    CHECK(browser_session_cache_match_http(
        &session, "https://target.test/negative-age", 100, NULL)
          == BROWSER_CACHE_STALE);
    CHECK(browser_session_cache_put_http(
        &session, "https://target.test/valid-age", cached,
        sizeof(cached) - 1, NULL, NULL, "text/plain",
        "max-age=5", NULL, 100));
    CHECK(browser_session_cache_match_http(
        &session, "https://target.test/valid-age", 104, NULL)
          == BROWSER_CACHE_FRESH);

    /* Shared ownership accepts only a complete allocation from its declared
       Budget, and a session never imports accounting from another envelope. */
    Budget foreign_budget;
    budget_init(&foreign_budget, 4096);
    unsigned char *foreign_data = budget_malloc(&foreign_budget, 16);
    unsigned char *short_data = budget_malloc(&budget, 4);
    CHECK(foreign_data != NULL && short_data != NULL
          && browser_shared_body_take(&budget, foreign_data, 16) == NULL
          && browser_shared_body_take(&budget, short_data, 5) == NULL);
    budget_free(&budget, short_data);
    BrowserSharedBody *foreign_body = browser_shared_body_take(
        &foreign_budget, foreign_data, 16);
    CHECK(foreign_body != NULL && foreign_body->references == 1
          && !browser_session_cache_put_http_shared(
              &session, "https://target.test/foreign", foreign_body,
              NULL, NULL, "application/octet-stream", "max-age=60", NULL,
              100)
          && foreign_body->references == 1
          && browser_session_cache_lookup(
              &session, "https://target.test/foreign") == NULL);
    browser_shared_body_release(foreign_body);
    CHECK(foreign_budget.current == 0);

    static const unsigned char fetched_payload[] = "fetch-result-shared";
    char *fetched_data = budget_malloc_category(
        &budget, BUDGET_CATEGORY_RESOURCE, sizeof(fetched_payload) - 1u);
    CHECK(fetched_data != NULL);
    memcpy(fetched_data, fetched_payload, sizeof(fetched_payload) - 1u);
    FetchResult fetched = {
        .budget = &budget,
        .data = fetched_data,
        .length = sizeof(fetched_payload) - 1u,
        .capacity = sizeof(fetched_payload) - 1u
    };
    CHECK(fetch_result_share_body(&fetched)
          && fetched.data == fetched_data && fetched.capacity == 0
          && fetched.shared_body != NULL
          && fetched.shared_body->data == (unsigned char *) fetched_data
          && fetched.shared_body->references == 1
          && fetch_result_share_body(&fetched)
          && fetched.shared_body->references == 1
          && browser_session_cache_put_http_shared(
              &session, "https://target.test/fetched-shared",
              fetched.shared_body, NULL, NULL, "text/javascript",
              "max-age=60", NULL, 100)
          && fetched.shared_body->references == 2);
    fetch_result_destroy(&fetched);
    entry = browser_session_cache_lookup(
        &session, "https://target.test/fetched-shared");
    CHECK(entry != NULL && entry->data == (unsigned char *) fetched_data
          && entry->body != NULL && entry->body->references == 1);

    static const unsigned char shared_payload[] = "shared-cache-body";
    unsigned char *owned_payload = budget_malloc_category(
        &budget, BUDGET_CATEGORY_RESOURCE, sizeof(shared_payload) - 1u);
    CHECK(owned_payload != NULL);
    memcpy(owned_payload, shared_payload, sizeof(shared_payload) - 1u);
    BrowserSharedBody *shared = browser_shared_body_take(
        &budget, owned_payload, sizeof(shared_payload) - 1u);
    CHECK(shared != NULL && shared->references == 1);
    CHECK(browser_session_cache_put_http_shared(
        &session, "https://target.test/shared", shared, NULL, NULL,
        "application/octet-stream", "max-age=60", NULL, 100));
    CHECK(shared->references == 2);
    browser_shared_body_release(shared);

    entry = browser_session_cache_lookup(
        &session, "https://target.test/shared");
    CHECK(entry != NULL && entry->body != NULL
          && entry->data == owned_payload
          && entry->body->references == 1
          && memcmp(entry->data, shared_payload,
                    sizeof(shared_payload) - 1u) == 0);

    size_t cache_bytes_before_reclaim = session.cache_bytes;
    size_t cache_evictions_before_reclaim = session.cache_evictions;
    size_t physically_reclaimed = browser_session_cache_reclaim(&session, 1);
    CHECK(physically_reclaimed > 0
          && session.cache_bytes < cache_bytes_before_reclaim
          && session.cache_evictions == cache_evictions_before_reclaim + 1);

    /* Prospective cache-size accounting must not wrap at the 32-bit/size_t
       boundary and admit an entry that is actually over quota. */
    BrowserSession overflow_session;
    CHECK(browser_session_init(&overflow_session, &budget, SIZE_MAX));
    unsigned char *overflow_data = budget_malloc(&budget, 8);
    CHECK(overflow_data != NULL);
    BrowserSharedBody *overflow_body = browser_shared_body_take(
        &budget, overflow_data, 8);
    CHECK(overflow_body != NULL);
    overflow_session.cache_bytes = SIZE_MAX - 4;
    CHECK(!browser_session_cache_put_http_shared(
        &overflow_session, "https://example.test/overflow", overflow_body,
        NULL, NULL, "application/octet-stream", "max-age=60", NULL, 1));
    CHECK(overflow_session.cache_bytes == SIZE_MAX - 4);
    overflow_session.cache_bytes = 0;
    browser_shared_body_release(overflow_body);
    browser_session_destroy(&overflow_session);

    /* Deep audit regressions: CSP oversized meta/header fail-closed,
       case-insensitive __Host-/__Secure- cookie prefixes & explicit Path,
       and Vary: User-Agent cache class separation. */
    {
        TilefinchContentSecurityPolicy meta_csp = {0};
        tilefinch_csp_bind_document_origin(&meta_csp, "https://page.test/");
        char huge_meta[TILEFINCH_CSP_STORAGE_BYTES + 128u];
        memcpy(huge_meta, "default-src 'none'; script-src ", 31u);
        memset(huge_meta + 31u, 'a', sizeof(huge_meta) - 32u);
        huge_meta[sizeof(huge_meta) - 1u] = '\0';
        CHECK(tilefinch_csp_add_meta_policy(&meta_csp, huge_meta,
                                            sizeof(huge_meta) - 1u));
        CHECK(meta_csp.failed && !meta_csp.valid
              && !tilefinch_csp_allows_inline_script(&meta_csp, NULL));

        TilefinchContentSecurityPolicy hdr_csp = {0};
        char huge_hdr[TILEFINCH_CSP_STORAGE_BYTES + 128u];
        memcpy(huge_hdr, "content-security-policy: default-src ", 37u);
        memset(huge_hdr + 37u, 'b', sizeof(huge_hdr) - 39u);
        huge_hdr[sizeof(huge_hdr) - 2u] = '\n';
        huge_hdr[sizeof(huge_hdr) - 1u] = '\0';
        CHECK(!tilefinch_csp_parse_response_headers(
            &hdr_csp, "https://page.test/", huge_hdr,
            sizeof(huge_hdr) - 1u, false));
        CHECK(!tilefinch_csp_allows_inline_script(&hdr_csp, NULL));

        BrowserSession sec_session;
        CHECK(browser_session_init(&sec_session, &budget, 32u * 1024u));
        TilefinchRequestContext https_ctx =
            overlay_test_context("https://prefix.test/");
        TilefinchRequestContext http_ctx =
            overlay_test_context("http://prefix.test/");
        /* __host- (lowercase) requires explicit Path=/ attribute, even on "/". */
        CHECK(!browser_session_cookie_set_http_context(
            &sec_session, &https_ctx, "__host-tok=bad; Secure"));
        CHECK(browser_session_cookie_set_http_context(
            &sec_session, &https_ctx, "__host-tok=ok; Secure; Path=/"));
        CHECK(!browser_session_cookie_set_http_context(
            &sec_session, &http_ctx, "__secure-tok=bad; Path=/"));
        char cookie_hdr[256];
        CHECK(browser_session_cookie_header_context(
                  &sec_session, &https_ctx, cookie_hdr, sizeof(cookie_hdr))
              && strcmp(cookie_hdr, "__host-tok=ok") == 0);

        /* Vary: User-Agent separates Google UA override from shipping UA. */
        static const unsigned char ua_body[] = "google-ua-payload";
        TilefinchRequestContext g_ctx = {
            .target_url = "https://cdn.test/asset.js",
            .initiator_url = "https://www.google.com/",
            .top_level_url = "https://www.google.com/",
            .method = "GET", .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
            .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
            .destination = TILEFINCH_DESTINATION_SCRIPT
        };
        TilefinchRequestContext other_ctx = {
            .target_url = "https://cdn.test/asset.js",
            .initiator_url = "https://other.test/",
            .top_level_url = "https://other.test/",
            .method = "GET", .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
            .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
            .destination = TILEFINCH_DESTINATION_SCRIPT
        };
        unsigned char *ua_copy = budget_malloc_category(
            &budget, BUDGET_CATEGORY_RESOURCE, sizeof(ua_body) - 1u);
        CHECK(ua_copy != NULL);
        memcpy(ua_copy, ua_body, sizeof(ua_body) - 1u);
        BrowserSharedBody *ua_shared = browser_shared_body_take(
            &budget, ua_copy, sizeof(ua_body) - 1u);
        CHECK(ua_shared != NULL);
        TilefinchResourceGrant ua_grant = {
            .destination = TILEFINCH_DESTINATION_SCRIPT,
            .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
            .credentials = TILEFINCH_CREDENTIALS_INCLUDE
        };
        CHECK(browser_session_cache_put_http_shared_resource(
            &sec_session, "https://cdn.test/asset.js", ua_shared, NULL, NULL,
            "text/javascript", "max-age=600", "User-Agent", 100, &g_ctx,
            &ua_grant));
        browser_shared_body_release(ua_shared);
        const BrowserCacheEntry *matched = NULL;
        CHECK(browser_session_cache_match_resource(
                  &sec_session, "https://cdn.test/asset.js", &g_ctx,
                  200, &matched) == BROWSER_CACHE_FRESH
              && matched != NULL);
        matched = NULL;
        CHECK(browser_session_cache_match_resource(
                  &sec_session, "https://cdn.test/asset.js", &other_ctx,
                  200, &matched) == BROWSER_CACHE_MISS
              && matched == NULL);
        browser_session_destroy(&sec_session);
    }

    browser_session_destroy(&session);
    CHECK(budget.current == 0);
    puts("session-security-tests status=PASS");
    return 0;
}

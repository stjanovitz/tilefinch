#include "tilefinch/budget.h"
#include "tilefinch/content_security_policy.h"
#include "tilefinch/fetch.h"
#include "tilefinch/js_runtime.h"
#include "tilefinch/navigation.h"
#include "tilefinch/platform.h"
#include "tilefinch/script_loader.h"
#include "tilefinch/script_lazy.h"
#include "tilefinch/session.h"
#include "tilefinch/url.h"
#include "tilefinch/user_agent.h"
#include "../src/js_runtime_internal.h"
#include "tilefinch/budget_quickjs.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MIB (1024u * 1024u)

#define REQUIRE(condition) do {                                             \
    if (!(condition)) {                                                     \
        fprintf(stderr, "%s failed at %s:%d: %s\n",                       \
                test_name, __FILE__, __LINE__, #condition);                 \
        ok = false;                                                         \
        goto cleanup;                                                       \
    }                                                                       \
} while (0)

static const char runtime_page[] =
    "<!doctype html><title>Dynamic script task test</title><body>"
    "<script>globalThis.pocSummary='ready';</script></body>";

static const char quota_module_source[] =
    "import {quotaValue} from './quota-shared.js';"
    "import {quotaValue as duplicateValue} from './quota-shared.js';"
    "globalThis.moduleQuotaValue=quotaValue+duplicateValue;";

static const char quota_module_dependency_source[] =
    "export const quotaValue=7;";

static const char append_quota_module[] =
    "globalThis.moduleQuotaValue=0;"
    "const quotaModule=document.createElement('script');"
    "quotaModule.type='module';quotaModule.src='/quota-root.js';"
    "quotaModule.addEventListener('load',()=>{globalThis.pocSummary="
    "'module-quota:load:'+globalThis.moduleQuotaValue;});"
    "quotaModule.addEventListener('error',()=>{globalThis.pocSummary="
    "'module-quota:error:'+globalThis.moduleQuotaValue;});"
    "document.head.appendChild(quotaModule);"
    "globalThis.pocSummary='module-quota:pending';";

#include "script_replay_fixture.h"

static bool start_runtime_page_with_heap_and_timeout(
    NavigationSession *navigation, Budget *budget,
    BrowserSession *browser, const char *url, size_t heap_bytes,
    unsigned timeout_ms)
{
    if (!navigation_init(navigation, budget, 4)) return false;
    navigation_attach_browser_session(navigation, browser);
    navigation_enable_scripts(navigation, heap_bytes, timeout_ms);
    navigation_enable_document_scripts(
        navigation, 8, 64u * 1024u, 32u * 1024u,
        (long) timeout_ms);
    uint64_t generation = navigation_begin(navigation);
    return navigation_commit_html(
        navigation, generation, url, runtime_page, sizeof(runtime_page) - 1u,
        480, NULL, NULL, true);
}

static bool start_runtime_page_with_timeout(
    NavigationSession *navigation, Budget *budget,
    BrowserSession *browser, const char *url, unsigned timeout_ms)
{
    return start_runtime_page_with_heap_and_timeout(
        navigation, budget, browser, url, 8u * MIB, timeout_ms);
}

static bool start_runtime_page(NavigationSession *navigation, Budget *budget,
                               BrowserSession *browser, const char *url)
{
    return start_runtime_page_with_timeout(
        navigation, budget, browser, url, 1000);
}

/* Starts a page whose realm takes the heavy-page policy as an embedder
   configures it: `heavy_default`, or `heavy_resolver`'s per-site answer
   when one is given. */
static bool start_custom_runtime_page_heavy(
    NavigationSession *navigation, Budget *budget, BrowserSession *browser,
    const char *url, const char *html, size_t heap_bytes,
    size_t maximum_scripts, size_t maximum_total_bytes,
    size_t maximum_file_bytes, ScriptHeavyPolicy heavy_default,
    ScriptHeavyPolicyResolver heavy_resolver, void *heavy_opaque)
{
    if (!navigation_init(navigation, budget, 4)) return false;
    navigation->heavy_script_policy = heavy_default;
    navigation->heavy_policy_resolver = heavy_resolver;
    navigation->heavy_policy_opaque = heavy_opaque;
    navigation_attach_browser_session(navigation, browser);
    navigation_enable_scripts(navigation, heap_bytes, 1000);
    navigation_enable_document_scripts(
        navigation, maximum_scripts, maximum_total_bytes,
        maximum_file_bytes, 1000);
    /* Callers choose these totals to exercise the quota itself. */
    navigation_set_fixed_script_memory_limits(navigation, true);
    uint64_t generation = navigation_begin(navigation);
    return navigation_commit_html(
        navigation, generation, url, html, strlen(html), 480,
        NULL, NULL, true);
}

static bool start_custom_runtime_page(
    NavigationSession *navigation, Budget *budget, BrowserSession *browser,
    const char *url, const char *html, size_t maximum_scripts,
    size_t maximum_total_bytes, size_t maximum_file_bytes)
{
    return start_custom_runtime_page_heavy(
        navigation, budget, browser, url, html, 8u * MIB, maximum_scripts,
        maximum_total_bytes, maximum_file_bytes, SCRIPT_HEAVY_POLICY_RUN,
        NULL, NULL);
}

static bool evaluate(NavigationSession *navigation, const char *source,
                     const char *name)
{
    return navigation->page.runtime != NULL
        && script_runtime_evaluate_diagnostic(
               navigation->page.runtime, source, name,
               &navigation->page.script_result);
}

static bool advance_until(NavigationSession *navigation, const char *summary,
                          size_t maximum_advances, size_t *advances)
{
    for (size_t step = 0; step <= maximum_advances; step++) {
        if (strcmp(navigation->page.script_result.summary, summary) == 0) {
            if (advances != NULL) *advances = step;
            return true;
        }
        if (step == maximum_advances
            || !navigation_advance_runtime(navigation, 1, 1)) {
            fprintf(stderr,
                    "advance exhausted: expected=\"%s\" actual=\"%s\" "
                    "error=\"%s\" pending=%zu failures=%zu status=%ld "
                    "url=\"%s\" type=\"%s\"\n",
                    summary, navigation->page.script_result.summary,
                    navigation->page.script_result.error,
                    navigation->page.script_result.pending_tasks,
                    navigation->page.script_result.network_failures,
                    navigation->page.script_result.last_network_status,
                    navigation->page.script_result.last_network_url,
                    navigation->page.script_result.last_network_content_type);
            return false;
        }
    }
    return false;
}

static bool put_script_for_document(BrowserSession *browser, const char *url,
                       const char *source, const char *initiator_url)
{
    char origin[TILEFINCH_ORIGIN_SERIALIZED_LIMIT];
    char document_url[TILEFINCH_ORIGIN_SERIALIZED_LIMIT + 2u];
    size_t source_length = source == NULL ? 0 : strlen(source);
    if (browser == NULL || source_length == 0
        || !tilefinch_url_origin(url, origin, sizeof(origin))) return false;
    int written = initiator_url == NULL
        ? snprintf(document_url, sizeof(document_url), "%s/", origin)
        : snprintf(document_url, sizeof(document_url), "%s", initiator_url);
    if (written <= 0 || (size_t) written >= sizeof(document_url)) return false;
    unsigned char *copy = budget_malloc(
        browser->budget, source_length + 1u);
    if (copy == NULL) return false;
    memcpy(copy, source, source_length);
    copy[source_length] = 0;
    BrowserSharedBody *body = browser_shared_body_take(
        browser->budget, copy, source_length);
    if (body == NULL) {
        budget_free(browser->budget, copy);
        return false;
    }
    TilefinchRequestContext context = {
        .target_url = url, .initiator_url = document_url,
        .top_level_url = document_url, .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_SCRIPT
    };
    TilefinchResourceGrant grant = {
        .destination = TILEFINCH_DESTINATION_SCRIPT,
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .final_same_origin = tilefinch_url_same_origin(document_url, url)
    };
    bool stored = browser_session_cache_put_http_shared_classic_script(
        browser, url, body, NULL, NULL, "text/javascript",
        "immutable", NULL, 0, &context, &grant);
    browser_shared_body_release(body);
    return stored;
}

static bool put_script(BrowserSession *browser, const char *url,
                       const char *source)
{
    return put_script_for_document(browser, url, source, NULL);
}

static bool put_module_policy(BrowserSession *browser, const char *url,
                              const char *source,
                              const char *response_referrer_policy)
{
    char origin[TILEFINCH_ORIGIN_SERIALIZED_LIMIT];
    if (!tilefinch_url_origin(url, origin, sizeof(origin))) return false;
    BrowserModuleCacheProvenance provenance = {
        .effective_url = url,
        .initiator_origin = origin,
        .top_level_url = url,
        .response_referrer_policy = response_referrer_policy,
        .credentials = TILEFINCH_CREDENTIALS_SAME_ORIGIN,
        .cors_validated = true,
        .javascript_mime_validated = true,
        .referrer_policy_header_present =
            response_referrer_policy != NULL
    };
    return browser_session_cache_put_http_module(
        browser, url, (const unsigned char *) source, strlen(source),
        NULL, NULL, "text/javascript", "immutable", NULL, 0,
        &provenance);
}

static bool put_module(BrowserSession *browser, const char *url,
                       const char *source)
{
    return put_module_policy(browser, url, source, NULL);
}

static char *make_padded_script_source(const char *prefix, size_t length)
{
    size_t prefix_length = prefix == NULL ? 0 : strlen(prefix);
    if (prefix == NULL || prefix_length + 4u > length
        || length == SIZE_MAX) return NULL;
    char *source = malloc(length + 1u);
    if (source == NULL) return NULL;
    memcpy(source, prefix, prefix_length);
    memcpy(source + prefix_length, "/*", 2);
    memset(source + prefix_length + 2u, ' ',
           length - prefix_length - 4u);
    memcpy(source + length - 2u, "*/", 2);
    source[length] = '\0';
    return source;
}

/* Keep runtime/cache fixtures process-local while separating dynamic-script
   ordering, lifecycle, quota, and native-state scenarios. */
#include "suites/dynamic_script_ordering.inc"
#include "suites/dynamic_script_lifecycle.inc"
#include "suites/dynamic_script_quota.inc"
#include "suites/dynamic_script_state.inc"
#include "suites/dynamic_script_contextual_fragment.inc"
#include "suites/dynamic_script_clone.inc"
#include "suites/dynamic_script_refused_relayout.inc"
#include "suites/dynamic_script_runner.inc"

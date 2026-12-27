#include "tilefinch_test_common.h"
#include "bootstrap_resident_probe.h"
#include "../src/psp_network_policy.h"
#include "../src/psp_navigation_watchdog.h"
#include "../src/tilefinch_test_faults.h"
#include "../src/data_url.h"
#include "../src/style_cache_internal.h"
#include "../src/style_internal.h"
#include "tilefinch/work_vector.h"
#include "tilefinch/runtime_services.h"

#include <stdarg.h>
#include <lexbor/core/mraw.h>
#include <lexbor/dom/interfaces/character_data.h>
#include <lexbor/dom/interfaces/document_fragment.h>

static bool test_cache_put_stylesheet(BrowserSession *session,
                                      const char *url,
                                      const unsigned char *data,
                                      size_t length, const char *etag)
{
    if (session == NULL || url == NULL
        || data == NULL || length == 0) return false;
    unsigned char *copy = budget_malloc(session->budget, length);
    if (copy == NULL) return false;
    memcpy(copy, data, length);
    BrowserSharedBody *body = browser_shared_body_take(
        session->budget, copy, length);
    if (body == NULL) {
        budget_free(session->budget, copy);
        return false;
    }
    TilefinchRequestContext context = {
        .target_url = url, .initiator_url = url,
        .top_level_url = url, .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_STYLE
    };
    TilefinchResourceGrant grant = {
        .destination = TILEFINCH_DESTINATION_STYLE,
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .final_same_origin = true,
        .final_same_site = true,
        .cors_validated = true
    };
    bool stored = browser_session_cache_put_http_shared_resource(
            session, url, body, etag, NULL, "text/css", "immutable", NULL,
            0, &context, &grant)
        && browser_session_cache_set_resource_response_provenance(
            session, url, &context, url, "");
    browser_shared_body_release(body);
    return stored;
}

/* The engine's Budget reclaim hook: compiled-script tables give way. */
static size_t test_reclaim_script_bytecode(void *opaque, size_t needed)
{
    return browser_session_script_bytecode_reclaim(opaque, needed);
}

/* Script-pressure tests take the page Budget's room after a navigation has
   created the page realm and before its document scripts run. Navigation
   resolves the realm's heavy-script policy at exactly that point, so the
   resolver is the seam: it holds all but `leave_free` bytes, optionally
   arms a reclaim hook, and answers with the session's own policy. */
typedef struct {
    NavigationSession *navigation;
    BudgetReservation *reservation;
    size_t leave_free;
    BudgetReclaimHook reclaim;
    void *reclaim_opaque;
    bool reserved;
    size_t failures_before;
    size_t decisions_before;
} TestScriptPressureSeam;

static ScriptHeavyPolicy test_script_pressure_at_realm(void *opaque,
                                                       const char *url)
{
    (void) url;
    TestScriptPressureSeam *seam = opaque;
    Budget *budget = seam->navigation->budget;
    size_t remaining = budget_remaining(budget);
    seam->reserved = !seam->reserved && remaining > seam->leave_free
        && budget_reservation_acquire(
            seam->reservation, budget, BUDGET_CATEGORY_RESOURCE,
            remaining - seam->leave_free);
    if (seam->reclaim != NULL)
        budget_set_reclaim_hook(budget, seam->reclaim, seam->reclaim_opaque);
    seam->failures_before = budget->failure_count;
    seam->decisions_before =
        budget->pressure[BUDGET_PRESSURE_JAVASCRIPT].decisions;
    return seam->navigation->heavy_script_policy;
}

/* A page whose one large inline script is a bundled module registry of
   `entries` small factories, followed by a small script and visible
   text. */
#define TEST_REGISTRY_LABEL \
    "registry entry label text that a bundled module carries along with " \
    "its code: a message, a class list, a route or a template fragment"

/* How the registry reaches the page: inline, or the same text as an
   external classic script, an external module script, or a script an
   inline script inserts. The external forms come from the HTTP cache. */
typedef enum {
    TEST_REGISTRY_INLINE = 0,
    TEST_REGISTRY_EXTERNAL,
    TEST_REGISTRY_MODULE,
    TEST_REGISTRY_DYNAMIC
} TestRegistryForm;

#define TEST_REGISTRY_URL "https://registry.test/registry.js"

/* The registry script: "globalThis.registry={...};globalThis.registryRan=
   true". */
static char *test_function_registry_source(size_t entries, size_t *length)
{
    static const char head[] = "globalThis.registry={";
    static const char tail[] = "};globalThis.registryRan=true";
    size_t capacity = sizeof(head) + entries * 256u + sizeof(tail);
    char *source = malloc(capacity);
    if (source == NULL) return NULL;
    size_t at = (size_t) snprintf(source, capacity, "%s", head);
    for (size_t i = 0; i < entries; i++)
        at += (size_t) snprintf(
            source + at, capacity - at,
            "%zu:function(e,t,n){var r=n(%zu),a='%s';"
            "e.exports={id:%zu,label:a,size:r.length+a.length}},",
            i, i / 2u, TEST_REGISTRY_LABEL, i);
    at += (size_t) snprintf(source + at, capacity - at, "%s", tail);
    *length = at;
    return source;
}

static char *test_function_registry_page(size_t entries,
                                         TestRegistryForm form,
                                         size_t *length)
{
    static const char head[] =
        "<!doctype html><body><p id=ready>READY</p>";
    static const char tail[] =
        "<script>globalThis.afterRan=true</script></body>";
    static const char external[] =
        "<script src='" TEST_REGISTRY_URL "'></script>";
    static const char module[] =
        "<script type=module src='" TEST_REGISTRY_URL "'></script>";
    static const char dynamic[] =
        "<script>var s=document.createElement('script');"
        "s.src='" TEST_REGISTRY_URL "';document.head.appendChild(s)"
        "</script>";
    size_t source_length = 0;
    char *source = form == TEST_REGISTRY_INLINE
        ? test_function_registry_source(entries, &source_length) : NULL;
    if (form == TEST_REGISTRY_INLINE && source == NULL) return NULL;
    size_t capacity = sizeof(head) + sizeof(tail) + sizeof(dynamic)
        + source_length + 32u;
    char *html = malloc(capacity);
    if (html == NULL) {
        free(source);
        return NULL;
    }
    size_t at = (size_t) snprintf(html, capacity, "%s", head);
    if (form == TEST_REGISTRY_INLINE)
        at += (size_t) snprintf(html + at, capacity - at,
                                "<script id=registry>%s</script>", source);
    else
        at += (size_t) snprintf(
            html + at, capacity - at, "%s",
            form == TEST_REGISTRY_EXTERNAL ? external
            : form == TEST_REGISTRY_MODULE ? module : dynamic);
    at += (size_t) snprintf(html + at, capacity - at, "%s", tail);
    free(source);
    *length = at;
    return html;
}

typedef struct {
    bool committed;
    bool registry_ran;
    bool after_ran;
    size_t attempted;
    size_t loaded;
    size_t failed;
    size_t skipped_pressure;
    size_t dynamic_failed;
    size_t budget_failures;
    size_t budget_peak;
} TestRegistryOutcome;

static bool test_cache_put_classic_script(
    BrowserSession *session, const char *document_url, const char *script_url,
    const unsigned char *source, size_t source_length);
static bool test_cache_put_module(
    BrowserSession *session, const char *url, const unsigned char *data,
    size_t length, const char *initiator_origin);

/* Commits the registry page in its own 32 MiB Budget (the realistic page
   size) with all but `leave_free` of it held when the realm is created. */
static bool test_commit_registry_page_as(size_t entries, size_t leave_free,
                                         TestRegistryForm form,
                                         TestRegistryOutcome *outcome)
{
    size_t length = 0;
    char *html = test_function_registry_page(entries, form, &length);
    if (html == NULL) return false;
    size_t source_length = 0;
    char *source = form == TEST_REGISTRY_INLINE ? NULL
        : test_function_registry_source(entries, &source_length);
    if (form != TEST_REGISTRY_INLINE && source == NULL) {
        free(html);
        return false;
    }
    static Budget budget;
    static NavigationSession navigation;
    static BrowserSession browser_session;
    budget_init(&budget, 32u * MIB);
    budget_install_lexbor(&budget);
    BudgetReservation reservation = {0};
    memset(outcome, 0, sizeof(*outcome));
    bool session_ready = form == TEST_REGISTRY_INLINE
        || browser_session_init(&browser_session, &budget, 4u * MIB);
    bool ok = session_ready
        && (form == TEST_REGISTRY_INLINE
            || (form == TEST_REGISTRY_MODULE
                ? test_cache_put_module(
                      &browser_session, TEST_REGISTRY_URL,
                      (const unsigned char *) source, source_length,
                      "https://registry.test")
                : test_cache_put_classic_script(
                      &browser_session, "https://registry.test/",
                      TEST_REGISTRY_URL, (const unsigned char *) source,
                      source_length)))
        && navigation_init(&navigation, &budget, 2);
    free(source);
    if (ok) {
        if (form != TEST_REGISTRY_INLINE)
            navigation_attach_browser_session(&navigation, &browser_session);
        navigation_enable_scripts(&navigation, 5u * MIB, 4000);
        navigation_enable_document_scripts(&navigation, 4, 8u * MIB,
                                           4u * MIB, 4000);
        TestScriptPressureSeam seam = {
            .navigation = &navigation,
            .reservation = &reservation,
            .leave_free = leave_free
        };
        navigation.heavy_policy_resolver = test_script_pressure_at_realm;
        navigation.heavy_policy_opaque = &seam;
        uint64_t generation = navigation_begin(&navigation);
        outcome->committed = navigation_commit_html(
            &navigation, generation, "https://registry.test/", html, length,
            480, NULL, NULL, true);
        ScriptRuntime *runtime = navigation.page.runtime;
        ScriptResult probe = {0};
        for (unsigned tick = 0; outcome->committed && runtime != NULL
             && form == TEST_REGISTRY_DYNAMIC && tick < 16u; tick++)
            (void) navigation_advance_runtime(&navigation, 1, 8);
        runtime = navigation.page.runtime;
        outcome->registry_ran = outcome->committed && runtime != NULL
            && script_runtime_evaluate_diagnostic(
                runtime, "globalThis.pocSummary="
                         "globalThis.registryRan?'ran':'missing'",
                "https://registry.test/probe.js", &probe)
            && strcmp(probe.summary, "ran") == 0;
        outcome->after_ran = outcome->committed && runtime != NULL
            && script_runtime_evaluate_diagnostic(
                runtime, "globalThis.pocSummary="
                         "globalThis.afterRan?'ran':'missing'",
                "https://registry.test/probe.js", &probe)
            && strcmp(probe.summary, "ran") == 0;
        outcome->attempted = navigation.script_attempted;
        outcome->loaded = navigation.script_loaded;
        outcome->failed = navigation.script_failed;
        outcome->skipped_pressure = navigation.script_skipped_pressure;
        outcome->dynamic_failed =
            navigation.page.script_result.dynamic_scripts_failed;
        outcome->budget_failures =
            budget.failure_count - seam.failures_before;
        ok = seam.reserved;
        budget_reservation_release(&reservation);
        outcome->budget_peak = budget.peak;
        navigation_destroy(&navigation);
    }
    if (session_ready && form != TEST_REGISTRY_INLINE)
        browser_session_destroy(&browser_session);
    free(html);
    ok = ok && budget.current == 0;
    return ok;
}

static bool test_commit_registry_page(size_t entries, size_t leave_free,
                                      TestRegistryOutcome *outcome)
{
    return test_commit_registry_page_as(entries, leave_free,
                                        TEST_REGISTRY_INLINE, outcome);
}

/* An inline script whose compile cannot fit the heap the realm can really
   reach is refused before it compiles, as pressure (the census names it
   script-memory-pressure): it neither runs nor fails, the Budget never
   fails an allocation for it, and the page and its later scripts carry on.
   Before, its admission counted heap the Budget could not back and the
   compile ran out of memory after spending the time. The same script with
   room to compile is admitted and runs. */
static bool test_inline_script_refused_before_compile(Budget *main_budget)
{
    enum { REGISTRY_ENTRIES = 7000, SMALL_REGISTRY_ENTRIES = 1200 };
    TestRegistryOutcome tight = {0}, roomy = {0}, small = {0};
    bool ok = test_commit_registry_page(REGISTRY_ENTRIES, 6u * MIB, &tight)
        && test_commit_registry_page(REGISTRY_ENTRIES, 20u * MIB, &roomy)
        && test_commit_registry_page(SMALL_REGISTRY_ENTRIES, 6u * MIB,
                                     &small);
    budget_install_lexbor(main_budget);
    bool refused = ok && tight.committed && !tight.registry_ran
        && tight.after_ran && tight.skipped_pressure == 1u
        && tight.failed == 0u && tight.budget_failures == 0u
        && tight.budget_peak + 3u * MIB <= 32u * MIB;
    bool admitted = ok && roomy.committed && roomy.registry_ran
        && roomy.after_ran && roomy.skipped_pressure == 0u
        && roomy.failed == 0u && small.committed && small.registry_ran
        && small.after_ran && small.skipped_pressure == 0u
        && small.failed == 0u;
    if (!refused || !admitted) {
        fprintf(stderr,
                "registry refusal ok=%d tight: committed=%d ran=%d after=%d "
                "attempted=%zu loaded=%zu failed=%zu pressure=%zu "
                "budget-failures=%zu peak=%zu; roomy: committed=%d ran=%d "
                "after=%d attempted=%zu loaded=%zu failed=%zu pressure=%zu; "
                "small: ran=%d after=%d failed=%zu pressure=%zu\n",
                ok, tight.committed, tight.registry_ran, tight.after_ran,
                tight.attempted, tight.loaded, tight.failed,
                tight.skipped_pressure, tight.budget_failures,
                tight.budget_peak, roomy.committed, roomy.registry_ran,
                roomy.after_ran, roomy.attempted, roomy.loaded, roomy.failed,
                roomy.skipped_pressure, small.registry_ran, small.after_ran,
                small.failed, small.skipped_pressure);
    }
    return refused && admitted;
}

/* The same refusal for the registry as an external classic script, an
   external module script and a script an inline script inserts: each is
   refused before it compiles when the compile cannot fit the heap the
   realm can really reach, and the page carries on. Their admission asked
   script_runtime_heap_available, which counts the heap left under the
   realm's limit and the growth the free Budget could back as if they were
   separate memory; at 6.75 MiB free each was admitted, compiled and failed
   at the heap limit (a dynamic script with as little as 5 MiB free). The
   same scripts with room, and a small one, still run. */
static bool test_external_scripts_refused_before_compile(Budget *main_budget)
{
    enum { REGISTRY_ENTRIES = 7000, SMALL_REGISTRY_ENTRIES = 1200 };
    static const char *const names[] = {"inline", "external", "module",
                                        "dynamic"};
    bool all = true;
    for (int form = TEST_REGISTRY_EXTERNAL; form <= TEST_REGISTRY_DYNAMIC;
         form++) {
        TestRegistryOutcome tight = {0}, roomy = {0}, small = {0};
        bool ok = test_commit_registry_page_as(
                      REGISTRY_ENTRIES, 6912u * 1024u,
                      (TestRegistryForm) form, &tight)
            && test_commit_registry_page_as(
                   REGISTRY_ENTRIES, 12u * MIB, (TestRegistryForm) form,
                   &roomy)
            && test_commit_registry_page_as(
                   SMALL_REGISTRY_ENTRIES, 6912u * 1024u,
                   (TestRegistryForm) form, &small);
        /* A document script refused for memory is pressure; a dynamic one
           fails its element (an error event). Either way nothing compiled:
           the Budget never came near the heap limit's reserve. */
        bool refused = ok && tight.committed && !tight.registry_ran
            && tight.after_ran && tight.budget_failures == 0u
            && tight.budget_peak + 3u * MIB <= 32u * MIB
            && (form == TEST_REGISTRY_DYNAMIC
                ? tight.dynamic_failed == 1u && tight.failed == 0u
                : tight.skipped_pressure == 1u && tight.failed == 0u);
        bool admitted = ok && roomy.committed && roomy.registry_ran
            && roomy.after_ran && roomy.skipped_pressure == 0u
            && roomy.failed == 0u && roomy.dynamic_failed == 0u
            && small.committed && small.registry_ran && small.after_ran
            && small.skipped_pressure == 0u && small.failed == 0u
            && small.dynamic_failed == 0u;
        if (!refused || !admitted) {
            fprintf(stderr,
                    "%s registry refusal ok=%d tight: ran=%d after=%d "
                    "failed=%zu pressure=%zu dynamic-failed=%zu "
                    "budget-failures=%zu peak=%zu; roomy: ran=%d failed=%zu "
                    "pressure=%zu dynamic-failed=%zu; small: ran=%d "
                    "failed=%zu pressure=%zu dynamic-failed=%zu\n",
                    names[form], ok, tight.registry_ran, tight.after_ran,
                    tight.failed, tight.skipped_pressure,
                    tight.dynamic_failed, tight.budget_failures,
                    tight.budget_peak, roomy.registry_ran, roomy.failed,
                    roomy.skipped_pressure, roomy.dynamic_failed,
                    small.registry_ran, small.failed, small.skipped_pressure,
                    small.dynamic_failed);
        }
        all = all && refused && admitted;
    }
    budget_install_lexbor(main_budget);
    return all;
}

/* A page whose scripts come from the HTTP cache, committed in its own
   32 MiB Budget (the realistic page size) with `leave_free` of it free
   when the realm is created (TestScriptPressureSeam) and a realm heap of
   `heap_bytes` that grows as the Budget allows, unless `fixed_heap`
   (navigation_set_fixed_script_memory_limits). After the commit the
   runtime advances until the page realm stops or 16 turns pass; then
   `inspect` sees the session before it is destroyed. */
typedef struct {
    const char *url;
    const char *source;
    size_t length;
    bool stylesheet;    /* a cached stylesheet response, not a script */
} TestCachedScript;

typedef void (*TestCachedPageInspect)(NavigationSession *navigation,
                                      void *opaque);

static bool test_commit_cached_script_page(
    const char *html, const TestCachedScript *scripts, size_t script_count,
    size_t leave_free, size_t heap_bytes, bool fixed_heap,
    TestCachedPageInspect inspect, void *opaque)
{
    static Budget budget;
    static NavigationSession navigation;
    static BrowserSession browser_session;
    budget_init(&budget, 32u * MIB);
    budget_install_lexbor(&budget);
    BudgetReservation reservation = {0};
    bool session_ready = browser_session_init(&browser_session, &budget,
                                              4u * MIB);
    bool ok = session_ready;
    for (size_t i = 0; ok && i < script_count; i++)
        ok = scripts[i].source != NULL
            && (scripts[i].stylesheet
                ? test_cache_put_stylesheet(
                      &browser_session, scripts[i].url,
                      (const unsigned char *) scripts[i].source,
                      scripts[i].length, NULL)
                : test_cache_put_classic_script(
                      &browser_session, "https://cached.test/",
                      scripts[i].url,
                      (const unsigned char *) scripts[i].source,
                      scripts[i].length));
    ok = ok && navigation_init(&navigation, &budget, 2);
    if (ok) {
        navigation_attach_browser_session(&navigation, &browser_session);
        navigation_enable_scripts(&navigation, heap_bytes, 4000);
        navigation_set_fixed_script_memory_limits(&navigation, fixed_heap);
        navigation_enable_document_scripts(&navigation, 4, 8u * MIB,
                                           4u * MIB, 4000);
        TestScriptPressureSeam seam = {
            .navigation = &navigation,
            .reservation = &reservation,
            .leave_free = leave_free
        };
        navigation.heavy_policy_resolver = test_script_pressure_at_realm;
        navigation.heavy_policy_opaque = &seam;
        uint64_t generation = navigation_begin(&navigation);
        bool committed = navigation_commit_html(
            &navigation, generation, "https://cached.test/", html,
            strlen(html), 480, NULL, NULL, true);
        for (unsigned tick = 0; committed && navigation.page.runtime != NULL
             && tick < 16u; tick++)
            (void) navigation_advance_runtime(&navigation, 1, 8);
        inspect(committed ? &navigation : NULL, opaque);
        ok = seam.reserved;
        budget_reservation_release(&reservation);
        navigation_destroy(&navigation);
    }
    if (session_ready) browser_session_destroy(&browser_session);
    return ok && budget.current == 0;
}

static bool test_page_probe(const NavigationSession *navigation,
                            const char *expression)
{
    char source[256];
    snprintf(source, sizeof(source),
             "globalThis.pocSummary=(%s)?'yes':'no'", expression);
    ScriptResult probe = {0};
    return navigation != NULL && navigation->page.runtime != NULL
        && script_runtime_evaluate_diagnostic(
               navigation->page.runtime, source,
               "https://cached.test/probe.js", &probe)
        && strcmp(probe.summary, "yes") == 0;
}

/* A registry of `entries` small factories as `globalThis.<name>`, then
   `tail`. */
static char *test_registry_script(const char *name, size_t entries,
                                  const char *tail, size_t *length)
{
    size_t capacity = 64u + entries * 256u + strlen(tail);
    char *source = malloc(capacity);
    if (source == NULL) return NULL;
    size_t at = (size_t) snprintf(source, capacity, "globalThis.%s={", name);
    for (size_t i = 0; i < entries; i++)
        at += (size_t) snprintf(
            source + at, capacity - at,
            "%zu:function(e,t,n){var r=n(%zu),a='%s';"
            "e.exports={id:%zu,label:a,size:r.length+a.length}},",
            i, i / 2u, TEST_REGISTRY_LABEL, i);
    at += (size_t) snprintf(source + at, capacity - at, "};%s", tail);
    *length = at;
    return source;
}

typedef struct {
    bool committed;
    bool realm_alive;      /* the page realm runs, not stopped for memory */
    bool memory_stopped;
    bool manager_ran;
    bool bundle_ran;       /* its first run finished */
    bool bundle_error;     /* its element got an error event */
    bool after_ran;
    size_t dynamic_failed;
} TestScriptPairOutcome;

static void test_script_pair_inspect(NavigationSession *navigation,
                                     void *opaque)
{
    TestScriptPairOutcome *outcome = opaque;
    memset(outcome, 0, sizeof(*outcome));
    if (navigation == NULL) return;
    outcome->committed = true;
    outcome->memory_stopped = navigation->page.script_memory_limited;
    outcome->realm_alive = navigation->page.runtime != NULL
        && !outcome->memory_stopped;
    outcome->manager_ran = test_page_probe(navigation,
                                           "globalThis.managerRan===true");
    outcome->bundle_ran = test_page_probe(navigation,
                                          "globalThis.bundleRan===true");
    outcome->bundle_error = test_page_probe(navigation,
                                            "errors.indexOf('bundle')>=0");
    outcome->after_ran = test_page_probe(navigation,
                                         "globalThis.afterRan===true");
    outcome->dynamic_failed =
        navigation->page.script_result.dynamic_scripts_failed;
}

/* Two scripts a page inserts in one turn, as an ad stack loads an auction
   bundle and a manager: a 660 KB bundle whose first run keeps 1.5 MiB,
   and a 33 KB manager that keeps another 1.5 MiB, run in `bundle_first`
   order (async=false). */
#define TEST_PAIR_BUNDLE_URL "https://cached.test/bundle.js"
#define TEST_PAIR_MANAGER_URL "https://cached.test/manager.js"

/* The least free Budget (to 64 KiB) at which a page lets a small script
   it inserts allocate `bytes`: the page's `html` inserts TEST_PROBE_URL,
   which `scripts` must hold as test_probe_script(bytes). A test that puts a
   larger script in the probe's place with this much free knows what the
   realm can obtain at that script's admission from measured use rather
   than a figure tuned to today's allocation sizes. */
#define TEST_PROBE_URL "https://cached.test/probe-alloc.js"

static char *test_probe_script(size_t bytes, size_t *length)
{
    char *source = malloc(128);
    if (source == NULL) return NULL;
    *length = (size_t) snprintf(
        source, 128,
        "try{new ArrayBuffer(%zu);globalThis.probeOk=true}catch(e){}",
        bytes);
    return source;
}

static void test_probe_alloc_inspect(NavigationSession *navigation,
                                     void *opaque)
{
    *(bool *) opaque = navigation != NULL
        && navigation->page.runtime != NULL
        && !navigation->page.script_memory_limited
        && test_page_probe(navigation, "globalThis.probeOk===true");
}

static bool test_free_for_probe(const char *html,
                                const TestCachedScript *scripts,
                                size_t script_count, size_t *free_bytes)
{
    size_t low = 1u * MIB, high = 16u * MIB;
    bool fits = false;
    if (!test_commit_cached_script_page(html, scripts, script_count, high,
                                        8u * MIB, false,
                                        test_probe_alloc_inspect, &fits)
        || !fits) return false;
    while (high - low > 64u * 1024u) {
        size_t middle = low + (high - low) / 2u;
        fits = false;
        if (!test_commit_cached_script_page(html, scripts, script_count,
                                            middle, 8u * MIB, false,
                                            test_probe_alloc_inspect, &fits))
            return false;
        if (fits) high = middle;
        else low = middle;
    }
    *free_bytes = high;
    return true;
}

/* Between the old reserve beside a heavy script's compile
   (SCRIPT_ADMISSION_EXECUTION_RESERVE_BYTES) and the memory stop rule's
   headroom: what a probe in its place must obtain. */
static size_t test_between_reserve_and_headroom(size_t script_length)
{
    return script_admission_compile_peak(script_length)
        + (SCRIPT_ADMISSION_EXECUTION_RESERVE_BYTES
           + SCRIPT_ADMISSION_MEMORY_STOP_HEADROOM_BYTES) / 2u;
}

static bool test_script_pair_html(char *html, size_t capacity,
                                  const char *first_url,
                                  const char *first_name,
                                  const char *second_url,
                                  const char *second_name)
{
    int length = snprintf(html, capacity,
        "<!doctype html><body><p id=ready>READY</p><script>"
        "globalThis.errors=[];function add(u,n){"
        "var s=document.createElement('script');s.async=false;s.src=u;"
        "s.onerror=function(){errors.push(n)};document.head.appendChild(s)}"
        "add('%s','%s');add('%s','%s')</script>"
        "<script>globalThis.afterRan=true</script></body>",
        first_url, first_name, second_url, second_name);
    return length > 0 && (size_t) length < capacity;
}

/* Commits the pair page with `leave_free`, or when `tight` with the free
   Budget at which a probe in the bundle's place (bundle first) obtains
   test_between_reserve_and_headroom of the bundle: the same for both
   orders. */
static bool test_commit_script_pair(bool bundle_first, bool tight,
                                    size_t leave_free,
                                    TestScriptPairOutcome *outcome)
{
    static const char bundle_tail[] =
        "globalThis.bundleHeld=[];for(let i=0;i<24;i++)"
        "bundleHeld.push(new ArrayBuffer(65536));globalThis.bundleRan=true";
    static const char manager_tail[] =
        "globalThis.managerHeld=new ArrayBuffer(1536*1024);"
        "managerHeld[0]=1;globalThis.managerRan=true";
    char html[1024];
    TestCachedScript scripts[3] = {
        { .url = TEST_PAIR_BUNDLE_URL }, { .url = TEST_PAIR_MANAGER_URL },
        { .url = TEST_PROBE_URL }
    };
    char *bundle = test_registry_script("bundle", 3000u, bundle_tail,
                                        &scripts[0].length);
    char *manager = test_registry_script("manager", 150u, manager_tail,
                                         &scripts[1].length);
    char *probe = bundle == NULL ? NULL : test_probe_script(
        test_between_reserve_and_headroom(scripts[0].length),
        &scripts[2].length);
    scripts[0].source = bundle;
    scripts[1].source = manager;
    scripts[2].source = probe;
    bool ok = bundle != NULL && manager != NULL && probe != NULL;
    if (ok && tight)
        ok = test_script_pair_html(html, sizeof(html), TEST_PROBE_URL,
                                   "probe", TEST_PAIR_MANAGER_URL, "manager")
            && test_free_for_probe(html, scripts, 3u, &leave_free);
    ok = ok && test_script_pair_html(
                   html, sizeof(html),
                   bundle_first ? TEST_PAIR_BUNDLE_URL : TEST_PAIR_MANAGER_URL,
                   bundle_first ? "bundle" : "manager",
                   bundle_first ? TEST_PAIR_MANAGER_URL : TEST_PAIR_BUNDLE_URL,
                   bundle_first ? "manager" : "bundle")
        && test_commit_cached_script_page(html, scripts, 3u, leave_free,
                                          8u * MIB, false,
                                          test_script_pair_inspect, outcome);
    free(bundle);
    free(manager);
    free(probe);
    return ok;
}

/* The pair in either order, with the Budget free when the realm starts
   placed so the bundle's compile leaves about 1.25 MiB obtainable
   (test_free_for_probe): under
   the memory stop rule's 2 MiB (SCRIPT_ADMISSION_MEMORY_STOP_HEADROOM_
   BYTES), so it is refused before it compiles, as an error event on its
   element; the manager runs and the realm lives. Before, a bundle first
   was admitted (its compile and the 512 KiB execution reserve fit), the
   page Budget refused its first run, the stop rule found well under 2 MiB
   obtainable and stopped the realm, the manager with it; a manager first
   left too little for the bundle's old admission, so the page's fate
   followed the order its scripts arrived in. With 12 MiB free both run
   and the realm lives. */
static bool test_inserted_script_pair_keeps_realm(Budget *main_budget)
{
    bool all = true;
    for (int first = 0; first < 2; first++) {
        bool bundle_first = first == 0;
        TestScriptPairOutcome tight = {0}, roomy = {0};
        bool ok = test_commit_script_pair(bundle_first, true, 0, &tight)
            && test_commit_script_pair(bundle_first, false, 12u * MIB,
                                       &roomy);
        bool kept = ok && tight.committed && tight.realm_alive
            && tight.manager_ran && !tight.bundle_ran && tight.bundle_error
            && tight.after_ran && tight.dynamic_failed == 1u;
        bool both = ok && roomy.committed && roomy.realm_alive
            && roomy.manager_ran && roomy.bundle_ran && !roomy.bundle_error
            && roomy.after_ran && roomy.dynamic_failed == 0u;
        if (!kept || !both)
            fprintf(stderr,
                    "script pair %s ok=%d tight: committed=%d alive=%d "
                    "stopped=%d manager=%d bundle=%d bundle-error=%d "
                    "after=%d dynamic-failed=%zu; roomy: alive=%d "
                    "manager=%d bundle=%d dynamic-failed=%zu\n",
                    bundle_first ? "bundle-first" : "manager-first", ok,
                    tight.committed, tight.realm_alive, tight.memory_stopped,
                    tight.manager_ran, tight.bundle_ran, tight.bundle_error,
                    tight.after_ran, tight.dynamic_failed, roomy.realm_alive,
                    roomy.manager_ran, roomy.bundle_ran,
                    roomy.dynamic_failed);
        all = all && kept && both;
    }
    budget_install_lexbor(main_budget);
    return all;
}

typedef struct {
    bool committed;
    bool realm_alive;
    bool memory_stopped;
    bool kept_ran;
    bool later_ran;
} TestCachedFailureOutcome;

static void test_cached_failure_inspect(NavigationSession *navigation,
                                        void *opaque)
{
    TestCachedFailureOutcome *outcome = opaque;
    memset(outcome, 0, sizeof(*outcome));
    if (navigation == NULL) return;
    outcome->committed = true;
    outcome->memory_stopped = navigation->page.script_memory_limited;
    outcome->realm_alive = navigation->page.runtime != NULL
        && !outcome->memory_stopped;
    outcome->kept_ran = test_page_probe(
        navigation, "globalThis.kept instanceof ArrayBuffer");
    outcome->later_ran = test_page_probe(navigation,
                                         "globalThis.later===1");
}

/* A page whose timer keeps `kept_bytes` and then asks for 64 MiB, which is
   refused; a later timer must still run. The session's HTTP cache holds an
   800 KB stylesheet response the page never asked for. */
static bool test_commit_cached_failure(size_t kept_bytes,
                                       TestCachedFailureOutcome *outcome)
{
    char html[512];
    int html_length = snprintf(html, sizeof(html),
        "<!doctype html><body><p>READY</p><script>globalThis.later=0;"
        "setTimeout(()=>{globalThis.kept=new ArrayBuffer(%zu);"
        "new Uint8Array(kept).fill(1);globalThis.big=new ArrayBuffer(64<<20)"
        "},1);setTimeout(()=>{globalThis.later=1},8)</script></body>",
        kept_bytes);
    enum { STYLESHEET_BYTES = 800u * 1024u };
    char *stylesheet = malloc(STYLESHEET_BYTES);
    if (stylesheet == NULL) return false;
    memset(stylesheet, ' ', STYLESHEET_BYTES);
    memcpy(stylesheet, "p{color:red}", 12u);
    TestCachedScript cached = {
        .url = "https://cached.test/unused.css", .source = stylesheet,
        .length = STYLESHEET_BYTES, .stylesheet = true
    };
    bool ok = html_length > 0 && (size_t) html_length < sizeof(html)
        && test_commit_cached_script_page(
               html, &cached, 1u, 12u * MIB, 8u * MIB, false,
               test_cached_failure_inspect, outcome);
    free(stylesheet);
    return ok;
}

/* The memory stop rule's reclaim reaches the session's cached responses
   before it stops a realm: they are optional, and what the failed task
   leaves (its own body and garbage) is already gone by then. With 12 MiB of
   the Budget free when the realm starts, keeping 6.5 MiB leaves about
   1.6 MB obtainable once the refused request is collected, and about
   2.4 MB once the cache gives the stylesheet's 800 KB back: the realm is
   kept (one low keep) and its later timer runs. Before, the reclaim never
   reached the response cache, measured 1.6 MB and stopped the realm.
   Keeping 7.4 MiB is out of room either way: stopped. */
static bool test_memory_verdict_reclaims_cached_responses(Budget *main_budget)
{
    TestCachedFailureOutcome freed = {0}, full = {0};
    bool ok = test_commit_cached_failure(6656u * 1024u, &freed)
        && test_commit_cached_failure(7552u * 1024u, &full);
    bool kept = ok && freed.committed && freed.realm_alive
        && freed.kept_ran && freed.later_ran;
    bool stopped = ok && full.committed && full.memory_stopped
        && !full.realm_alive;
    if (!kept || !stopped)
        fprintf(stderr,
                "memory verdict cache reclaim ok=%d tight: alive=%d "
                "stopped=%d kept=%d later=%d; full: alive=%d stopped=%d\n",
                ok, freed.realm_alive, freed.memory_stopped, freed.kept_ran,
                freed.later_ran, full.realm_alive, full.memory_stopped);
    budget_install_lexbor(main_budget);
    return kept && stopped;
}

/* A page that keeps `hold_bytes` and inserts one heavy script (a 660 KB
   registry that keeps nothing), its session's HTTP cache also holding a
   `sheet_bytes` stylesheet response the page never asks for. */
#define TEST_UNUSED_SHEET_URL "https://cached.test/unused.css"

typedef struct {
    bool committed;
    bool realm_alive;
    bool bundle_ran;
    bool bundle_error;
    bool sheet_cached;
} TestRefusedBundleOutcome;

static void test_refused_bundle_inspect(NavigationSession *navigation,
                                        void *opaque)
{
    TestRefusedBundleOutcome *outcome = opaque;
    memset(outcome, 0, sizeof(*outcome));
    if (navigation == NULL) return;
    outcome->committed = true;
    outcome->realm_alive = navigation->page.runtime != NULL
        && !navigation->page.script_memory_limited;
    outcome->bundle_ran = test_page_probe(navigation,
                                          "globalThis.bundleRan===true");
    outcome->bundle_error = test_page_probe(navigation,
                                            "errors.indexOf('bundle')>=0");
    for (size_t i = 0; i < BROWSER_CACHE_ENTRIES; i++) {
        const BrowserCacheEntry *entry =
            &navigation->browser_session->cache[i];
        if (entry->data != NULL
            && strcmp(entry->url, TEST_UNUSED_SHEET_URL) == 0)
            outcome->sheet_cached = true;
    }
}

static bool test_bundle_beside_sheet_html(char *html, size_t capacity,
                                          size_t hold_bytes, const char *url,
                                          const char *name)
{
    int length = snprintf(html, capacity,
        "<!doctype html><body><p>READY</p><script>globalThis.errors=[];"
        "globalThis.hold=new ArrayBuffer(%zu);new Uint8Array(hold).fill(1);"
        "var s=document.createElement('script');s.async=false;"
        "s.src='%s';s.onerror=function(){errors.push('%s')};"
        "document.head.appendChild(s)</script></body>",
        hold_bytes, url, name);
    return length > 0 && (size_t) length < capacity;
}

/* `leave_free` of 0 is the free Budget at which a probe in the bundle's
   place obtains test_between_reserve_and_headroom of the bundle. */
static bool test_commit_bundle_beside_sheet(
    size_t leave_free, bool fixed_heap, size_t hold_bytes,
    size_t sheet_bytes, TestRefusedBundleOutcome *outcome)
{
    char html[768];
    TestCachedScript cached[3] = {
        { .url = TEST_PAIR_BUNDLE_URL },
        { .url = TEST_UNUSED_SHEET_URL, .length = sheet_bytes,
          .stylesheet = true },
        { .url = TEST_PROBE_URL }
    };
    char *bundle = test_registry_script("bundle", 3000u,
                                        "globalThis.bundleRan=true",
                                        &cached[0].length);
    char *sheet = malloc(sheet_bytes);
    char *probe = bundle == NULL ? NULL : test_probe_script(
        test_between_reserve_and_headroom(cached[0].length),
        &cached[2].length);
    cached[0].source = bundle;
    cached[1].source = sheet;
    cached[2].source = probe;
    bool ok = bundle != NULL && sheet != NULL && probe != NULL;
    if (ok) {
        memset(sheet, ' ', sheet_bytes);
        memcpy(sheet, "p{color:red}", 12u);
    }
    if (ok && leave_free == 0)
        ok = test_bundle_beside_sheet_html(html, sizeof(html), hold_bytes,
                                           TEST_PROBE_URL, "probe")
            && test_free_for_probe(html, cached, 3u, &leave_free);
    ok = ok && test_bundle_beside_sheet_html(html, sizeof(html), hold_bytes,
                                             TEST_PAIR_BUNDLE_URL, "bundle")
        && test_commit_cached_script_page(
               html, cached, 3u, leave_free, 8u * MIB, fixed_heap,
               test_refused_bundle_inspect, outcome);
    free(bundle);
    free(sheet);
    free(probe);
    return ok;
}

/* A heavy inserted script that is refused gives up cached responses only
   for the page Budget it lacks, and only when they could make it fit:
   - heap at its limit (a fixed 8 MiB heap keeping 3 MiB, the Budget
     roomy): no Budget raises what the realm obtains, so the unused
     stylesheet stays;
   - Budget short by about 0.75 MiB with only a 200 KB response to give:
     evicting it could not admit the script, so it stays;
   - the same with a 2 MB response: it goes, and the script runs.
   Before, the refusal reclaimed its whole compile plus the 2 MiB headroom
   from the cache every time, emptying it for a script refused anyway. */
static bool test_refused_heavy_script_keeps_cache(Budget *main_budget)
{
    TestRefusedBundleOutcome heap_bound = {0}, short_cache = {0},
        enough = {0};
    bool ok = test_commit_bundle_beside_sheet(16u * MIB, true, 3u * MIB,
                                              800u * 1024u, &heap_bound)
        && test_commit_bundle_beside_sheet(0, false, 64u * 1024u,
                                           200u * 1024u, &short_cache)
        && test_commit_bundle_beside_sheet(0, false, 64u * 1024u,
                                           2u * MIB, &enough);
    bool kept_heap = ok && heap_bound.committed && heap_bound.realm_alive
        && !heap_bound.bundle_ran && heap_bound.bundle_error
        && heap_bound.sheet_cached;
    bool kept_short = ok && short_cache.committed && short_cache.realm_alive
        && !short_cache.bundle_ran && short_cache.bundle_error
        && short_cache.sheet_cached;
    bool reclaimed = ok && enough.committed && enough.realm_alive
        && enough.bundle_ran && !enough.bundle_error && !enough.sheet_cached;
    if (!kept_heap || !kept_short || !reclaimed)
        fprintf(stderr,
                "refused heavy script cache ok=%d heap-bound: alive=%d "
                "ran=%d error=%d cached=%d; short: alive=%d ran=%d "
                "error=%d cached=%d; enough: alive=%d ran=%d error=%d "
                "cached=%d\n",
                ok, heap_bound.realm_alive, heap_bound.bundle_ran,
                heap_bound.bundle_error, heap_bound.sheet_cached,
                short_cache.realm_alive, short_cache.bundle_ran,
                short_cache.bundle_error, short_cache.sheet_cached,
                enough.realm_alive, enough.bundle_ran, enough.bundle_error,
                enough.sheet_cached);
    budget_install_lexbor(main_budget);
    return kept_heap && kept_short && reclaimed;
}

/* After the page has run, a fixed 16 MiB heap is padded until it obtains
   about 256 KiB more than a 300 KB inserted script's compile plus the stop
   headroom; then the page leaves 512 KiB of cyclic garbage, less than the
   amortized step of its 13 MB live heap (js_rt_gc_due), and inserts the
   script. */
#define TEST_HEAVY_URL "https://cached.test/heavy.js"

typedef struct {
    size_t script_length;
    bool prepared;
    bool heavy_ran;
    bool heavy_error;
    bool realm_alive;
    size_t margin;
    size_t garbage;
    size_t live;
} TestGarbageHeavyOutcome;

static void test_garbage_heavy_inspect(NavigationSession *navigation,
                                       void *opaque)
{
    TestGarbageHeavyOutcome *outcome = opaque;
    if (navigation == NULL || navigation->page.runtime == NULL) return;
    ScriptRuntime *runtime = navigation->page.runtime;
    size_t needed = script_admission_compile_peak(outcome->script_length)
        + SCRIPT_ADMISSION_MEMORY_STOP_HEADROOM_BYTES;
    char source[512];
    ScriptResult result = {0};
    (void) script_runtime_collect_and_trim(runtime);
    size_t obtainable = script_runtime_heap_obtainable(runtime);
    if (obtainable < needed + 512u * 1024u) return;
    snprintf(source, sizeof(source),
             "globalThis.pad=new ArrayBuffer(%zu);"
             "new Uint8Array(pad).fill(1)",
             obtainable - needed - 256u * 1024u);
    if (!script_runtime_evaluate_diagnostic(
            runtime, source, "https://cached.test/pad.js", &result)) return;
    (void) script_runtime_collect_and_trim(runtime);
    obtainable = script_runtime_heap_obtainable(runtime);
    outcome->live = script_runtime_heap_used(runtime);
    if (obtainable <= needed) return;
    outcome->margin = obtainable - needed;
    /* Short by 256 KiB until the garbage is collected. */
    outcome->garbage = outcome->margin + 256u * 1024u;
    size_t chunks = (outcome->garbage + 65535u) / 65536u;
    if (outcome->margin > 1u * MIB
        || chunks * 65536u + 128u * 1024u >= outcome->live / 16u) return;
    snprintf(source, sizeof(source),
             "for(let i=0;i<%zu;i++){const o={b:new ArrayBuffer(65536)};"
             "o.o=o}var s=document.createElement('script');s.async=false;"
             "s.src='%s';s.onerror=function(){errors.push('heavy')};"
             "document.head.appendChild(s)",
             chunks, TEST_HEAVY_URL);
    if (!script_runtime_evaluate_diagnostic(
            runtime, source, "https://cached.test/insert.js", &result))
        return;
    outcome->prepared = true;
    for (unsigned tick = 0; navigation->page.runtime != NULL && tick < 16u;
         tick++)
        (void) navigation_advance_runtime(navigation, 1, 8);
    outcome->realm_alive = navigation->page.runtime != NULL
        && !navigation->page.script_memory_limited;
    outcome->heavy_ran = test_page_probe(navigation,
                                         "globalThis.heavyRan===true");
    outcome->heavy_error = test_page_probe(navigation,
                                           "errors.indexOf('heavy')>=0");
}

/* A heavy inserted script that fits only once the heap is collected is
   collected for and runs: the collection before a refusal is not paced.
   Before, with the garbage under the amortized step, the script was
   refused with the garbage still counted, so whether it ran followed when
   the heap was last collected. */
static bool test_heavy_script_collects_before_refusal(Budget *main_budget)
{
    static const char html[] =
        "<!doctype html><body><p>READY</p>"
        "<script>globalThis.errors=[]</script></body>";
    TestGarbageHeavyOutcome outcome = {0};
    TestCachedScript cached = { .url = TEST_HEAVY_URL };
    char *heavy = test_registry_script("heavy", 1400u,
                                       "globalThis.heavyRan=true",
                                       &cached.length);
    cached.source = heavy;
    outcome.script_length = cached.length;
    bool ok = heavy != NULL && cached.length >= SCRIPT_HEAVY_UNIT_BYTES
        && test_commit_cached_script_page(
               html, &cached, 1u, 24u * MIB, 16u * MIB, true,
               test_garbage_heavy_inspect, &outcome);
    free(heavy);
    bool ran = ok && outcome.prepared && outcome.realm_alive
        && outcome.heavy_ran && !outcome.heavy_error;
    if (!ran)
        fprintf(stderr,
                "heavy script after garbage ok=%d prepared=%d alive=%d "
                "ran=%d error=%d margin=%zu garbage=%zu live=%zu\n",
                ok, outcome.prepared, outcome.realm_alive, outcome.heavy_ran,
                outcome.heavy_error, outcome.margin, outcome.garbage,
                outcome.live);
    budget_install_lexbor(main_budget);
    return ran;
}

static bool test_cache_put_classic_script(
    BrowserSession *session, const char *document_url, const char *script_url,
    const unsigned char *source, size_t source_length)
{
    if (session == NULL || document_url == NULL || script_url == NULL
        || source == NULL || source_length == 0) return false;
    unsigned char *copy = budget_malloc(session->budget, source_length + 1u);
    if (copy == NULL) return false;
    memcpy(copy, source, source_length);
    copy[source_length] = 0;
    BrowserSharedBody *body = browser_shared_body_take(
        session->budget, copy, source_length);
    if (body == NULL) {
        budget_free(session->budget, copy);
        return false;
    }
    TilefinchRequestContext context = {
        .target_url = script_url, .initiator_url = document_url,
        .top_level_url = document_url, .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_SCRIPT
    };
    TilefinchResourceGrant grant = {
        .destination = TILEFINCH_DESTINATION_SCRIPT,
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .final_same_origin = true
    };
    bool stored = browser_session_cache_put_http_shared_classic_script(
        session, script_url, body, NULL, NULL, "text/javascript",
        "immutable", NULL, 0, &context, &grant);
    browser_shared_body_release(body);
    return stored;
}

static bool deterministic_entropy_probe(
    PocDocument *document, Budget *budget, const ViewportContext *viewport,
    uint64_t seed, const char *url, ScriptDocumentScope scope,
    char *summary, size_t summary_size)
{
    static const char source[] =
        "(()=>{const failures=[],invalid=[new Float32Array(1),"
        "new DataView(new ArrayBuffer(8)),new Uint8Array(65537)];"
        "for(const value of invalid)try{crypto.getRandomValues(value);"
        "failures.push('none')}catch(error){failures.push(error.name)}"
        "const unit=9007199254740992,first=Math.random()*unit,"
        "bytes=new Uint8Array(13),same=crypto.getRandomValues(bytes)===bytes;"
        "const uuid=crypto.randomUUID(),tail=new Uint8Array(1);"
        "crypto.getRandomValues(tail);const last=Math.random()*unit,"
        "hex=array=>Array.from(array,value=>value.toString(16)"
        ".padStart(2,'0')).join('');globalThis.pocSummary="
        "same&&failures.join(',')==='TypeMismatchError,TypeMismatchError,QuotaExceededError'"
        "?first.toString(16)+'|'+hex(bytes)+'|'+uuid+'|'"
        "+hex(tail)+'|'+last.toString(16):'CRYPTO-VALIDATION-FAILED:'"
        "+failures.join(',')})()";
    ScriptRuntimeOptions options = {
        .viewport = *viewport,
        .defer_document_scripts = true,
        .document_scope = scope
    };
    ScriptResult result;
    script_runtime_configure_deterministic_replay(true, seed);
    ScriptRuntime *runtime = script_runtime_create_configured(
        document, budget, 4u * MIB, 1000, url, &options, &result);
    bool ok = runtime != NULL
        && script_runtime_evaluate_diagnostic(
            runtime, source, "<deterministic-entropy-vector>", &result)
        && result.success && result.summary[0] != '\0';
    if (ok && summary != NULL && summary_size != 0) {
        snprintf(summary, summary_size, "%s", result.summary);
    }
    script_runtime_destroy(runtime);
    return ok;
}

typedef struct {
    char *data;
    size_t length;
} TestSerialization;

static bool test_cache_put_module(
    BrowserSession *session, const char *url, const unsigned char *data,
    size_t length, const char *initiator_origin)
{
    BrowserModuleCacheProvenance provenance = {
        .effective_url = url,
        .initiator_origin = initiator_origin,
        .top_level_url = initiator_origin,
        .credentials = TILEFINCH_CREDENTIALS_SAME_ORIGIN,
        .cors_validated = true,
        .javascript_mime_validated = true
    };
    return browser_session_cache_put_http_module(
        session, url, data, length, NULL, NULL, "text/javascript",
        "immutable", NULL, 0, &provenance);
}

static void test_store_le32(unsigned char *destination, uint32_t value)
{
    destination[0] = (unsigned char) value;
    destination[1] = (unsigned char) (value >> 8);
    destination[2] = (unsigned char) (value >> 16);
    destination[3] = (unsigned char) (value >> 24);
}


static lxb_status_t test_serialize_receive(const lxb_char_t *data,
                                           size_t length, void *opaque)
{
    TestSerialization *serialized = opaque;
    if (length > SIZE_MAX - serialized->length - 1) return LXB_STATUS_ERROR;
    char *expanded = realloc(serialized->data,
                             serialized->length + length + 1);
    if (expanded == NULL) return LXB_STATUS_ERROR_MEMORY_ALLOCATION;
    serialized->data = expanded;
    memcpy(serialized->data + serialized->length, data, length);
    serialized->length += length;
    serialized->data[serialized->length] = '\0';
    return LXB_STATUS_OK;
}

static bool test_document_equivalent(PocDocument *left,
                                     PocDocument *right)
{
    TestSerialization left_html = {0}, right_html = {0};
    const char *left_body = document_body_text(left);
    const char *right_body = document_body_text(right);
    bool ok = left->node_count == right->node_count
        && left->element_count == right->element_count
        && left->text_bytes == right->text_bytes
        && left->glyph_script_mask == right->glyph_script_mask
        && left->glyph_census.offer_mask == right->glyph_census.offer_mask
        && memcmp(left->glyph_census.samples, right->glyph_census.samples,
                  sizeof(left->glyph_census.samples)) == 0
        && left->bidi_text_present == right->bidi_text_present
        && left->bidi_markup_present == right->bidi_markup_present
        && strcmp(left->title, right->title) == 0
        && left_body != NULL && right_body != NULL
        && strcmp(left_body, right_body) == 0
        && lxb_html_serialize_tree_cb(lxb_dom_interface_node(left->html),
                                      test_serialize_receive, &left_html)
               == LXB_STATUS_OK
        && lxb_html_serialize_tree_cb(lxb_dom_interface_node(right->html),
                                      test_serialize_receive, &right_html)
               == LXB_STATUS_OK
        && left_html.length == right_html.length
        && memcmp(left_html.data, right_html.data, left_html.length) == 0;
    free(left_html.data);
    free(right_html.data);
    return ok;
}

typedef struct {
    size_t calls;
} ParserCooperateProbe;

static bool test_parser_cancel_cooperate(void *context, const char *phase,
                                         size_t completed_work_units)
{
    ParserCooperateProbe *probe = context;
    if (strcmp(phase, "document-parse") != 0
        || completed_work_units == 0) return true;
    probe->calls++;
    return false;
}

static bool test_large_parser_feed_is_cooperative(Budget *budget)
{
    enum { LARGE_FEED_BYTES = 24 * 1024 };
    char *html = malloc(LARGE_FEED_BYTES);
    if (html == NULL) return false;
    memset(html, 'x', LARGE_FEED_BYTES);
    memcpy(html, "<!doctype html><body>", 21);
    DocumentParser parser = {0};
    ParserCooperateProbe probe = {0};
    TilefinchPlatformServices services = {
        .context = &probe,
        .cooperate = test_parser_cancel_cooperate
    };
    bool began = document_parser_begin(&parser, budget);
    tilefinch_platform_set_services(&services);
    bool fed = began && document_parser_feed(
        &parser, html, LARGE_FEED_BYTES);
    tilefinch_platform_set_services(NULL);
    bool ok = began && !fed && probe.calls == 1
        && parser.failed && parser.bytes_fed == 8u * 1024u;
    document_parser_abort(&parser);
    free(html);
    return ok;
}

static bool test_incremental_parser_boundaries(Budget *budget)
{
    static const char *fixtures[] = {
        "<!doctype html><!--x--><title>T &amp; &#x1f642;</title>"
        "<body><p data-x='a&amp;b' disabled>caf\xc3\xa9 \xe2\x98\x83</p>",
        "<style>.x:before{content:'<>&'}</style><body><script>"
        "if (1 < 2) globalThis.x='</not-script>';/* &amp; */</script>tail",
        "<title>R &amp; D</title><body><textarea>a&amp;b<z>\r\nq</textarea>"
        "<p title=unquoted>x<!--broken",
        "<table>text<tr><td>A<td>B</table><template><div data-v='1'>"
        "inside</template><select><option>one<option>two</select>",
        "<!DOCTYPE html PUBLIC \"x\"><body><b><i>misnested</b> tail</i>"
        "<svg viewBox='0 0 1 1'><foreignObject><p>x</p></foreignObject></svg>"
    };
    for (size_t fixture = 0;
         fixture < sizeof(fixtures) / sizeof(fixtures[0]); fixture++) {
        const char *html = fixtures[fixture];
        size_t length = strlen(html);
        PocDocument baseline = {0};
        if (!document_parse(&baseline, budget, html, length, length)) {
            return false;
        }
        for (size_t split = 1; split < length; split++) {
            DocumentParser parser;
            PocDocument candidate = {0};
            bool ok = document_parser_begin(&parser, budget)
                && document_parser_feed(&parser, html, split)
                && document_parser_feed(&parser, html + split,
                                        length - split)
                && document_parser_finish(&parser, &candidate)
                && test_document_equivalent(&baseline, &candidate);
            document_parser_abort(&parser);
            document_destroy(&candidate);
            if (!ok) {
                fprintf(stderr,
                        "incremental parser mismatch fixture=%zu split=%zu\n",
                        fixture, split);
                document_destroy(&baseline);
                return false;
            }
        }
        PocDocument bytewise = {0};
        if (!document_parse(&bytewise, budget, html, length, 1)
            || !test_document_equivalent(&baseline, &bytewise)) {
            document_destroy(&bytewise);
            document_destroy(&baseline);
            return false;
        }
        document_destroy(&bytewise);
        document_destroy(&baseline);
    }
    return true;
}

static const DocumentParserInsertion *test_journal_entry_for(
    const PocDocument *document, const lxb_dom_node_t *node)
{
    const DocumentParserInsertionJournal *journal =
        &document->parser_insertions;
    for (size_t i = 0; i < journal->count; i++)
        if (journal->entries[i].node == node) return &journal->entries[i];
    return NULL;
}

static bool test_journal_covers(const PocDocument *document,
                                const lxb_dom_node_t *node)
{
    if (test_journal_entry_for(document, node) != NULL) return true;
    const DocumentParserInsertionJournal *journal =
        &document->parser_insertions;
    /* A root covers everything below its parent from its first child on. */
    for (const lxb_dom_node_t *at = node; at != NULL; at = at->parent)
        for (size_t i = 0; i < journal->root_count; i++) {
            if (at->parent != journal->roots[i].parent) continue;
            for (const lxb_dom_node_t *run = journal->roots[i].first;
                 run != NULL; run = run->next)
                if (run == at) return true;
        }
    return false;
}

/* Every node the tree builder connects is journaled in insertion order with
   its insertion-time siblings, including foster-parented content, without
   changing the tree; past the journal, insertions fold into subtree roots
   that still cover them; discarding a detached subtree forgets it. */
static bool test_parser_insertion_journal(Budget *budget)
{
    static const char html[] =
        "<!doctype html><html><head><title>J</title></head><body>"
        "<p id=first>one</p><table id=grid><tr><td>cell</td></tr>stray"
        "</table><p id=last>two</p></body></html>";
    size_t length = sizeof(html) - 1u;
    PocDocument baseline = {0}, armed = {0};
    DocumentParser parser = {0};
    bool ok = document_parse(&baseline, budget, html, length, length)
        && document_parser_begin(&parser, budget);
    if (ok) document_parser_insertions_arm(&parser.document, true);
    ok = ok && document_parser_feed(&parser, html, 40)
        && document_parser_feed(&parser, html + 40, length - 40)
        && document_parser_end_input(&parser);
    PocDocument *live = &parser.document;
    lxb_dom_node_t *root = ok ? lxb_dom_interface_node(live->html) : NULL;
    lxb_dom_node_t *first = root == NULL ? NULL : find_id(root, "first");
    lxb_dom_node_t *grid = root == NULL ? NULL : find_id(root, "grid");
    lxb_dom_node_t *last = root == NULL ? NULL : find_id(root, "last");
    lxb_dom_node_t *body = ok ? document_body_node(live) : NULL;
    lxb_dom_node_t *stray = grid == NULL ? NULL : grid->prev;
    const DocumentParserInsertion *first_entry =
        first == NULL ? NULL : test_journal_entry_for(live, first);
    const DocumentParserInsertion *last_entry =
        last == NULL ? NULL : test_journal_entry_for(live, last);
    const DocumentParserInsertion *stray_entry =
        stray == NULL ? NULL : test_journal_entry_for(live, stray);
    ok = ok && first_entry != NULL && last_entry != NULL
        && first_entry->parent == body && first_entry->previous == NULL
        && first_entry->next == NULL && last_entry->previous == grid
        && last_entry->next == NULL && first_entry < last_entry
        && stray != NULL && stray->type == LXB_DOM_NODE_TYPE_TEXT
        && stray_entry != NULL && stray_entry->parent == body
        && stray_entry->next == grid
        && stray_entry->previous == first
        && live->parser_insertions.root_count == 0u
        && live->parser_insertions.coalesced == 0u;
    /* Each connected node below the document appears exactly once, in
       document order apart from the foster-parented text. The doctype is
       inserted before any script can exist and is not journaled. */
    size_t nodes = 0;
    const DocumentParserInsertion *previous_entry = NULL;
    lxb_dom_node_t *start = root == NULL ? NULL : root->first_child;
    if (start != NULL && start->type == LXB_DOM_NODE_TYPE_DOCUMENT_TYPE)
        start = start->next;
    for (lxb_dom_node_t *at = start; ok && at != NULL;) {
        const DocumentParserInsertion *entry =
            test_journal_entry_for(live, at);
        ok = entry != NULL && entry->parent == at->parent
            && (previous_entry == NULL || at == stray
                || previous_entry == stray_entry || entry > previous_entry);
        previous_entry = entry;
        nodes++;
        if (at->first_child != NULL) { at = at->first_child; continue; }
        while (at != NULL && at->next == NULL) at = at->parent;
        if (at != NULL) at = at->next;
    }
    ok = ok && nodes == live->parser_insertions.count;
    ok = ok && document_parser_finish(&parser, &armed)
        && test_document_equivalent(&baseline, &armed)
        && armed.parser_insertions.armed
        && armed.parser_insertions.entries == NULL;
    document_parser_abort(&parser);
    document_destroy(&armed);
    document_destroy(&baseline);
    if (!ok) {
        fprintf(stderr, "parser insertion journal order failed\n");
        return false;
    }

    /* Unarmed parsing journals nothing. */
    PocDocument quiet = {0};
    ok = document_parse(&quiet, budget, html, length, length)
        && !quiet.parser_insertions.armed
        && quiet.parser_insertions.entries == NULL
        && quiet.parser_insertions.recorded == 0u;
    document_destroy(&quiet);
    if (!ok) return false;

    /* Overflow: 1,200 <i> plus their text exceed the journal. */
    enum { WIDE_COUNT = 1200 };
    size_t capacity = 64u + WIDE_COUNT * 8u;
    char *wide = malloc(capacity);
    if (wide == NULL) return false;
    size_t used = (size_t) snprintf(
        wide, capacity, "<!doctype html><body><div id=box>");
    for (int i = 0; i < WIDE_COUNT; i++)
        used += (size_t) snprintf(wide + used, capacity - used, "<i>x</i>");
    used += (size_t) snprintf(wide + used, capacity - used,
                              "</div><p id=after></p>");
    DocumentParser wide_parser = {0};
    ok = used < capacity && document_parser_begin(&wide_parser, budget);
    if (ok) document_parser_insertions_arm(&wide_parser.document, true);
    ok = ok && document_parser_feed(&wide_parser, wide, used)
        && document_parser_end_input(&wide_parser);
    free(wide);
    live = &wide_parser.document;
    root = ok ? lxb_dom_interface_node(live->html) : NULL;
    lxb_dom_node_t *box = root == NULL ? NULL : find_id(root, "box");
    lxb_dom_node_t *after = root == NULL ? NULL : find_id(root, "after");
    const DocumentParserInsertionJournal *journal = &live->parser_insertions;
    ok = ok && box != NULL && after != NULL
        && journal->count == DOCUMENT_PARSER_INSERTION_LIMIT
        && journal->root_count >= 1u
        && journal->root_count <= DOCUMENT_PARSER_INSERTION_ROOT_LIMIT
        && journal->coalesced > 0u
        && test_journal_covers(live, after);
    size_t covered = 0;
    for (lxb_dom_node_t *item = box == NULL ? NULL : box->first_child;
         ok && item != NULL; item = item->next) {
        ok = test_journal_covers(live, item)
            && test_journal_covers(live, item->first_child);
        covered++;
    }
    ok = ok && covered == WIDE_COUNT;
    /* A detached subtree is forgotten before it can be destroyed. */
    if (ok) {
        BudgetAllocationOwner previous_owner =
            document_allocation_owner_enter(live);
        lxb_dom_node_remove(box);
        document_parser_insertions_discard_subtree(live, box);
        for (size_t i = 0; ok && i < journal->count; i++) {
            const DocumentParserInsertion *entry = &journal->entries[i];
            for (lxb_dom_node_t *at = entry->node; ok && at != NULL;
                 at = at->parent) ok = at != box;
            for (lxb_dom_node_t *at = entry->parent; ok && at != NULL;
                 at = at->parent) ok = at != box;
            ok = ok && entry->next != box;
        }
        for (size_t i = 0; ok && i < journal->root_count; i++)
            for (lxb_dom_node_t *at = journal->roots[i].first;
                 ok && at != NULL; at = at->parent) ok = at != box;
        ok = ok && document_parser_insertions_pending(live)
            && test_journal_covers(live, after);
        lxb_dom_node_destroy_deep(box);
        document_allocation_owner_leave(live, previous_owner);
        document_parser_insertions_clear(live);
        ok = ok && !document_parser_insertions_pending(live);
    }
    document_parser_abort(&wide_parser);
    if (!ok) fprintf(stderr, "parser insertion journal overflow failed\n");
    return ok;
}

static bool test_parser_scripting_noscript_model(Budget *budget)
{
    static const char html[] =
        "<!doctype html><head><noscript><style id=fallback-style>"
        ".fallback{display:none}</style></noscript></head><body>"
        "<noscript><p id=fallback-body>fallback</p></noscript>"
        "<p id=content>content</p></body>";
    DocumentParser disabled_parser = {0}, enabled_parser = {0};
    PocDocument disabled = {0}, enabled = {0};
    bool ok = document_parser_begin(&disabled_parser, budget)
        && document_parser_set_scripting(&disabled_parser, false)
        && document_parser_feed(&disabled_parser, html, sizeof(html) - 1)
        && !document_parser_set_scripting(&disabled_parser, true)
        && document_parser_finish(&disabled_parser, &disabled)
        && find_id(lxb_dom_interface_node(disabled.html),
                   "fallback-style") != NULL
        && find_id(lxb_dom_interface_node(disabled.html),
                   "fallback-body") != NULL
        && document_parser_begin(&enabled_parser, budget)
        && document_parser_set_scripting(&enabled_parser, true)
        && document_parser_feed(&enabled_parser, html, sizeof(html) - 1)
        && document_parser_finish(&enabled_parser, &enabled)
        && find_id(lxb_dom_interface_node(enabled.html),
                   "fallback-style") == NULL
        && find_id(lxb_dom_interface_node(enabled.html),
                   "fallback-body") == NULL
        && find_id(lxb_dom_interface_node(enabled.html), "content") != NULL;
    document_parser_abort(&disabled_parser);
    document_parser_abort(&enabled_parser);
    document_destroy(&disabled);
    document_destroy(&enabled);
    return ok;
}


static bool test_parser_inert_script_payload_policy(Budget *budget)
{
    static const char html[] =
        "<!doctype html><body>"
        "<script id=author>0123456789abcdef</script>"
        "<script id=semantic type='application/ld+json'>{\"name\":\"PSP\"}</script>"
        "<script id=oversize type='application/ld+json'>0123456789abcdef</script>"
        "<p id=visible>retained text</p></body>";
    DocumentParser parser = {0};
    PocDocument document = {0};
    bool ok = document_parser_begin(&parser, budget)
        && document_parser_set_scripting(&parser, false)
        && document_parser_set_inert_script_policy(
               &parser, true, 14u, 32u)
        && document_parser_feed(&parser, html, sizeof(html) - 1u)
        && document_parser_finish(&parser, &document);
    lxb_dom_node_t *author = ok ? find_id(
        lxb_dom_interface_node(document.html), "author") : NULL;
    lxb_dom_node_t *semantic = ok ? find_id(
        lxb_dom_interface_node(document.html), "semantic") : NULL;
    lxb_dom_node_t *oversize = ok ? find_id(
        lxb_dom_interface_node(document.html), "oversize") : NULL;
    size_t author_length = 0, semantic_length = 0, oversize_length = 0;
    lxb_char_t *author_text = author == NULL ? NULL
        : lxb_dom_node_text_content(author, &author_length);
    lxb_char_t *semantic_text = semantic == NULL ? NULL
        : lxb_dom_node_text_content(semantic, &semantic_length);
    lxb_char_t *oversize_text = oversize == NULL ? NULL
        : lxb_dom_node_text_content(oversize, &oversize_length);
    ok = ok && author != NULL && semantic != NULL && oversize != NULL
        && author_length == 0u && oversize_length == 0u
        && semantic_length == 14u
        && memcmp(semantic_text, "{\"name\":\"PSP\"}", 14u) == 0;
    if (author_text != NULL)
        lxb_dom_document_destroy_text(author->owner_document, author_text);
    if (semantic_text != NULL)
        lxb_dom_document_destroy_text(semantic->owner_document, semantic_text);
    if (oversize_text != NULL)
        lxb_dom_document_destroy_text(oversize->owner_document, oversize_text);
    document_parser_abort(&parser);
    document_destroy(&document);

    static const char executable_html[] =
        "<!doctype html><body><script id=large>0123456789abcdef</script>"
        "<p>server content</p></body>";
    memset(&parser, 0, sizeof(parser));
    memset(&document, 0, sizeof(document));
    ok = ok && document_parser_begin(&parser, budget)
        && document_parser_set_scripting(&parser, true)
        && document_parser_set_inert_script_policy(
               &parser, false, 32u, 8u)
        && document_parser_feed(
               &parser, executable_html, sizeof(executable_html) - 1u);
    lxb_dom_node_t *large = ok ? find_id(
        lxb_dom_interface_node(parser.document.html), "large") : NULL;
    ok = ok && large != NULL
        && document_parser_script_was_truncated(&parser, large)
        && document_parser_finish(&parser, &document);
    size_t large_length = 0u;
    lxb_char_t *large_text = large == NULL ? NULL
        : lxb_dom_node_text_content(large, &large_length);
    ok = ok && large_length == 0u;
    if (large_text != NULL)
        lxb_dom_document_destroy_text(large->owner_document, large_text);
    document_parser_abort(&parser);
    document_destroy(&document);
    return ok;
}

/* Lexbor collects a token that spans input windows (a <style> or <script>
   body) in one temporary buffer sized to the largest such token. That
   buffer, the token pools and the parser itself must not stay resident: the
   buffer is trimmed between windows, a script body that is certain to be
   truncated is dropped while it streams, and the finished document releases
   its streaming parser while innerHTML still works. */
enum {
    PARSER_STORAGE_STYLE_RULES = 40000,
    PARSER_STORAGE_SCRIPT_LINES = 90000,
    PARSER_STORAGE_FEED = 32u * 1024u,
    PARSER_STORAGE_INLINE_LIMIT = 384u * 1024u
};

static size_t test_tokenizer_capacity(const DocumentParser *parser)
{
    const lxb_html_tokenizer_t *tokenizer = parser->tokenizer;
    return tokenizer == NULL || tokenizer->start == NULL ? 0
        : (size_t) (tokenizer->end - tokenizer->start);
}

static char *test_large_token_page(size_t *length, size_t *style_bytes,
                                   size_t *script_offset)
{
    static const char head[] = "<!doctype html><head><style id=sheet>";
    static const char rule[] = ".r{color:red}\n";
    static const char middle[] =
        "</style></head><body><p id=before>before</p><script id=bundle>";
    static const char line[] = "var x = 1;\n";
    static const char tail[] =
        "</script><div id=target>old</div><p id=after>after</p></body>";
    size_t rules = (sizeof(rule) - 1u) * PARSER_STORAGE_STYLE_RULES;
    size_t lines = (sizeof(line) - 1u) * PARSER_STORAGE_SCRIPT_LINES;
    size_t total = sizeof(head) - 1u + rules + sizeof(middle) - 1u + lines
        + sizeof(tail) - 1u;
    char *html = malloc(total);
    if (html == NULL) return NULL;
    char *at = html;
    memcpy(at, head, sizeof(head) - 1u);
    at += sizeof(head) - 1u;
    for (size_t i = 0; i < PARSER_STORAGE_STYLE_RULES; i++) {
        memcpy(at, rule, sizeof(rule) - 1u);
        at += sizeof(rule) - 1u;
    }
    memcpy(at, middle, sizeof(middle) - 1u);
    at += sizeof(middle) - 1u;
    *script_offset = (size_t) (at - html);
    for (size_t i = 0; i < PARSER_STORAGE_SCRIPT_LINES; i++) {
        memcpy(at, line, sizeof(line) - 1u);
        at += sizeof(line) - 1u;
    }
    memcpy(at, tail, sizeof(tail) - 1u);
    *length = total;
    *style_bytes = rules;
    return html;
}

static bool test_parser_releases_large_token_storage(Budget *budget)
{
    size_t length = 0, style_bytes = 0, script_offset = 0;
    char *html = test_large_token_page(&length, &style_bytes,
                                       &script_offset);
    if (html == NULL) return false;
    DocumentParser parser = {0};
    PocDocument document = {0};
    bool ok = document_parser_begin(&parser, budget)
        && document_parser_set_scripting(&parser, true)
        && document_parser_set_inert_script_policy(
               &parser, false, 256u * 1024u, PARSER_STORAGE_INLINE_LIMIT);
    size_t fed = 0;
    size_t after_style_capacity = SIZE_MAX;
    size_t mid_script_capacity = SIZE_MAX;
    size_t script_midpoint = script_offset
        + (length - script_offset) * 3u / 4u;
    while (ok && fed < length) {
        size_t chunk = length - fed < PARSER_STORAGE_FEED
            ? length - fed : PARSER_STORAGE_FEED;
        ok = document_parser_feed(&parser, html + fed, chunk);
        fed += chunk;
        if (after_style_capacity == SIZE_MAX && fed >= script_offset) {
            after_style_capacity = test_tokenizer_capacity(&parser);
        }
        if (mid_script_capacity == SIZE_MAX && fed >= script_midpoint) {
            mid_script_capacity = test_tokenizer_capacity(&parser);
        }
    }
    lxb_dom_node_t *bundle = ok ? find_id(
        lxb_dom_interface_node(parser.document.html), "bundle") : NULL;
    bool truncated = bundle != NULL
        && document_parser_script_was_truncated(&parser, bundle);
    ok = ok && document_parser_finish(&parser, &document);
    size_t dom_bytes = budget->categories[BUDGET_CATEGORY_DOM].current;
    bool parser_released = ok
        && document.html->dom_document.parser == NULL;
    lxb_dom_node_t *root = ok ? lxb_dom_interface_node(document.html) : NULL;
    lxb_dom_node_t *sheet = root == NULL ? NULL : find_id(root, "sheet");
    size_t sheet_bytes = 0;
    if (sheet != NULL && sheet->first_child != NULL) {
        (void) document_text_data(sheet->first_child, &sheet_bytes);
    }
    lxb_dom_node_t *target = root == NULL ? NULL : find_id(root, "target");
    static const char replacement[] = "<b id=fresh>fresh</b>";
    bool inner = target != NULL && document_set_element_inner_html(
        &document, target, replacement, sizeof(replacement) - 1u);
    /* The fragment parser it creates is compact and kept for reuse. */
    size_t fragment_parser_bytes =
        budget->categories[BUDGET_CATEGORY_DOM].current > dom_bytes
        ? budget->categories[BUDGET_CATEGORY_DOM].current - dom_bytes : 0;
    inner = inner && document.html->dom_document.parser != NULL
        && fragment_parser_bytes < 160u * 1024u;
    ok = ok && after_style_capacity <= 64u * 1024u
        && mid_script_capacity <= PARSER_STORAGE_INLINE_LIMIT + 32u * 1024u
        && truncated && sheet_bytes == style_bytes
        && parser_released && dom_bytes < style_bytes + 512u * 1024u
        && inner && find_id(root, "fresh") != NULL
        && find_id(root, "after") != NULL;
    if (!ok) {
        fprintf(stderr,
                "large token storage after-style=%zu mid-script=%zu "
                "truncated=%d sheet=%zu/%zu dom=%zu released=%d inner=%d "
                "fragment-parser=%zu\n",
                after_style_capacity, mid_script_capacity, truncated,
                sheet_bytes, style_bytes, dom_bytes, parser_released, inner,
                fragment_parser_bytes);
    }
    document_parser_abort(&parser);
    document_destroy(&document);

    /* With scripting disabled an executable body is discarded as it
       streams; the same page then parses to an equivalent document whether
       it arrives in one call or in small windows. */
    PocDocument whole = {0}, windowed = {0};
    DocumentParser inert = {0};
    ok = ok && document_parse(&whole, budget, html, length, length)
        && document_parser_begin(&inert, budget)
        && document_parser_set_scripting(&inert, false)
        && document_parser_set_inert_script_policy(
               &inert, true, 256u * 1024u, PARSER_STORAGE_INLINE_LIMIT);
    fed = 0;
    mid_script_capacity = SIZE_MAX;
    while (ok && fed < length) {
        size_t chunk = length - fed < 4096u ? length - fed : 4096u;
        ok = document_parser_feed(&inert, html + fed, chunk);
        fed += chunk;
        if (mid_script_capacity == SIZE_MAX && fed >= script_midpoint) {
            mid_script_capacity = test_tokenizer_capacity(&inert);
        }
    }
    ok = ok && mid_script_capacity <= 64u * 1024u
        && document_parser_finish(&inert, &windowed);
    lxb_dom_node_t *whole_sheet = ok ? find_id(
        lxb_dom_interface_node(whole.html), "sheet") : NULL;
    lxb_dom_node_t *windowed_sheet = ok ? find_id(
        lxb_dom_interface_node(windowed.html), "sheet") : NULL;
    size_t whole_length = 0, windowed_length = 0;
    const char *whole_text = whole_sheet == NULL ? NULL
        : document_text_data(whole_sheet->first_child, &whole_length);
    const char *windowed_text = windowed_sheet == NULL ? NULL
        : document_text_data(windowed_sheet->first_child, &windowed_length);
    ok = ok && whole_text != NULL && windowed_text != NULL
        && whole_length == style_bytes && windowed_length == style_bytes
        && memcmp(whole_text, windowed_text, style_bytes) == 0
        && find_id(lxb_dom_interface_node(windowed.html), "after") != NULL;
    if (!ok) {
        fprintf(stderr, "inert large token mid-script=%zu sheet=%zu/%zu\n",
                mid_script_capacity, windowed_length, whole_length);
    }
    document_parser_abort(&inert);
    document_destroy(&windowed);
    document_destroy(&whole);
    free(html);
    return ok;
}

/* A <script> or <style> body of at least 64 KiB is handed from the
   tokenizer buffer to its text node instead of being copied
   (document_parser_adopt_raw_text). The parsed text is byte for byte what
   Lexbor's copying insertion makes (CR LF folding, NUL replacement and the
   escaped script states included) and NUL-terminated; it can be edited,
   replaced and freed like any text; and the DOM peak drops by about the
   script body. Under an allocation refusal at any point the parse either
   ends with the same document or fails cleanly, with nothing leaked. */
static char *test_raw_text_page(size_t rules, size_t lines, size_t *length)
{
    static const char head[] = "<!doctype html><head><style id=sheet>";
    static const char rule[] = ".r{color:red}\r\n";
    static const char middle[] =
        "</style></head><body><p id=before>before</p><script id=bundle>"
        "var s = '<!-- x';\r\n";
    static const char line[] = "var x = 1;\r\n";
    static const char nul_line[] = "var n = '\0';\n";
    static const char tail[] =
        "--></script><script id=small>var t = 1;</script>"
        "<p id=after>after</p></body>";
    size_t total = sizeof(head) - 1u + rules * (sizeof(rule) - 1u)
        + sizeof(middle) - 1u + lines * (sizeof(line) - 1u)
        + sizeof(nul_line) - 1u + sizeof(tail) - 1u;
    char *html = malloc(total);
    if (html == NULL) return NULL;
    char *at = html;
#define TEST_RAW_TEXT_PUT(text, size) \
    do { memcpy(at, (text), (size)); at += (size); } while (0)
    TEST_RAW_TEXT_PUT(head, sizeof(head) - 1u);
    for (size_t i = 0; i < rules; i++)
        TEST_RAW_TEXT_PUT(rule, sizeof(rule) - 1u);
    TEST_RAW_TEXT_PUT(middle, sizeof(middle) - 1u);
    for (size_t i = 0; i < lines; i++) {
        TEST_RAW_TEXT_PUT(line, sizeof(line) - 1u);
        if (i == lines / 2u)
            TEST_RAW_TEXT_PUT(nul_line, sizeof(nul_line) - 1u);
    }
    TEST_RAW_TEXT_PUT(tail, sizeof(tail) - 1u);
#undef TEST_RAW_TEXT_PUT
    *length = total;
    return html;
}

typedef struct {
    bool parsed;
    size_t dom_peak;
    size_t adoptions;
    char *sheet;
    size_t sheet_length;
    char *bundle;
    size_t bundle_length;
    bool terminated;
    bool edited;
} TestRawTextParse;

static char *test_raw_text_copy(lxb_dom_node_t *element, size_t *length,
                                bool *terminated)
{
    *length = 0;
    if (element == NULL || element->first_child == NULL
        || element->first_child != element->last_child) return NULL;
    const char *text = document_text_data(element->first_child, length);
    if (text == NULL) return NULL;
    if (text[*length] != '\0') *terminated = false;
    char *copy = malloc(*length + 1u);
    if (copy != NULL) memcpy(copy, text, *length + 1u);
    return copy;
}

/* Parses the page in 32 KiB windows into a fresh Budget, with the hand-over
   refused when `refuse` is set, and refuses every allocation after the
   `fail_after`th when it is not SIZE_MAX. Returns false on a leak. */
static bool test_raw_text_parse(Budget *main_budget, const char *html,
                                size_t length, bool refuse,
                                size_t fail_after, TestRawTextParse *out)
{
    memset(out, 0, sizeof(*out));
    out->terminated = true;
    Budget budget;
    budget_init(&budget, 16 * MIB);
    budget_install_lexbor(&budget);
    tilefinch_test_faults()->raw_text_adoptions = 0;
    tilefinch_test_faults()->refuse_raw_text_adoption = refuse;
    if (fail_after != SIZE_MAX) budget_inject_failure_after(&budget, fail_after);
    DocumentParser parser = {0};
    PocDocument document = {0};
    bool ok = document_parser_begin(&parser, &budget)
        && document_parser_set_scripting(&parser, true)
        && document_parser_set_inert_script_policy(
               &parser, false, 256u * 1024u, 4u * 1024u * 1024u);
    for (size_t fed = 0; ok && fed < length;) {
        size_t chunk = length - fed < PARSER_STORAGE_FEED
            ? length - fed : PARSER_STORAGE_FEED;
        ok = document_parser_feed(&parser, html + fed, chunk);
        fed += chunk;
    }
    ok = ok && document_parser_finish(&parser, &document);
    budget_clear_failure_injection(&budget);
    out->parsed = ok;
    out->adoptions = tilefinch_test_faults()->raw_text_adoptions;
    tilefinch_test_faults()->refuse_raw_text_adoption = false;
    out->dom_peak = budget.categories[BUDGET_CATEGORY_DOM].peak;
    lxb_dom_node_t *root = ok ? lxb_dom_interface_node(document.html) : NULL;
    lxb_dom_node_t *sheet = root == NULL ? NULL : find_id(root, "sheet");
    lxb_dom_node_t *bundle = root == NULL ? NULL : find_id(root, "bundle");
    out->sheet = test_raw_text_copy(sheet, &out->sheet_length,
                                    &out->terminated);
    out->bundle = test_raw_text_copy(bundle, &out->bundle_length,
                                     &out->terminated);
    if (ok && sheet != NULL && bundle != NULL) {
        /* Grow the adopted sheet text (Lexbor's replace sets the whole
           data, reallocating it in the arena), then replace the script's
           adopted text and parse more markup into the arena. */
        lxb_dom_character_data_t *data =
            lxb_dom_interface_character_data(sheet->first_child);
        size_t before = data->data.length;
        static const char extra[] = ".z{}";
        static const char script[] = "var replaced = 1;";
        static const char markup[] = "<p id=fresh>fresh text</p>";
        lxb_dom_node_t *after = find_id(root, "after");
        lxb_char_t *grown = malloc(before + sizeof(extra));
        if (grown != NULL) {
            memcpy(grown, data->data.data, before);
            memcpy(grown + before, extra, sizeof(extra));
        }
        out->edited = grown != NULL
            && lxb_dom_character_data_replace(
                   data, grown, before + sizeof(extra) - 1u, 0, 0)
                   == LXB_STATUS_OK
            && data->data.length == before + sizeof(extra) - 1u
            && memcmp(data->data.data, grown, before + sizeof(extra)) == 0
            && document_set_element_inner_html(
                   &document, bundle, script, sizeof(script) - 1u)
            && bundle->first_child != NULL
            && after != NULL
            && document_set_element_inner_html(
                   &document, after, markup, sizeof(markup) - 1u)
            && find_id(root, "fresh") != NULL;
        size_t replaced_length = 0;
        const char *replaced = bundle->first_child == NULL ? NULL
            : document_text_data(bundle->first_child, &replaced_length);
        free(grown);
        out->edited = out->edited && replaced != NULL
            && replaced_length == sizeof(script) - 1u
            && memcmp(replaced, script, sizeof(script)) == 0;
    }
    document_parser_abort(&parser);
    document_destroy(&document);
    budget_install_lexbor(main_budget);
    if (budget.current != 0)
        fprintf(stderr, "raw text parse leaked %zu bytes (refuse=%d "
                "fail-after=%zu)\n", budget.current, refuse, fail_after);
    return budget.current == 0;
}

static void test_raw_text_parse_free(TestRawTextParse *parse)
{
    free(parse->sheet);
    free(parse->bundle);
    memset(parse, 0, sizeof(*parse));
}

static bool test_parser_hands_over_large_raw_text(Budget *main_budget)
{
    size_t length = 0;
    char *html = test_raw_text_page(PARSER_STORAGE_STYLE_RULES,
                                    PARSER_STORAGE_SCRIPT_LINES, &length);
    if (html == NULL) return false;
    TestRawTextParse copied, adopted;
    bool ok = test_raw_text_parse(main_budget, html, length, true, SIZE_MAX,
                                  &copied)
        && test_raw_text_parse(main_budget, html, length, false, SIZE_MAX,
                               &adopted);
    const size_t script_bytes = copied.bundle_length;
    ok = ok && copied.parsed && adopted.parsed
        && copied.adoptions == 0 && adopted.adoptions == 2
        && copied.sheet != NULL && adopted.sheet != NULL
        && copied.bundle != NULL && adopted.bundle != NULL
        && copied.sheet_length == adopted.sheet_length
        && copied.bundle_length == adopted.bundle_length
        && memcmp(copied.sheet, adopted.sheet, copied.sheet_length) == 0
        && memcmp(copied.bundle, adopted.bundle, copied.bundle_length) == 0
        /* CR LF folded, the NUL replaced, the escape kept. */
        && copied.sheet_length
               == (sizeof(".r{color:red}\n") - 1u) * PARSER_STORAGE_STYLE_RULES
        && memchr(copied.bundle, '\r', copied.bundle_length) == NULL
        && memchr(copied.bundle, '\0', copied.bundle_length) == NULL
        && strstr(copied.bundle, "<!-- x") != NULL
        && copied.terminated && adopted.terminated
        && copied.edited && adopted.edited
        && adopted.dom_peak + script_bytes * 3u / 4u < copied.dom_peak;
    if (!ok) {
        fprintf(stderr,
                "raw text hand-over parsed=%d/%d adoptions=%zu/%zu "
                "sheet=%zu/%zu bundle=%zu/%zu terminated=%d/%d "
                "edited=%d/%d dom-peak=%zu/%zu\n",
                copied.parsed, adopted.parsed, copied.adoptions,
                adopted.adoptions, copied.sheet_length,
                adopted.sheet_length, copied.bundle_length,
                adopted.bundle_length, copied.terminated,
                adopted.terminated, copied.edited, adopted.edited,
                copied.dom_peak, adopted.dom_peak);
    }
    test_raw_text_parse_free(&adopted);
    free(html);

    /* Allocation sweep over a page whose two bodies just exceed the
       hand-over size: every refusal point either completes with the
       copying parse's text or fails without a leak. */
    TestRawTextParse small_reference;
    html = ok ? test_raw_text_page(5000, 6500, &length) : NULL;
    ok = html != NULL
        && test_raw_text_parse(main_budget, html, length, true, SIZE_MAX,
                               &small_reference)
        && small_reference.parsed
        && small_reference.sheet_length >= 64u * 1024u
        && small_reference.bundle_length >= 64u * 1024u;
    size_t completed = 0, failed = 0;
    for (size_t countdown = 0; ok; countdown++) {
        TestRawTextParse swept;
        if (!test_raw_text_parse(main_budget, html, length, false, countdown,
                                 &swept)) {
            ok = false;
        } else if (swept.parsed) {
            completed++;
            ok = swept.sheet != NULL && swept.bundle != NULL
                && swept.terminated
                && swept.sheet_length == small_reference.sheet_length
                && swept.bundle_length == small_reference.bundle_length
                && memcmp(swept.sheet, small_reference.sheet,
                          swept.sheet_length) == 0
                && memcmp(swept.bundle, small_reference.bundle,
                          swept.bundle_length) == 0;
            if (!ok)
                fprintf(stderr, "raw text sweep countdown=%zu parsed a "
                        "different document\n", countdown);
            /* Past the parse's last allocation every countdown completes
               with both hand-overs made. */
            bool done = swept.adoptions == 2 && swept.edited;
            test_raw_text_parse_free(&swept);
            if (done) break;
        } else {
            failed++;
        }
        test_raw_text_parse_free(&swept);
        if (countdown > 4096u) ok = false;
    }
    ok = ok && failed != 0 && completed != 0;
    if (!ok)
        fprintf(stderr, "raw text sweep completed=%zu failed=%zu\n",
                completed, failed);
    test_raw_text_parse_free(&small_reference);
    test_raw_text_parse_free(&copied);
    free(html);
    return ok;
}

/* The streaming admission check sees an executable inline script's text as
   it arrives. Once it refuses, the script is truncated like one over the
   inline-script limit: its text is dropped while it streams (the token
   buffer never holds more than about one window past the refusal), it is
   not asked again, and its one collection is offered once. Scripts it
   admits keep their text, and JSON-LD data is never asked. */
typedef struct {
    size_t limit;
    size_t calls;
    size_t largest;
    size_t collect_offers;
    size_t refusals;
    bool asked_typed;
    lxb_dom_node_t *refused;
} TestInlineAdmitProbe;

static bool test_inline_admit_probe(void *opaque, lxb_dom_node_t *script,
                                    size_t bytes, bool *may_collect)
{
    TestInlineAdmitProbe *probe = opaque;
    probe->calls++;
    if (bytes > probe->largest) probe->largest = bytes;
    size_t type_length = 0;
    if (document_attribute(script, "type", &type_length) != NULL)
        probe->asked_typed = true;
    if (bytes <= probe->limit) return true;
    if (*may_collect) {
        probe->collect_offers++;
        *may_collect = false;
    }
    probe->refusals++;
    probe->refused = script;
    return false;
}

static bool test_parser_streaming_inline_admission(Budget *budget)
{
    static const char head[] =
        "<!doctype html><body><script id=small>var y = 2;</script>"
        "<script id=bundle>";
    static const char line[] = "var x = 1;\n";
    static const char tail[] =
        "</script><script id=data type='application/ld+json'>{\"a\":1}"
        "</script><script id=later>var z = 3;</script>"
        "<p id=after>after</p></body>";
    size_t lines = (sizeof(line) - 1u) * PARSER_STORAGE_SCRIPT_LINES;
    size_t length = sizeof(head) - 1u + lines + sizeof(tail) - 1u;
    char *html = malloc(length);
    if (html == NULL) return false;
    char *at = html;
    memcpy(at, head, sizeof(head) - 1u);
    at += sizeof(head) - 1u;
    for (size_t i = 0; i < PARSER_STORAGE_SCRIPT_LINES; i++) {
        memcpy(at, line, sizeof(line) - 1u);
        at += sizeof(line) - 1u;
    }
    memcpy(at, tail, sizeof(tail) - 1u);

    TestInlineAdmitProbe probe = {.limit = 128u * 1024u};
    DocumentParser parser = {0};
    PocDocument document = {0};
    /* The fixed limit is far above the script, so only the check drops it. */
    bool ok = document_parser_begin(&parser, budget)
        && document_parser_set_scripting(&parser, true)
        && document_parser_set_inert_script_policy(
               &parser, false, 256u * 1024u, 4u * 1024u * 1024u);
    document_parser_set_inline_script_admit_callback(
        &parser, test_inline_admit_probe, &probe);
    size_t fed = 0, largest_capacity = 0;
    while (ok && fed < length) {
        size_t chunk = length - fed < PARSER_STORAGE_FEED
            ? length - fed : PARSER_STORAGE_FEED;
        ok = document_parser_feed(&parser, html + fed, chunk);
        fed += chunk;
        size_t capacity = test_tokenizer_capacity(&parser);
        if (capacity > largest_capacity) largest_capacity = capacity;
    }
    lxb_dom_node_t *root = ok
        ? lxb_dom_interface_node(parser.document.html) : NULL;
    lxb_dom_node_t *bundle = root == NULL ? NULL : find_id(root, "bundle");
    lxb_dom_node_t *small = root == NULL ? NULL : find_id(root, "small");
    bool truncated = bundle != NULL
        && document_parser_script_was_truncated(&parser, bundle);
    bool small_kept = small != NULL
        && !document_parser_script_was_truncated(&parser, small);
    ok = ok && document_parser_finish(&parser, &document);
    root = ok ? lxb_dom_interface_node(document.html) : NULL;
    bundle = root == NULL ? NULL : find_id(root, "bundle");
    small = root == NULL ? NULL : find_id(root, "small");
    lxb_dom_node_t *later = root == NULL ? NULL : find_id(root, "later");
    lxb_dom_node_t *data = root == NULL ? NULL : find_id(root, "data");
    size_t bundle_length = SIZE_MAX, small_length = 0, later_length = 0;
    size_t data_length = 0;
    if (bundle != NULL) {
        bundle_length = bundle->first_child == NULL ? 0u : SIZE_MAX;
        if (bundle->first_child != NULL)
            (void) document_text_data(bundle->first_child, &bundle_length);
    }
    if (small != NULL && small->first_child != NULL)
        (void) document_text_data(small->first_child, &small_length);
    if (later != NULL && later->first_child != NULL)
        (void) document_text_data(later->first_child, &later_length);
    if (data != NULL && data->first_child != NULL)
        (void) document_text_data(data->first_child, &data_length);
    ok = ok && truncated && small_kept && bundle_length == 0u
        && small_length == 10u && later_length == 10u && data_length == 7u
        && probe.refusals == 1u && probe.refused != NULL
        && probe.collect_offers == 1u && !probe.asked_typed
        && probe.largest <= probe.limit + 2u * PARSER_STORAGE_FEED
        && largest_capacity <= probe.limit + 3u * PARSER_STORAGE_FEED
        && find_id(root, "after") != NULL;
    if (!ok) {
        fprintf(stderr,
                "streaming admission truncated=%d small=%d bundle=%zu "
                "small=%zu later=%zu data=%zu refusals=%zu collect=%zu "
                "typed=%d largest=%zu capacity=%zu calls=%zu\n",
                truncated, small_kept, bundle_length, small_length,
                later_length, data_length, probe.refusals,
                probe.collect_offers, probe.asked_typed, probe.largest,
                largest_capacity, probe.calls);
    }
    document_parser_abort(&parser);
    document_destroy(&document);
    free(html);
    return ok;
}

static bool test_visible_text_glyph_script_hints(Budget *budget)
{
    static const char html[] =
        "<!doctype html><body><p>Привет Tiếng Việt 日本語 かな 한국어 漢 "
        "مرحبا שלום नमस्ते বাংলা অসমীয়া ৰ ৱ</p>"
        "<script>const hidden='Ґ';</script><style>.x{content:'ộ'}</style>";
    PocDocument document = {0};
    const uint16_t expected = DOCUMENT_GLYPH_SCRIPT_HAN
        | DOCUMENT_GLYPH_SCRIPT_JAPANESE | DOCUMENT_GLYPH_SCRIPT_KOREAN
        | DOCUMENT_GLYPH_SCRIPT_CYRILLIC
        | DOCUMENT_GLYPH_SCRIPT_LATIN_EXTENDED
        | DOCUMENT_GLYPH_SCRIPT_ARABIC | DOCUMENT_GLYPH_SCRIPT_HEBREW
        | DOCUMENT_GLYPH_SCRIPT_DEVANAGARI | DOCUMENT_GLYPH_SCRIPT_BENGALI_ASSAMESE;
    bool ok = document_parse(
            &document, budget, html, sizeof(html) - 1u, 7u)
        && document.glyph_script_mask == expected;
    ok = ok && document.bidi_text_present
         && !document.bidi_markup_present;
    if (!ok) fprintf(stderr, "glyph script mask=%04x expected=%04x\n",
                     document.glyph_script_mask, expected);
    document_destroy(&document);

    /* Standalone half-width voice marks also identify Japanese text; a
       decomposed spelling must not depend on a preceding base character. */
    static const char *const kana[] = {
        "<p>が ガ</p>", "<p>ｶﾞ ﾊﾟ</p>", "<p>ﾞﾟ</p>"
    };
    for (size_t row = 0; row < sizeof(kana) / sizeof(kana[0]); row++) {
        ok = ok && document_parse(&document, budget, kana[row], strlen(kana[row]), 7u)
            && document.glyph_script_mask == DOCUMENT_GLYPH_SCRIPT_JAPANESE;
        document_destroy(&document);
    }

    /* U+0301 asks for the pack of the letter it sits on, and for nothing when
       it sits on nothing. */
    static const struct {
        const char *html;
        uint16_t mask;
    } marks[] = {
        {"<p>Мо\xcc\x81сква и Ки\xcc\x81ев</p>", DOCUMENT_GLYPH_SCRIPT_CYRILLIC},
        {"<p>cafe\xcc\x81</p>", DOCUMENT_GLYPH_SCRIPT_LATIN_EXTENDED},
        {"<p>Ж\xcc\x81 e\xcc\x81</p>",
         DOCUMENT_GLYPH_SCRIPT_CYRILLIC | DOCUMENT_GLYPH_SCRIPT_LATIN_EXTENDED},
        {"<p>1\xcc\x81 \xcc\x81</p>", 0}
    };
    for (size_t row = 0; row < sizeof(marks) / sizeof(marks[0]); row++) {
        ok = ok && document_parse(&document, budget, marks[row].html,
                                  strlen(marks[row].html), 7u)
            && document.glyph_script_mask == marks[row].mask
            && tilefinch_text_glyph_scripts(
                   marks[row].html, strlen(marks[row].html)) == marks[row].mask;
        if (!ok) fprintf(stderr, "mark row %zu mask=%04x\n", row,
                         document.glyph_script_mask);
        document_destroy(&document);
    }

    static const char hidden_only[] =
        "<!doctype html><body><script>Привет Tiếng Việt</script>"
        "<style>.x{content:'日本語'}</style><p>ASCII only</p>";
    ok = ok && document_parse(
                   &document, budget, hidden_only,
                   sizeof(hidden_only) - 1u, 5u)
        && document.glyph_script_mask == 0
        && !document.bidi_text_present
        && !document.bidi_markup_present;
    if (document.glyph_script_mask != 0)
        fprintf(stderr, "hidden glyph script mask=%04x\n",
                document.glyph_script_mask);
    document_destroy(&document);
    return ok;
}

typedef struct {
    lxb_dom_node_t *script;
    bool before_visible;
    bool after_hidden;
    size_t closed_elements;
} TestParserLifecycle;

static bool test_parser_element_closed(void *opaque, PocDocument *document,
                                       lxb_dom_node_t *element)
{
    TestParserLifecycle *lifecycle = opaque;
    lifecycle->closed_elements++;
    size_t name_length = 0;
    const char *name = document_element_name(element, &name_length);
    if (name != NULL && name_length == 6
        && memcmp(name, "script", 6) == 0) {
        lifecycle->script = element;
        lxb_dom_node_t *root = lxb_dom_interface_node(document->html);
        lifecycle->before_visible = find_id(root, "before") != NULL;
        lifecycle->after_hidden = find_id(root, "after") == NULL;
    }
    return true;
}

static bool test_parser_lifecycle_hook(Budget *budget)
{
    static const char html[] =
        "<!doctype html><body><p id=before>before</p><script id=run>"
        "globalThis.order=['run']</script><p id=after>after</p></body>";
    DocumentParser parser;
    TestParserLifecycle lifecycle = {0};
    PocDocument document = {0};
    if (!document_parser_begin(&parser, budget)) return false;
    document_parser_set_element_closed_callback(
        &parser, test_parser_element_closed, &lifecycle);
    for (size_t i = 0; i < sizeof(html) - 1; i++) {
        if (!document_parser_feed(&parser, html + i, 1)) {
            document_parser_abort(&parser);
            return false;
        }
    }
    bool ok = document_parser_finish(&parser, &document)
        && lifecycle.script != NULL && lifecycle.before_visible
        && lifecycle.after_hidden && lifecycle.closed_elements >= 4
        && find_id(lxb_dom_interface_node(document.html), "after") != NULL;
    document_parser_abort(&parser);
    document_destroy(&document);
    return ok;
}

typedef struct {
    Budget *budget;
    ScriptRuntime *runtime;
    ScriptResult result;
    bool mutated;
    bool parser_preserved;
} TestParserInnerHtmlMutation;

static bool test_parser_inner_html_mutation(void *opaque,
                                            PocDocument *document,
                                            lxb_dom_node_t *element)
{
    TestParserInnerHtmlMutation *probe = opaque;
    size_t name_length = 0;
    const char *name = document_element_name(element, &name_length);
    if (name == NULL || name_length != 6
        || memcmp(name, "script", 6) != 0) return true;
    lxb_html_parser_t *parser = document->html->dom_document.parser;
    probe->runtime = script_runtime_create(
        document, probe->budget, 2 * MIB + 64 * 1024, 1000,
        "https://parser-inner-html.test/", &probe->result);
    probe->mutated = probe->runtime != NULL
        && script_runtime_evaluate_diagnostic(
            probe->runtime,
            "document.getElementById('target').innerHTML="
            "'<svg><text id=nested>nested</text></svg>';"
            "globalThis.pocSummary=document.getElementById('nested')"
            "?'nested:ok':'nested:missing'",
            "<parser-inner-html>", &probe->result)
        && strcmp(probe->result.summary, "nested:ok") == 0;
    probe->parser_preserved =
        document->html->dom_document.parser == parser
        && parser != NULL
        && lxb_html_parser_state(parser) == LXB_HTML_PARSER_STATE_PROCESS;
    return probe->mutated && probe->parser_preserved;
}

static bool test_parser_reentrant_inner_html(Budget *budget)
{
    static const char html[] =
        "<!doctype html><body><div id=target>old</div>"
        "<script>replace()</script>"
        "<svg><text id=after>after</text></svg></body>";
    DocumentParser parser;
    PocDocument document = {0};
    TestParserInnerHtmlMutation probe = {.budget = budget};
    if (!document_parser_begin(&parser, budget)) return false;
    document_parser_set_element_closed_callback(
        &parser, test_parser_inner_html_mutation, &probe);
    bool parsed = document_parser_feed(&parser, html, sizeof(html) - 1)
        && document_parser_finish(&parser, &document);
    lxb_dom_node_t *root = parsed
        ? lxb_dom_interface_node(document.html) : NULL;
    bool ok = parsed && probe.mutated && probe.parser_preserved
        && find_id(root, "nested") != NULL
        && find_id(root, "after") != NULL;
    if (!ok) fprintf(stderr, "parser reentrancy parsed=%u mutated=%u preserved=%u runtime=%u error=%s\n",
        parsed, probe.mutated, probe.parser_preserved, probe.runtime != NULL, probe.result.error);
    script_runtime_destroy(probe.runtime);
    document_parser_abort(&parser);
    document_destroy(&document);
    return ok;
}

typedef struct {
    lxb_dom_attr_t *attribute;
    size_t calls;
    bool valid;
    bool fail;
} TestAttributeValueLifetime;

static TestAttributeValueLifetime *test_attribute_value_lifetime;

static lxb_status_t test_attribute_value_change(
    lxb_dom_element_t *element, lxb_dom_attr_id_t name,
    const lxb_char_t *old_value, size_t old_length,
    const lxb_char_t *value, size_t length, lxb_ns_id_t ns)
{
    (void) element;
    (void) name;
    (void) ns;
    TestAttributeValueLifetime *probe = test_attribute_value_lifetime;
    if (probe == NULL) return LXB_STATUS_ERROR;
    probe->calls++;
    if (probe->calls == 1) {
        probe->valid = probe->valid && old_value != NULL && old_length == 8u
            && memcmp(old_value, "original", 8u) == 0
            && length == 5u && memcmp(value, "outer", 5u) == 0;
        lxb_status_t status = lxb_dom_attr_set_value(
            probe->attribute, (const lxb_char_t *) "inner", 5);
        /* A nested replacement must not release the outer old-value snapshot. */
        probe->valid = probe->valid && status == LXB_STATUS_OK
            && memcmp(old_value, "original", 8u) == 0;
    } else if (probe->calls == 2) {
        probe->valid = probe->valid && old_length == 5u
            && memcmp(old_value, "outer", 5u) == 0
            && length == 5u && memcmp(value, "inner", 5u) == 0;
    }
    return probe->fail ? LXB_STATUS_ERROR : LXB_STATUS_OK;
}

typedef struct {
    PocDocument *incumbent;
    ScriptRuntime *runtime;
    ScriptResult result;
    bool mutated;
} TestReentrantParserMutation;

static bool test_reentrant_parser_mutation(void *opaque,
                                           PocDocument *candidate,
                                           lxb_dom_node_t *element)
{
    (void) element;
    TestReentrantParserMutation *probe = opaque;
    if (probe == NULL || probe->mutated) return false;
    static const lxb_char_t incumbent_tag[] = "aside";
    static const lxb_char_t incumbent_text[] = "reentrant incumbent";
    BudgetAllocationOwner previous = document_allocation_owner_enter(
        probe->incumbent);
    lxb_dom_element_t *aside = lxb_dom_document_create_element(
        &probe->incumbent->html->dom_document, incumbent_tag,
        sizeof(incumbent_tag) - 1, NULL);
    lxb_dom_text_t *text = lxb_dom_document_create_text_node(
        &probe->incumbent->html->dom_document, incumbent_text,
        sizeof(incumbent_text) - 1);
    lxb_dom_node_t *body = document_body_node(probe->incumbent);
    bool incumbent_ok = aside != NULL && text != NULL && body != NULL
        && lxb_dom_node_append_child(
               lxb_dom_interface_node(aside),
               lxb_dom_interface_node(text)) == LXB_DOM_EXCEPTION_OK
        && lxb_dom_node_append_child(
               body, lxb_dom_interface_node(aside))
               == LXB_DOM_EXCEPTION_OK;
    document_allocation_owner_leave(probe->incumbent, previous);

    /* The callback resumes in the candidate's owner. This node must be
       reclaimed when returning false aborts the parser transaction. */
    static const lxb_char_t candidate_tag[] = "mark";
    lxb_dom_element_t *candidate_node = lxb_dom_document_create_element(
        &candidate->html->dom_document, candidate_tag,
        sizeof(candidate_tag) - 1, NULL);
    static const char runtime_mutation[] =
        "const reentrant=document.createElement('aside');"
        "reentrant.textContent='runtime reentrant';"
        "document.body.appendChild(reentrant);";
    bool runtime_ok = probe->runtime != NULL
        && script_runtime_evaluate_diagnostic(
            probe->runtime, runtime_mutation, "<reentrant-incumbent>",
            &probe->result);
    probe->mutated = incumbent_ok && candidate_node != NULL
        && document_refresh(probe->incumbent) && runtime_ok;
    return false;
}

static bool test_reentrant_incumbent_owner_isolation(Budget *budget)
{
    static const char incumbent_html[] =
        "<!doctype html><title>Incumbent</title><body>stable";
    static const char candidate_html[] =
        "<!doctype html><body><p>candidate</p><div>abort</div>";
    PocDocument incumbent = {0};
    if (!document_parse(&incumbent, budget, incumbent_html,
                        sizeof(incumbent_html) - 1, 32)) return false;
    TestReentrantParserMutation probe = {.incumbent = &incumbent};
    probe.runtime = script_runtime_create(
        &incumbent, budget, 2 * MIB + 64 * 1024, 1000,
        "https://incumbent.test/", &probe.result);
    DocumentParser parser;
    bool began = document_parser_begin(&parser, budget);
    if (began) {
        document_parser_set_element_closed_callback(
            &parser, test_reentrant_parser_mutation, &probe);
    }
    bool rejected = began && !document_parser_feed(
        &parser, candidate_html, sizeof(candidate_html) - 1);
    document_parser_abort(&parser);
    const char *body_text = document_body_text(&incumbent);
    bool ok = rejected && probe.mutated
        && strcmp(incumbent.title, "Incumbent") == 0
        && body_text != NULL
        && strstr(body_text, "reentrant incumbent") != NULL
        && strstr(body_text, "runtime reentrant") != NULL;
    script_runtime_destroy(probe.runtime);
    document_destroy(&incumbent);
    return ok && budget->current == 0
        && budget->active_allocation_owner == BUDGET_ALLOCATION_OWNER_NONE;
}

typedef struct {
    DocumentParser parser;
    size_t header_callbacks;
    size_t stall_callbacks;
} TestStreamConsumer;

static bool test_stream_headers(void *opaque, const FetchResult *metadata)
{
    TestStreamConsumer *consumer = opaque;
    consumer->header_callbacks++;
    return metadata->status_code == 200
        && strcmp(metadata->content_type, "text/html; charset=utf-8") == 0;
}

static bool test_stream_body(void *opaque, const unsigned char *data,
                             size_t length)
{
    TestStreamConsumer *consumer = opaque;
    return document_parser_feed(&consumer->parser,
                                (const char *) data, length);
}

static bool test_stream_stall(void *opaque)
{
    TestStreamConsumer *consumer = opaque;
    consumer->stall_callbacks++;
    return true;
}

static bool test_replay_stream_schedule(
    Budget *budget, size_t chunk_bytes, uint64_t irregular_seed,
    size_t irregular_max, size_t stall_every, size_t cancel_after,
    size_t truncate_after, PocDocument *document,
    FetchStreamMetrics *metrics, bool expected_success)
{
    char error[256] = {0};
    if (!fetch_trace_replay_begin(
            TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-stream",
            error, sizeof(error))) return false;
    TestStreamConsumer consumer = {0};
    FetchResult result = {.budget = budget};
    bool began = document_parser_begin(&consumer.parser, budget);
    FetchStreamOptions stream = {
        .on_headers = test_stream_headers,
        .on_body = test_stream_body,
        .on_stall = test_stream_stall,
        .opaque = &consumer,
        .chunk_bytes = chunk_bytes,
        .irregular_seed = irregular_seed,
        .irregular_max_chunk_bytes = irregular_max,
        .stall_every_chunks = stall_every,
        .cancel_after_bytes = cancel_after,
        .truncate_after_bytes = truncate_after
    };
    FetchRequest request = {
        .method = "GET", .send_low_client_hints = true,
        .sec_fetch_user = true, .upgrade_insecure_requests = true
    };
    bool fetched = began && fetch_request_stream_cancelable(
        budget, "https://stream.test/document", &request, 4096, 1000,
        NULL, NULL, &stream, metrics, &result);
    bool finished = fetched
        && document_parser_finish(&consumer.parser, document);
    bool ok = expected_success
        ? finished && result.length == 383 && metrics->bytes_received == 383
          && metrics->peak_buffered_bytes <= 65536
          && metrics->headers_delivered && consumer.header_callbacks == 1
          && consumer.stall_callbacks == metrics->replay_stalls
        : !fetched && !finished && result.length == metrics->bytes_received;
    document_parser_abort(&consumer.parser);
    fetch_result_destroy(&result);
    fetch_trace_end();
    return ok;
}

static bool test_streaming_replay(Budget *budget)
{
    static const size_t chunks[] = {1, 7, 64, 1024, 16384};
    PocDocument baseline = {0};
    for (size_t i = 0; i < sizeof(chunks) / sizeof(chunks[0]); i++) {
        PocDocument candidate = {0};
        FetchStreamMetrics metrics;
        if (!test_replay_stream_schedule(
                budget, chunks[i], 0, 0, i == 1 ? 3 : 0, 0, 0,
                &candidate, &metrics, true)
            || (i != 0
                && !test_document_equivalent(&baseline, &candidate))) {
            document_destroy(&candidate);
            document_destroy(&baseline);
            return false;
        }
        if (i == 0) {
            baseline = candidate;
        } else {
            document_destroy(&candidate);
        }
    }
    PocDocument irregular = {0};
    FetchStreamMetrics irregular_metrics;
    bool ok = test_replay_stream_schedule(
        budget, 0, UINT64_C(0x123456789abcdef), 37, 2, 0, 0,
        &irregular, &irregular_metrics, true)
        && test_document_equivalent(&baseline, &irregular)
        && irregular_metrics.chunks_received > 4
        && irregular_metrics.replay_stalls > 0;
    document_destroy(&irregular);
    FetchStreamMetrics cancelled, truncated;
    PocDocument rejected = {0};
    ok = ok && test_replay_stream_schedule(
        budget, 7, 0, 0, 0, 23, 0, &rejected, &cancelled, false)
        && cancelled.cancelled && cancelled.bytes_received == 23;
    document_destroy(&rejected);
    ok = ok && test_replay_stream_schedule(
        budget, 7, 0, 0, 0, 0, 29, &rejected, &truncated, false)
        && truncated.truncated && truncated.bytes_received == 29;
    document_destroy(&rejected);
    document_destroy(&baseline);
    return ok;
}

static bool test_response_keyed_visual_replay(Budget *budget)
{
    size_t baseline = budget->current;
    char error[256] = {0};
    /* Distinct API bodies must be separate routes before occurrence ranking,
       even if the caller issues them in a different order from the capture. */
    bool bodies = fetch_trace_replay_begin_response_keyed(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-response-key-body", error, sizeof(error));
    static const char *queries[] = {"query-b", "query-a", "query-a", "query-b"};
    static const char *answers[] = {"bravo\n", "alpha-one\n", "alpha-two\n", "bravo\n"};
    for (size_t i = 0; bodies && i < 4u; i++) {
        FetchRequest query = {.method = "POST", .body = queries[i], .body_length = 7};
        FetchResult fetched = {.budget = budget};
        bodies = fetch_request_cancelable(budget, "https://visual-body.test/query",
            &query, 4096, 1000, NULL, NULL, &fetched)
            && fetched.data != NULL && strcmp(fetched.data, answers[i]) == 0;
        fetch_result_destroy(&fetched);
    }
    for (unsigned i = 0; bodies && i < 2u; i++) {
        FetchRequest query = {.method = "POST", .body = i ? "query-c" : "query-a", .body_length = 7};
        FetchResult fetched = {.budget = budget};
        bodies = !fetch_request_cancelable(budget, "https://visual-body.test/query",
            &query, 4096, 1000, NULL, NULL, &fetched) && fetched.data == NULL;
        fetch_result_destroy(&fetched);
    }
    FetchTraceReplayStats body_stats = {0};
    bodies = bodies && fetch_trace_replay_stats(&body_stats)
        && body_stats.served_request_count == 4 && body_stats.claimed_record_count == 3
        && body_stats.occurrence_exhausted_count == 1
        && body_stats.unmatched_request_count == 1 && body_stats.invalid_route_request_count == 0;
    fetch_trace_end();
    if (!bodies || budget->current != baseline) {
        fprintf(stderr, "response-keyed request-body routing failed: %s\n", error);
        return false;
    }
    FetchRequest changed_shape = {
        .method = "GET",
        /* fixtures/http-stream retained the historical value true. */
        .send_low_client_hints = false,
        .sec_fetch_user = true,
        .upgrade_insecure_requests = true
    };
    FetchRequest retained_shape = {
        .method = "GET",
        .send_low_client_hints = true
    };
    FetchResult result = {.budget = budget};
    bool strict_ready = fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-stream",
        error, sizeof(error));
    bool strict_rejected = strict_ready
        && !fetch_request_cancelable(
               budget, "https://stream.test/document", &changed_shape,
               4096, 1000, NULL, NULL, &result)
        && strstr(result.error, "does not match") != NULL;
    fetch_result_destroy(&result);
    fetch_trace_end();

    memset(error, 0, sizeof(error));
    bool keyed_ready = fetch_trace_replay_begin_response_keyed(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-stream",
        error, sizeof(error));
    bool repeated = keyed_ready;
    for (size_t attempt = 0; repeated && attempt < 2; attempt++) {
        result = (FetchResult) {.budget = budget};
        repeated = fetch_request_cancelable(
            budget, "https://stream.test/document", &changed_shape,
            4096, 1000, NULL, NULL, &result)
            && result.status_code == 200 && result.length == 383;
        fetch_result_destroy(&result);
    }
    FetchTraceReplayStats stats = {0};
    bool ledger = repeated && fetch_trace_replay_stats(&stats)
        && stats.response_keyed && stats.record_count == 1
        && stats.claimed_record_count == 1
        && stats.request_count == 2 && stats.matched_request_count == 2
        && stats.served_request_count == 2
        && stats.rejected_request_count == 0
        && stats.unmatched_request_count == 0
        && stats.conflicting_request_count == 0
        && stats.invalid_route_request_count == 0
        && stats.request_shape_mismatch_count == 2
        && stats.occurrence_claim_count == 0
        && stats.reusable_claim_count == 2
        && stats.occurrence_exhausted_count == 0
        && fetch_trace_replay_record_was_claimed(0)
        && !fetch_trace_replay_record_was_claimed(1);
    fetch_trace_end();

    memset(error, 0, sizeof(error));
    bool occurrence_ready = fetch_trace_replay_begin_response_keyed(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-response-key-occurrence",
        error, sizeof(error));
    static const char *occurrence_bodies[] = {
        "alpha\n", "alpha\n", "bravo\n"
    };
    static const char *occurrence_headers[] = {"A", "A", "B"};
    static const char *occurrence_servers[] = {
        "fixture-a", "fixture-a", "fixture-b"
    };
    static const char *occurrence_cookies[] = {
        "sequence=xxxxx; Path=/",
        "sequence=xxxxx; Path=/",
        "sequence=xxxxxxx; Path=/"
    };
    static const size_t occurrence_delays[] = {1, 1, 3};
    bool occurrence_order = occurrence_ready;
    for (size_t index = 0;
         occurrence_order
         && index < sizeof(occurrence_bodies) / sizeof(occurrence_bodies[0]);
         index++) {
        char header[32] = {0};
        result = (FetchResult) {.budget = budget};
        occurrence_order = fetch_request_cancelable(
                budget, "https://visual-occurrence.test/resource",
                &changed_shape, 4096, 1000, NULL, NULL, &result)
            && result.status_code == 200
            && strcmp(result.data, occurrence_bodies[index]) == 0
            && strcmp(result.server, occurrence_servers[index]) == 0
            && result.trace_delay_pumps == occurrence_delays[index]
            && fetch_response_header_value(
                   &result, "x-occurrence", header, sizeof(header))
            && strcmp(header, occurrence_headers[index]) == 0
            && result.set_cookie_count == 1
            && strcmp(
                   result.set_cookies[0], occurrence_cookies[index]) == 0;
        fetch_result_destroy(&result);
    }
    result = (FetchResult) {.budget = budget};
    bool exhausted = occurrence_order
        && !fetch_request_cancelable(
               budget, "https://visual-occurrence.test/resource",
               &changed_shape, 4096, 1000, NULL, NULL, &result)
        && strstr(result.error, "occurrence sequence exhausted") != NULL
        && result.data == NULL && result.set_cookie_count == 0;
    fetch_result_destroy(&result);

    result = (FetchResult) {.budget = budget};
    bool selected_failure = exhausted
        && !fetch_request_cancelable(
               budget, "https://visual-occurrence.test/reusable",
               &retained_shape, 4, 1000, NULL, NULL, &result)
        && strstr(result.error, "exceeds request quota") != NULL
        && result.data == NULL && result.set_cookie_count == 0;
    FetchTraceReplayStats selected_failure_stats = {0};
    selected_failure = selected_failure
        && fetch_trace_replay_stats(&selected_failure_stats)
        && selected_failure_stats.request_count == 5
        && selected_failure_stats.matched_request_count == 3
        && selected_failure_stats.served_request_count == 3
        && selected_failure_stats.conflicting_request_count == 1
        && selected_failure_stats.invalid_route_request_count == 1
        && selected_failure_stats.claimed_record_count == 3
        && !fetch_trace_replay_record_was_claimed(5);
    fetch_result_destroy(&result);

    bool reusable = selected_failure;
    for (size_t attempt = 0; reusable && attempt < 2; attempt++) {
        char header[32] = {0};
        result = (FetchResult) {.budget = budget};
        reusable = fetch_request_cancelable(
                budget, "https://visual-occurrence.test/reusable",
                &changed_shape, 4096, 1000, NULL, NULL, &result)
            && result.status_code == 200
            && strcmp(result.data, "single\n") == 0
            && strcmp(result.server, "fixture-singleton") == 0
            && result.trace_delay_pumps == 7
            && fetch_response_header_value(
                   &result, "x-occurrence", header, sizeof(header))
            && strcmp(header, "singleton") == 0
            && result.set_cookie_count == 1
            && strcmp(result.set_cookies[0],
                      "mode=xxxxxxxxx; Path=/") == 0;
        fetch_result_destroy(&result);
    }
    bool retained_failure_rank = reusable;
    for (size_t attempt = 0;
         retained_failure_rank && attempt < 2; attempt++) {
        result = (FetchResult) {.budget = budget};
        retained_failure_rank = !fetch_request_cancelable(
                budget, "https://visual-occurrence.test/captured",
                &changed_shape, 4096, 1000, NULL, NULL, &result)
            && strcmp(result.error, "captured HTTP failure") == 0
            && result.status_code == 503
            && strcmp(result.server, "fixture-captured") == 0
            && result.trace_delay_pumps == 9
            && result.data == NULL && result.set_cookie_count == 0;
        fetch_result_destroy(&result);
    }
    result = (FetchResult) {.budget = budget};
    bool retained_status_zero = retained_failure_rank
        && !fetch_request_cancelable(
               budget, "https://visual-occurrence.test/captured-zero",
               &changed_shape, 4096, 1000, NULL, NULL, &result)
        && strcmp(result.error, "standalone status-zero failure") == 0
        && result.status_code == 0
        && strcmp(result.server, "fixture-zero") == 0
        && result.trace_delay_pumps == 11
        && result.data == NULL && result.set_cookie_count == 0;
    fetch_result_destroy(&result);
    result = (FetchResult) {.budget = budget};
    bool bounded_delay = retained_status_zero
        && !fetch_request_cancelable(
               budget, "https://visual-occurrence.test/delay-bound",
               &changed_shape, 4096, 1000, NULL, NULL, &result)
        && strcmp(result.error, "maximum bounded replay delay") == 0
        && result.trace_delay_pumps == 1000000
        && result.data == NULL && result.set_cookie_count == 0;
    fetch_result_destroy(&result);
    result = (FetchResult) {.budget = budget};
    bool rejected_delay_overflow = bounded_delay
        && !fetch_request_cancelable(
               budget, "https://visual-occurrence.test/delay-overflow",
               &changed_shape, 4096, 1000, NULL, NULL, &result)
        && strstr(result.error, "metadata is corrupt") != NULL
        && result.data == NULL && result.set_cookie_count == 0;
    fetch_result_destroy(&result);
    FetchTraceReplayStats occurrence_stats = {0};
    bool ranked_occurrence = rejected_delay_overflow
        && fetch_trace_replay_stats(&occurrence_stats)
        && occurrence_stats.response_keyed
        && occurrence_stats.record_count == 11
        && occurrence_stats.claimed_record_count == 7
        && occurrence_stats.request_count == 12
        && occurrence_stats.matched_request_count == 9
        && occurrence_stats.served_request_count == 5
        && occurrence_stats.rejected_request_count == 4
        && occurrence_stats.unmatched_request_count == 0
        && occurrence_stats.conflicting_request_count == 1
        && occurrence_stats.invalid_route_request_count == 2
        && occurrence_stats.request_shape_mismatch_count == 9
        && occurrence_stats.occurrence_claim_count == 3
        && occurrence_stats.reusable_claim_count == 6
        && occurrence_stats.occurrence_exhausted_count == 1
        && occurrence_stats.request_count
             == occurrence_stats.matched_request_count
                  + occurrence_stats.unmatched_request_count
                  + occurrence_stats.conflicting_request_count
                  + occurrence_stats.invalid_route_request_count
        && fetch_trace_replay_record_was_claimed(0)
        && fetch_trace_replay_record_was_claimed(1)
        && fetch_trace_replay_record_was_claimed(2)
        && !fetch_trace_replay_record_was_claimed(3)
        && !fetch_trace_replay_record_was_claimed(4)
        && fetch_trace_replay_record_was_claimed(5)
        && fetch_trace_replay_record_was_claimed(6)
        && !fetch_trace_replay_record_was_claimed(7)
        && fetch_trace_replay_record_was_claimed(8)
        && fetch_trace_replay_record_was_claimed(9)
        && !fetch_trace_replay_record_was_claimed(10);
    fetch_trace_end();

    memset(error, 0, sizeof(error));
    bool failure_ready = fetch_trace_replay_begin_response_keyed(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-response-key-failure",
        error, sizeof(error));
    result = (FetchResult) {.budget = budget};
    bool retained_failure = failure_ready
        && !fetch_request_cancelable(
               budget, "https://visual-failure.test/resource", NULL,
               4096, 1000, NULL, NULL, &result)
        && strcmp(result.error, "fixture retained failure") == 0
        && result.status_code == 503
        && strcmp(result.server, "fixture") == 0
        && result.trace_delay_pumps == 3 && result.data == NULL
        && result.set_cookie_count == 0;
    FetchTraceReplayStats failure_stats = {0};
    retained_failure = retained_failure
        && fetch_trace_replay_stats(&failure_stats)
        && failure_stats.response_keyed
        && failure_stats.request_count == 1
        && failure_stats.matched_request_count == 1
        && failure_stats.served_request_count == 0
        && failure_stats.rejected_request_count == 1
        && failure_stats.unmatched_request_count == 0
        && failure_stats.conflicting_request_count == 0
        && failure_stats.invalid_route_request_count == 0
        && failure_stats.claimed_record_count == 1
        && failure_stats.occurrence_claim_count == 0
        && failure_stats.reusable_claim_count == 1
        && failure_stats.occurrence_exhausted_count == 0;
    fetch_result_destroy(&result);
    fetch_trace_end();

    memset(error, 0, sizeof(error));
    bool corp_ready = fetch_trace_replay_begin_response_keyed(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-corp-cross-origin",
        error, sizeof(error));
    result = (FetchResult) {.budget = budget};
    bool cross_origin_corp = corp_ready
        && fetch_request_cancelable(
               budget, "https://corp.test/resource", NULL,
               4096, 1000, NULL, NULL, &result)
        && result.status_code == 200
        && result.length == sizeof("cross-origin replay\n") - 1
        && result.security.corp_state == FETCH_SECURITY_FIELD_VALID
        && result.security.corp == TILEFINCH_CORP_CROSS_ORIGIN;
    fetch_result_destroy(&result);
    fetch_trace_end();
    return strict_rejected && ledger && ranked_occurrence && retained_failure
        && cross_origin_corp && budget->current == baseline;
}

static bool test_streaming_navigation_lifecycle(Budget *budget)
{
    char error[256] = {0};
    if (!fetch_trace_replay_begin(
            TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-stream",
            error, sizeof(error))) return false;
    NavigationSession navigation;
    BrowserSession browser;
    static const unsigned char css[] = "#before{display:grid}";
    static const unsigned char script[] =
        "globalThis.externalBlockingOk=document.getElementById('after')===null"
        "&&document.documentElement!==null&&document.head!==null"
        "&&document.documentElement.tagName==='HTML'"
        "&&document.head.tagName==='HEAD'"
        "&&getComputedStyle(document.getElementById('before')).display==='grid'";
    bool browser_ready = browser_session_init(&browser, budget, 64 * 1024)
        && test_cache_put_stylesheet(
            &browser, "https://stream.test/theme.css", css,
            sizeof(css) - 1, NULL);
    unsigned char *script_copy = browser_ready
        ? budget_malloc(budget, sizeof(script) - 1) : NULL;
    if (script_copy != NULL) memcpy(script_copy, script, sizeof(script) - 1);
    BrowserSharedBody *script_body = script_copy == NULL ? NULL
        : browser_shared_body_take(budget, script_copy, sizeof(script) - 1);
    TilefinchRequestContext script_context = {
        .target_url = "https://stream.test/block.js",
        .initiator_url = "https://stream.test/document",
        .top_level_url = "https://stream.test/document",
        .method = "GET", .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_SCRIPT
    };
    TilefinchResourceGrant script_grant = {
        .destination = TILEFINCH_DESTINATION_SCRIPT,
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .final_same_origin = true
    };
    uint64_t script_cache_now = tilefinch_platform_monotonic_time_ns();
    browser_ready = browser_ready && script_body != NULL
        && browser_session_cache_put_http_shared_classic_script(
            &browser, script_context.target_url, script_body,
            NULL, NULL, "text/javascript", "max-age=60", NULL,
            script_cache_now,
            &script_context, &script_grant);
    browser_shared_body_release(script_body);
    const BrowserCacheEntry *seeded_script = NULL;
    browser_ready = browser_ready
        && browser_session_cache_match_classic_script(
               &browser, script_context.target_url, &script_context,
               script_cache_now + 1,
               &seeded_script) == BROWSER_CACHE_FRESH
        && seeded_script != NULL;
    bool initialized = browser_ready
        && navigation_init(&navigation, budget, 2);
    if (initialized) {
        navigation_attach_browser_session(&navigation, &browser);
        /* The standards bootstrap now crosses the 512 KiB admission reserve
           at this fixture's old 2 MiB ceiling. A measured 3 MiB test ceiling
           admits both blocking scripts and remains below the 4 MiB browser
           default; this does not alter a production profile. */
        navigation_enable_scripts(&navigation, 3 * MIB, 1000);
        navigation_enable_document_scripts(&navigation, 4, 32 * 1024,
                                           16 * 1024, 1000);
        navigation_enable_external_resources(
            &navigation, 2, 32 * 1024, 16 * 1024,
            2, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
    }
    uint64_t generation = initialized ? navigation_begin(&navigation) : 0;
    bool loaded = initialized && navigation_load_url(
        &navigation, generation, "https://stream.test/document", 4096,
        1000, 480, NULL, NULL, true);
    bool ok = loaded && navigation.page.loaded
        && navigation.last_stream.bytes_received == 383
        && navigation.last_stream.peak_buffered_bytes <= 16384
        && navigation.script_parser_blocking == 2
        && navigation.script_loaded == 1
        /* Script 1 queries getComputedStyle (materializing the sheet lazily);
           script 2 does not touch CSSOM/layout (no redundant reuse check);
           commit adopts the sheet cleanly. */
        && navigation.performance.blocking_stylesheet_builds == 1
        && navigation.performance.blocking_stylesheet_reuses == 0
        && navigation.performance.blocking_stylesheet_adoptions == 1
        && navigation.performance.blocking_stylesheet_final_reuses == 1
        && navigation.page.external_stylesheets.loaded == 1
        && navigation.performance.first_dom_us > 0
        /* Final-layout readiness is now observable even when no progressive
           compositor is installed; paint remains absent in that case. */
        && navigation.performance.first_layout_us > 0
        && navigation.performance.first_paint_us == 0
        && navigation.performance.partial_layouts == 0
        && navigation.performance.partial_paints == 0
        && navigation.performance.max_slice_us > 0
        && navigation.performance.max_slice_phase < NAVIGATION_SLICE_COUNT
        && navigation.performance.slices[NAVIGATION_SLICE_NETWORK].slices >= 1
        && navigation.performance.slices[NAVIGATION_SLICE_PARSER].slices >= 1
        && navigation.performance.slices[NAVIGATION_SLICE_STYLE].slices >= 1
        && navigation.performance.slices[NAVIGATION_SLICE_LAYOUT].slices >= 1
        && navigation.performance.slices[NAVIGATION_SLICE_PAINT].slices == 0
        && navigation.page.script_result.dom_content_loaded_dispatched
        && strcmp(navigation.page.script_result.summary,
                  "stream-blocking:ok") == 0;
    ScriptResult final_style_probe = {0};
    ok = ok && script_runtime_evaluate_diagnostic(
            navigation.page.runtime,
            "globalThis.pocSummary=getComputedStyle("
            "document.getElementById('before')).display",
            "<final-stylesheet-ownership>", &final_style_probe)
        && strcmp(final_style_probe.summary, "grid") == 0;
    if (ok) {
        fetch_trace_end();
        ok = fetch_trace_replay_begin(
            TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-stream",
            error, sizeof(error));
        fetch_inject_failure_once(FETCH_INJECT_TLS);
        size_t history_before = navigation.history_count;
        uint64_t failed_generation = navigation_begin(&navigation);
        bool failed_load = navigation_load_url(
            &navigation, failed_generation,
            "https://stream.test/document", 4096, 1000, 480,
            NULL, NULL, true);
        ok = ok && !failed_load
            && strstr(navigation.last_error, "TLS failure") != NULL
            && navigation.page.loaded
            && navigation.history_count == history_before
            && strcmp(navigation.page.document.title,
                      "Stream & split") == 0;
    }
    if (ok) {
        fetch_trace_end();
        ok = fetch_trace_replay_begin(
            TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-stream",
            error, sizeof(error));
        navigation_set_stream_delivery(&navigation, 7, 0, 0, 0, 1, 0);
        size_t history_before = navigation.history_count;
        uint64_t cancelled_generation = navigation_begin(&navigation);
        bool cancelled_load = navigation_load_url(
            &navigation, cancelled_generation,
            "https://stream.test/document", 4096, 1000, 480,
            NULL, NULL, true);
        ok = ok && !cancelled_load && navigation.last_stream.cancelled
            && navigation.last_stream.headers_delivered
            && navigation.last_stream.bytes_received == 1
            && navigation.page.loaded
            && navigation.history_count == history_before
            && strcmp(navigation.page.document.title,
                      "Stream & split") == 0;
    }
    if (ok) {
        fetch_trace_end();
        ok = fetch_trace_replay_begin(
            TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-stream",
            error, sizeof(error));
        navigation_set_stream_delivery(&navigation, 7, 0, 0, 2, 200, 0);
        size_t history_before = navigation.history_count;
        uint64_t cancelled_generation = navigation_begin(&navigation);
        bool cancelled_load = navigation_load_url(
            &navigation, cancelled_generation,
            "https://stream.test/document", 4096, 1000, 480,
            NULL, NULL, true);
        ok = ok && !cancelled_load && navigation.last_stream.cancelled
            && navigation.last_stream.bytes_received == 200
            && navigation.page.loaded
            && navigation.history_count == history_before
            && strcmp(navigation.page.document.title,
                      "Stream & split") == 0
            && strcmp(navigation.page.script_result.summary,
                      "stream-blocking:ok") == 0;
    }
    if (ok) {
        fetch_trace_end();
        ok = fetch_trace_replay_begin(
            TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-stream",
            error, sizeof(error));
        navigation_set_stream_delivery(&navigation, 7, 0, 0, 0, 0, 211);
        size_t history_before = navigation.history_count;
        uint64_t truncated_generation = navigation_begin(&navigation);
        bool truncated_load = navigation_load_url(
            &navigation, truncated_generation,
            "https://stream.test/document", 4096, 1000, 480,
            NULL, NULL, true);
        ok = ok && !truncated_load && navigation.last_stream.truncated
            && navigation.last_stream.bytes_received == 211
            && navigation.page.loaded
            && navigation.history_count == history_before
            && strcmp(navigation.page.document.title,
                      "Stream & split") == 0;
    }
    if (ok) {
        fetch_trace_end();
        ok = fetch_trace_replay_begin(
            TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-stream",
            error, sizeof(error));
        navigation_set_stream_delivery(&navigation, 64, 0, 0, 0, 0, 382);
        size_t history_before = navigation.history_count;
        uint64_t truncated_generation = navigation_begin(&navigation);
        bool truncated_load = navigation_load_url(
            &navigation, truncated_generation,
            "https://stream.test/document", 4096, 1000, 480,
            NULL, NULL, true);
        ok = ok && !truncated_load && navigation.last_stream.truncated
            && navigation.last_stream.bytes_received == 382
            && navigation.page.loaded
            && navigation.history_count == history_before
            && strcmp(navigation.page.document.title,
                      "Stream & split") == 0;
    }
    if (initialized) navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    fetch_trace_end();
    return ok;
}

/* A parser-blocking script changes an input only the stylesheet loader
   reads, after a checkpoint compiled the sheet: it disables a <link>, or
   switches the root's theme selection (the inert data-color-theme registry
   picks which of the theme hrefs applies). The later script and the
   committed page must see the sheet the changed document compiles to. Or a
   load listener replaces a <style> with a copy, and `change` then adds
   another: the copy's rules stay. */
static bool streaming_loader_input_change_rebuilds(
    Budget *budget, const char *url, const char *expected_summary,
    const char *change, const char *expected_final)
{
    char error[256] = {0};
    if (!fetch_trace_replay_begin(
            TILEFINCH_TEST_SOURCE_DIR
                "/fixtures/http-stream-stylesheet-loader-inputs",
            error, sizeof(error))) return false;
    static const unsigned char grid[] = "#probe{display:grid}";
    static const unsigned char flex[] = "#probe{display:flex}";
    NavigationSession navigation;
    BrowserSession browser;
    bool browser_ready = browser_session_init(&browser, budget, 64 * 1024)
        && test_cache_put_stylesheet(
            &browser, "https://loader-inputs.test/grid.css", grid,
            sizeof(grid) - 1, NULL)
        && test_cache_put_stylesheet(
            &browser, "https://loader-inputs.test/flex.css", flex,
            sizeof(flex) - 1, NULL);
    bool initialized = browser_ready
        && navigation_init(&navigation, budget, 2);
    if (initialized) {
        navigation_attach_browser_session(&navigation, &browser);
        navigation_enable_scripts(
            &navigation, 2u * MIB + 192u * 1024u, 1000);
        navigation_enable_document_scripts(
            &navigation, 8, 32u * 1024u, 16u * 1024u, 1000);
        navigation_enable_external_resources(
            &navigation, 2, 32 * 1024, 16 * 1024,
            2, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
    }
    uint64_t generation = initialized ? navigation_begin(&navigation) : 0;
    bool loaded = initialized && navigation_load_url(
        &navigation, generation, url, 4096, 1000, 480, NULL, NULL, true);
    ScriptResult probe = {0};
    if (loaded && change != NULL)
        loaded = script_runtime_evaluate_diagnostic(
                navigation.page.runtime, change, "<loader-input-change>",
                &probe)
            && script_runtime_consume_relayout(navigation.page.runtime)
            && navigation_relayout(&navigation);
    bool probed = loaded && navigation.page.loaded
        && script_runtime_evaluate_diagnostic(
            navigation.page.runtime,
            "globalThis.pocSummary=getComputedStyle("
            "document.getElementById('probe')).display",
            "<loader-input-probe>", &probe);
    bool ok = probed
        && strcmp(navigation.page.script_result.summary,
                  expected_summary) == 0
        && strcmp(probe.summary, expected_final) == 0;
    if (!ok) {
        fprintf(stderr,
                "loader input change %s: loaded=%d page=%d summary=%s "
                "(want %s) final=%s (want %s) builds=%zu reuses=%zu "
                "adoptions=%zu final-reuses=%zu error=%s\n",
                url, loaded ? 1 : 0,
                initialized && navigation.page.loaded ? 1 : 0,
                initialized ? navigation.page.script_result.summary : "",
                expected_summary, probe.summary, expected_final,
                initialized
                    ? navigation.performance.blocking_stylesheet_builds : 0,
                initialized
                    ? navigation.performance.blocking_stylesheet_reuses : 0,
                initialized
                    ? navigation.performance.blocking_stylesheet_adoptions
                    : 0,
                initialized
                    ? navigation.performance.blocking_stylesheet_final_reuses
                    : 0,
                initialized ? navigation.last_error : error);
    }
    if (initialized) navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    fetch_trace_end();
    return ok;
}

static bool test_streaming_loader_input_changes_rebuild(Budget *budget)
{
    bool disabled = streaming_loader_input_change_rebuilds(
        budget, "https://loader-inputs.test/disabled", "grid/block",
        NULL, "block");
    bool theme = streaming_loader_input_change_rebuilds(
        budget, "https://loader-inputs.test/theme", "grid/flex", NULL,
        "flex");
    bool replaced = streaming_loader_input_change_rebuilds(
        budget, "https://loader-inputs.test/replaced", "grid/grid",
        "{const s=document.createElement('style');"
        "s.textContent='#other{color:red}';document.head.append(s)}",
        "grid");
    return disabled && theme && replaced;
}

static bool test_streaming_stylesheet_checkpoint_reuse(Budget *budget)
{
    char error[256] = {0};
    if (!fetch_trace_replay_begin(
            TILEFINCH_TEST_SOURCE_DIR
                "/fixtures/http-stream-style-mutation",
            error, sizeof(error))) return false;
    NavigationSession navigation;
    BrowserSession browser;
    bool browser_ready = browser_session_init(
        &browser, budget, 32u * 1024u);
    bool initialized = browser_ready
        && navigation_init(&navigation, budget, 2);
    if (initialized) {
        navigation_attach_browser_session(&navigation, &browser);
        /* This combined streaming fixture loads the full standards bootstrap
           plus three parser-blocking checkpoints.  Keep a small fixture-only
           reserve so the assertion measures stylesheet checkpoint reuse,
           rather than failing when unrelated bootstrap coverage grows. */
        navigation_enable_scripts(
            &navigation, 2u * MIB + 192u * 1024u, 1000);
        navigation_enable_document_scripts(
            &navigation, 8, 32u * 1024u, 16u * 1024u, 1000);
    }
    uint64_t generation = initialized ? navigation_begin(&navigation) : 0;
    bool loaded = initialized && navigation_load_url(
        &navigation, generation,
        "https://style-stream.test/document", 4096, 1000, 480,
        NULL, NULL, true);
    bool ok = loaded && navigation.page.loaded
        && navigation.script_parser_blocking == 3
        && navigation.performance.blocking_stylesheet_builds == 1
        && navigation.performance.blocking_stylesheet_reuses == 0
        /* The trailing <style> is a pure suffix of the checkpoint's inputs:
           commit appends it to the checkpoint sheet (the probe below proves
           the later rule wins) instead of parsing every sheet again. */
        && navigation.performance.blocking_stylesheet_commit_continuations
             == 1
        && navigation.performance.blocking_stylesheet_adoptions == 1
        && navigation.performance.blocking_stylesheet_final_reuses == 1
        && strcmp(navigation.page.script_result.summary,
                  "style-checkpoint:ok") == 0;
    ScriptResult style_probe = {0};
    ok = ok && script_runtime_evaluate_diagnostic(
            navigation.page.runtime,
            "globalThis.pocSummary=getComputedStyle("
            "document.getElementById('probe')).display",
            "<style-checkpoint-probe>", &style_probe)
        && strcmp(style_probe.summary, "flex") == 0;
    if (!ok) {
        fprintf(stderr,
                "style checkpoint loaded=%d page=%d blocking=%zu "
                "builds=%zu reuses=%zu adoptions=%zu final-reuses=%zu "
                "summary=%s probe=%s probe-error=%s error=%s\n",
                loaded ? 1 : 0, navigation.page.loaded ? 1 : 0,
                navigation.script_parser_blocking,
                navigation.performance.blocking_stylesheet_builds,
                navigation.performance.blocking_stylesheet_reuses,
                navigation.performance.blocking_stylesheet_adoptions,
                navigation.performance.blocking_stylesheet_final_reuses,
                navigation.page.script_result.summary, style_probe.summary,
                style_probe.error,
                navigation.last_error);
    }
    if (initialized) navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    fetch_trace_end();
    return ok;
}

static bool test_streaming_navigation_metadata(Budget *budget)
{
    char error[256] = {0};
    if (!fetch_trace_replay_begin(
            TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-stream-metadata",
            error, sizeof(error))) return false;
    BrowserSession browser;
    NavigationSession navigation;
    static const unsigned char css[] = "#probe{display:grid;color:#123456}";
    bool browser_ready = browser_session_init(&browser, budget, 64 * 1024)
        && test_cache_put_stylesheet(
            &browser, "https://stream-meta.test/assets/theme.css", css,
            sizeof(css) - 1, NULL);
    bool initialized = browser_ready
        && navigation_init(&navigation, budget, 2);
    if (initialized) {
        navigation_attach_browser_session(&navigation, &browser);
        navigation_enable_document_scripts(&navigation, 2, 32 * 1024,
                                           16 * 1024, 1000);
        navigation_enable_external_resources(
            &navigation, 2, 32 * 1024, 16 * 1024,
            1, 16 * 1024, 16 * 1024, 64 * 1024, 1000);
        navigation_set_stream_delivery(&navigation, 7, 0, 0, 0, 0, 0);
    }
    uint64_t generation = initialized ? navigation_begin(&navigation) : 0;
    bool loaded = initialized && navigation_load_url(
        &navigation, generation, "https://stream-meta.test/document", 4096,
        1000, 480, NULL, NULL, true);
    lxb_dom_node_t *probe = loaded ? find_id(
        lxb_dom_interface_node(navigation.page.document.html), "probe") : NULL;
    ComputedStyle probe_style = loaded ? style_for_node(
        &navigation.page.stylesheet, probe, NULL) : (ComputedStyle) {0};
    const BrowserCacheEntry *preloaded = NULL;
    TilefinchRequestContext preload_context = {
        .target_url = "https://stream-meta.test/assets/pre.js",
        .initiator_url = "https://stream-meta.test/document",
        .top_level_url = "https://stream-meta.test/document",
        .method = "GET", .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_SCRIPT
    };
    BrowserCacheStatus preload_status = loaded
        ? browser_session_cache_match_classic_script(
            &browser, "https://stream-meta.test/assets/pre.js",
            &preload_context, tilefinch_platform_monotonic_time_ns(),
            &preloaded)
        : BROWSER_CACHE_MISS;
    bool ok = loaded && navigation.last_stream.chunks_received > 1
        && navigation.page.external_stylesheets.loaded == 1
        && navigation.page.external_stylesheets.cache_hits == 1
        && strcmp(navigation.page.referrer_policy, "no-referrer") == 0
        && navigation.page.layout.viewport.declared
        && navigation.page.layout.viewport.device_width_declared
        && navigation.page.layout.viewport.css_width == 480
        && probe != NULL && probe_style.display == DISPLAY_GRID
        && probe_style.color == 0x123456
        && navigation.preloads_discovered == 1
        && navigation.preloads_launched == 1
        && navigation.preloads_completed == 1
        && navigation.preloads_failed == 0
        && preload_status == BROWSER_CACHE_FRESH
        && preloaded != NULL && preloaded->length == 27
        && preloaded->body != NULL
        && preloaded->data == preloaded->body->data
        && preloaded->body->references == 1
        && budget_usable_size(preloaded->data) > preloaded->length
        && preloaded->data[preloaded->length] == 0;
    if (!ok) {
        fprintf(stderr, "stream metadata loaded=%d chunks=%zu css=%zu/%zu "
                "referrer=%s viewport=%d/%d/%d probe=%p style=%d/%06x "
                "preload=%zu/%zu/%zu/%zu/%zu/%zu cache=%d/%zu error=%s\n",
                loaded ? 1 : 0,
                navigation.last_stream.chunks_received,
                navigation.page.external_stylesheets.loaded,
                navigation.page.external_stylesheets.cache_hits,
                navigation.page.referrer_policy,
                navigation.page.layout.viewport.declared ? 1 : 0,
                navigation.page.layout.viewport.device_width_declared ? 1 : 0,
                navigation.page.layout.viewport.css_width, (void *) probe,
                (int) probe_style.display, probe_style.color,
                navigation.preloads_discovered,
                navigation.preloads_launched,
                navigation.preloads_completed,
                navigation.preloads_cache_hits,
                navigation.preloads_failed,
                navigation.preloads_deferred, (int) preload_status,
                preloaded == NULL ? 0 : preloaded->length,
                navigation.last_error);
    }
    if (initialized) navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    fetch_trace_end();
    return ok;
}

static bool test_streaming_navigation_allocation_sweep(Budget *main_budget)
{
    static const char prior[] =
        "<!doctype html><title>Prior</title><body><p>retained page</p>";
    size_t failed_loads = 0, completed_loads = 0;
    for (size_t countdown = 0; countdown < 256; countdown++) {
        Budget budget;
        budget_init(&budget, 12 * MIB);
        budget_install_lexbor(&budget);
        NavigationSession navigation;
        if (!navigation_init(&navigation, &budget, 2)) return false;
        uint64_t prior_generation = navigation_begin(&navigation);
        if (!navigation_commit_html(
                &navigation, prior_generation, "https://prior.test/", prior,
                sizeof(prior) - 1, 480, NULL, NULL, true)) return false;
        char error[256] = {0};
        if (!fetch_trace_replay_begin(
                TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-stream",
                error, sizeof(error))) return false;
        navigation_set_stream_delivery(&navigation, 7, 0, 0, 0, 0, 0);
        uint64_t generation = navigation_begin(&navigation);
        budget_inject_failure_after(&budget, countdown);
        bool loaded = navigation_load_url(
            &navigation, generation, "https://stream.test/document", 4096,
            1000, 480, NULL, NULL, true);
        budget_clear_failure_injection(&budget);
        bool valid = navigation.history_count >= 1
            && navigation.history_count <= 2
            && (!navigation.page.loaded
                || (navigation.page.document.html != NULL
                    && (strcmp(navigation.page.document.title, "Prior") == 0
                        || strcmp(navigation.page.document.title,
                                  "Stream & split") == 0)));
        if (loaded) {
            completed_loads++;
        } else failed_loads++;
        navigation_destroy(&navigation);
        fetch_trace_end();
        if (!valid || budget.current != 0) {
            fprintf(stderr,
                    "stream allocation sweep failed countdown=%zu loaded=%d "
                    "valid=%d current=%zu\n", countdown, loaded ? 1 : 0,
                    valid ? 1 : 0, budget.current);
            budget_install_lexbor(main_budget);
            return false;
        }
    }
    budget_install_lexbor(main_budget);
    return failed_loads != 0 && completed_loads != 0;
}

static bool test_streaming_navigation_optional_work_shed(Budget *main_budget)
{
    Budget budget;
    budget_init(&budget, 4 * MIB);
    budget_install_lexbor(&budget);
    BrowserSession browser;
    NavigationSession navigation;
    bool browser_ready = browser_session_init(&browser, &budget, 64 * 1024);
    bool navigation_ready = browser_ready
        && navigation_init(&navigation, &budget, 2);
    if (navigation_ready) {
        navigation_attach_browser_session(&navigation, &browser);
        /* The document and parser fit, while this deliberately impossible
           optional realm reserve exercises static-page degradation without
           relying on an allocation ordinal. */
        navigation_enable_scripts(&navigation, 4 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 4, 32 * 1024, 16 * 1024, 1000);
        navigation_enable_external_resources(
            &navigation, 2, 32 * 1024, 16 * 1024,
            2, 32 * 1024, 16 * 1024, 64 * 1024, 1000);
    }
    char error[256] = {0};
    bool replay_ready = navigation_ready && fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-stream",
        error, sizeof(error));
    uint64_t generation = replay_ready ? navigation_begin(&navigation) : 0;
    bool loaded = replay_ready && navigation_load_url(
        &navigation, generation, "https://stream.test/document", 4096,
        1000, 480, NULL, NULL, true);
    /* Whether external resources were shed with the realm depends only on
       how much of the 4 MiB the parser left (the large-document pressure
       shed takes both, a refused realm only itself); both are the same
       static-page degradation, so only the realm is asserted. */
    bool ok = loaded && navigation.page.loaded
        && strcmp(navigation.page.document.title, "Stream & split") == 0
        && navigation.page.runtime == NULL
        && navigation.performance.optional_work_sheds == 1;
    if (!ok) {
        fprintf(stderr,
                "optional shed loaded=%d page=%d title=\"%s\" runtime=%p "
                "sheds=%zu error=\"%s\"\n",
                loaded ? 1 : 0,
                navigation_ready && navigation.page.loaded ? 1 : 0,
                navigation_ready ? navigation.page.document.title : "",
                navigation_ready ? (void *) navigation.page.runtime : NULL,
                navigation_ready
                    ? navigation.performance.optional_work_sheds : 0,
                navigation_ready ? navigation.last_error : error);
    }
    if (navigation_ready) navigation_destroy(&navigation);
    if (browser_ready) browser_session_destroy(&browser);
    if (replay_ready) fetch_trace_end();
    budget_install_lexbor(main_budget);
    return ok && budget.current == 0;
}

static bool test_image_alias_admission(Budget *budget, size_t aliases,
                                      size_t expected_count,
                                      size_t expected_loaded)
{
    char html[8192];
    size_t used = (size_t) snprintf(html, sizeof(html),
                                   "<!doctype html><body>");
    for (size_t i = 0; i < aliases && used < sizeof(html); i++) {
        int written = snprintf(html + used, sizeof(html) - used,
                               "<img src=/a.svg>");
        if (written < 0 || (size_t) written >= sizeof(html) - used) {
            return false;
        }
        used += (size_t) written;
    }
    int written = snprintf(html + used, sizeof(html) - used,
                           "<img src=/b.svg>");
    if (written < 0 || (size_t) written >= sizeof(html) - used) return false;
    used += (size_t) written;

    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    ImageResources images = {0};
    char error[256] = {0};
    bool ok = document_parse(&document, budget, html, used, 17)
        && stylesheet_build(&stylesheet, budget, &document, 480)
        && fetch_trace_replay_begin(
            TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-image-cap",
            error, sizeof(error))
        && images_load_external(
            &document, &stylesheet, &images, budget,
            "https://image-cap.test/", "https://image-cap.test/", NULL,
            2, 4096, 2048, 1024,
            1000, NULL, NULL)
        && images.count == expected_count
        && images.stats.loaded == expected_loaded
        && (expected_count > aliases || images.stats.skipped_limit >= 1);
    fetch_trace_end();
    images_destroy(&images);
    /* A request for more images than the bounded node table can track must
       degrade to a soft clamp, not escalate into a navigation failure: a
       reference-scoring profile raises the count to fit a busy page (e.g.
       old.reddit) and every over-ceiling request should still load what
       fits.  Before the fix, any maximum_count > 64 returned false here. */
    ImageResources over_budget = {0};
    ok = ok
        && fetch_trace_replay_begin(
            TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-image-cap",
            error, sizeof(error))
        && images_load_external(
            &document, &stylesheet, &over_budget, budget,
            "https://image-cap.test/", "https://image-cap.test/", NULL,
            200, 4096, 2048, 1024,
            1000, NULL, NULL)
        && over_budget.count == expected_count
        && over_budget.stats.loaded == expected_loaded
        && (expected_count > aliases || over_budget.stats.skipped_limit >= 1);
    fetch_trace_end();
    images_destroy(&over_budget);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    return ok && budget->current == 0;
}

static bool test_image_node_cap_ownership(Budget *budget)
{
    /* Aliases share pixels and must not exhaust the network-attempt quota
       before a later distinct image. The metadata table is independently
       bounded, including on scoring profiles requesting more downloads. */
    return test_image_alias_admission(budget, 128, 129, 2)
        && test_image_alias_admission(budget, 192, 192, 1);
}

static bool test_image_refresh_transfers_shared_ownership(Budget *budget)
{
    static const char html[] =
        "<!doctype html><body>"
        "<img id=refresh src='data:image/png;base64,AA=='>"
        "<img id=alias></body>";
    size_t baseline = budget->current;
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    ImageResources images = {0};
    bool ok = document_parse(
            &document, budget, html, sizeof(html) - 1, 19)
        && stylesheet_build(&stylesheet, budget, &document, 480);
    lxb_dom_node_t *root = ok
        ? lxb_dom_interface_node(document.html) : NULL;
    lxb_dom_node_t *refresh = find_id(root, "refresh");
    lxb_dom_node_t *alias = find_id(root, "alias");
    images.budget = budget;
    images.items = budget_malloc(
        budget, 2 * sizeof(*images.items));
    if (images.items != NULL) {
        images.capacity = 2;
        images.count = 2;
    }
    unsigned char *encoded = budget_malloc(budget, 16);
    bool encoded_adopted = false;
    if (images.items != NULL) {
        memset(images.items, 0, 2 * sizeof(*images.items));
    }
    if (encoded != NULL) memset(encoded, 0x5a, 16);
    if (!ok || refresh == NULL || alias == NULL
        || images.items == NULL || encoded == NULL) {
        ok = false;
    } else {
        images.items[0] = (ImageResource) {
            .node = refresh, .encoded = encoded, .encoded_length = 16,
            .owns_encoded = true
        };
        encoded_adopted = true;
        images.items[1] = (ImageResource) {
            .node = alias, .encoded = encoded, .encoded_length = 16
        };
        images.stats.encoded_bytes = 16;
        lxb_dom_node_t *nodes[] = {refresh};
        ok = images_refresh_external_nodes(
                &document, &stylesheet, &images, nodes, 1, budget,
                "https://example.test/", "https://example.test/", NULL,
                8, 1024, 512, 1024, 1000, NULL, NULL)
            && images.count == 1 && images.items[0].node == alias
            && images.items[0].encoded == encoded
            && images.items[0].owns_encoded
            && images.stats.encoded_bytes == 16
            && images.stats.unsupported >= 1;
    }
    if (!encoded_adopted) budget_free(budget, encoded);
    images_destroy(&images);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    return ok && budget->current == baseline;
}

static bool test_decoded_media_surface_ownership(Budget *budget)
{
    static const char html[] =
        "<!doctype html><body><video id=player width=4 height=3></video>";
    size_t baseline = budget->current;
    PocDocument document = {0};
    ImageResources images = {0};
    bool ok = document_parse(
        &document, budget, html, sizeof(html) - 1, 17);
    lxb_dom_node_t *video = ok ? find_id(
        lxb_dom_interface_node(document.html), "player") : NULL;
    unsigned char *surface = ok ? budget_malloc_category(
        budget, BUDGET_CATEGORY_RESOURCE, 4u * 3u * 4u) : NULL;
    if (surface != NULL) memset(surface, 0x5a, 4u * 3u * 4u);
    ok = ok && video != NULL && surface != NULL
        && images_adopt_decoded_surface(
            &images, budget, video, surface, 4, 3);
    const ImageResource *resource = ok
        ? images_find_node(&images, video) : NULL;
    ok = ok && resource != NULL && resource->pixels == surface
        && resource->width == 4 && resource->height == 3
        && resource->owns_pixels && images.stats.loaded == 1
        && images.stats.decoded_bytes == 4u * 3u * 4u;
    unsigned char *duplicate = ok ? budget_malloc_category(
        budget, BUDGET_CATEGORY_RESOURCE, 4u * 3u * 4u) : NULL;
    ok = ok && duplicate != NULL
        && !images_adopt_decoded_surface(
            &images, budget, video, duplicate, 4, 3)
        && images.count == 1;
    budget_free(budget, duplicate);
    images_destroy(&images);
    document_destroy(&document);
    return ok && budget->current == baseline;
}

static bool test_decoded_media_surface_refresh(Budget *budget)
{
    static const char html[] = "<!doctype html><body>"
        "<video id=player style='display:none' width=4 height=3></video>";
    size_t baseline = budget->current;
    for (size_t failure = 0; failure <= 48; failure++) {
        PocDocument document = {0};
        Stylesheet stylesheet = {0};
        ImageResources images = {0};
        bool ok = document_parse(&document, budget, html, sizeof(html) - 1, 17)
            && stylesheet_build(&stylesheet, budget, &document, 480);
        lxb_dom_node_t *video = ok ? find_id(
            lxb_dom_interface_node(document.html), "player") : NULL;
        unsigned char *surface = video == NULL ? NULL
            : budget_malloc_category(budget, BUDGET_CATEGORY_RESOURCE, 48);
        bool adopted = surface != NULL && images_adopt_decoded_surface(
            &images, budget, video, surface, 4, 3);
        ok = ok && adopted;
        if (adopted) {
            memset(surface, 0x5a, 48);
            images_prepare_external_rebuild(&images);
            ok = images.count == 1 && images.items[0].pixels == surface;
            if (failure < 48) budget_inject_failure_after(budget, failure);
            bool rebuilt = images_rebuild_external_reusing_rasters(
                &document, &stylesheet, &images, budget,
                "https://media.test/", "https://media.test/", NULL,
                8, 1024, 512, 1024, 1000, NULL, NULL, NULL, NULL,
                480, NULL, 0);
            budget_clear_failure_injection(budget);
            if (rebuilt) {
                const ImageResource *image = images_find_node(&images, video);
                ok = ok && image != NULL && image->pixels == surface
                    && image->owns_pixels && image->pixels[0] == 0x5a
                    && images.stats.decoded_bytes == 48;
            } else if (failure == 48) ok = false;
        } else budget_free(budget, surface);
        images_destroy(&images);
        stylesheet_destroy(&stylesheet);
        document_destroy(&document);
        if (!ok || budget->current != baseline) return false;
    }
    return true;
}

static bool test_decoded_media_surface_replaces_poster(Budget *budget)
{
    static const char html[] =
        "<!doctype html><body><video id=player poster=x.png></video>"
        "<img id=alias src=x.png><img id=alias2 src=x.png>";
    size_t baseline = budget->current;
    PocDocument document = {0};
    ImageResources images = {.budget = budget};
    bool ok = document_parse(
        &document, budget, html, sizeof(html) - 1, 17);
    lxb_dom_node_t *root = ok
        ? lxb_dom_interface_node(document.html) : NULL;
    lxb_dom_node_t *video = ok ? find_id(root, "player") : NULL;
    lxb_dom_node_t *alias_node = ok ? find_id(root, "alias") : NULL;
    lxb_dom_node_t *alias_node2 = ok ? find_id(root, "alias2") : NULL;
    unsigned char *poster = ok ? budget_malloc_category(
        budget, BUDGET_CATEGORY_RESOURCE, 2u * 2u * 4u) : NULL;
    unsigned char *surface = ok ? budget_malloc_category(
        budget, BUDGET_CATEGORY_RESOURCE, 4u * 3u * 4u) : NULL;
    if (poster != NULL) memset(poster, 0x33, 2u * 2u * 4u);
    if (surface != NULL) memset(surface, 0x77, 4u * 3u * 4u);
    if (ok && poster != NULL && surface != NULL) {
        images.items = budget_calloc(budget, 3, sizeof(*images.items));
        ok = images.items != NULL;
    }
    if (ok) {
        images.capacity = images.count = 3;
        images.items[0] = (ImageResource) {
            .node = video, .pixels = poster, .width = 2, .height = 2,
            .source_width = 2, .source_height = 2, .owns_pixels = true
        };
        images.items[1] = images.items[0];
        images.items[1].node = alias_node;
        images.items[1].owns_pixels = false;
        images.items[2] = images.items[1];
        images.items[2].node = alias_node2;
        images.stats.loaded = 3;
        images.stats.decoded_bytes = 2u * 2u * 4u;
        ok = images_replace_with_decoded_surface(
            &images, budget, video, surface, 4, 3);
    }
    const ImageResource *video_image =
        ok ? images_find_node(&images, video) : NULL;
    const ImageResource *alias_image =
        ok ? images_find_node(&images, alias_node) : NULL;
    const ImageResource *alias_image2 =
        ok ? images_find_node(&images, alias_node2) : NULL;
    ok = ok && video_image != NULL && alias_image != NULL
        && alias_image2 != NULL
        && video_image->pixels == surface && video_image->owns_pixels
        && video_image->width == 4 && video_image->height == 3
        && alias_image->pixels == poster && alias_image->owns_pixels
        && alias_image2->pixels == poster && !alias_image2->owns_pixels
        && images.stats.decoded_bytes == 2u * 2u * 4u + 4u * 3u * 4u;
    if (!ok && surface != NULL
        && (video_image == NULL || video_image->pixels != surface)) {
        budget_free(budget, surface);
    }
    images_destroy(&images);
    document_destroy(&document);
    return ok && budget->current == baseline;
}

static bool test_mutable_surface_cache_invalidation(Budget *budget)
{
    size_t baseline = budget->current;
    int target_identity = 1;
    int other_identity = 2;
    TileCache cache = {.budget = budget};
    unsigned char *decoded_target = budget_malloc(budget, 16);
    unsigned char *decoded_other = budget_malloc(budget, 16);
    unsigned char *scaled_target = budget_malloc(budget, 16);
    unsigned char *scaled_other = budget_malloc(budget, 16);
    bool ok = decoded_target != NULL && decoded_other != NULL
        && scaled_target != NULL && scaled_other != NULL;
    if (ok) {
        cache.decoded_images[0] = (DecodedImageCacheEntry) {
            .identity = &target_identity, .pixels = decoded_target,
            .bytes = budget_usable_size(decoded_target), .valid = true
        };
        cache.decoded_images[1] = (DecodedImageCacheEntry) {
            .identity = &other_identity, .pixels = decoded_other,
            .bytes = budget_usable_size(decoded_other), .valid = true
        };
        cache.scaled_images[0] = (ScaledImageCacheEntry) {
            .identity = &target_identity, .pixels = scaled_target,
            .bytes = budget_usable_size(scaled_target), .valid = true
        };
        cache.scaled_images[1] = (ScaledImageCacheEntry) {
            .identity = &other_identity, .pixels = scaled_other,
            .bytes = budget_usable_size(scaled_other), .valid = true
        };
        cache.decoded_image_cache_bytes =
            cache.decoded_images[0].bytes + cache.decoded_images[1].bytes;
        cache.scaled_image_cache_bytes =
            cache.scaled_images[0].bytes + cache.scaled_images[1].bytes;
        tile_cache_invalidate_image_identity(&cache, &target_identity);
        ok = !cache.decoded_images[0].valid
            && cache.decoded_images[1].valid
            && !cache.scaled_images[0].valid
            && cache.scaled_images[1].valid
            && cache.decoded_image_evictions == 1
            && cache.scaled_image_evictions == 1;
    } else {
        budget_free(budget, decoded_target);
        budget_free(budget, decoded_other);
        budget_free(budget, scaled_target);
        budget_free(budget, scaled_other);
        memset(&cache, 0, sizeof(cache));
    }
    tile_cache_destroy(&cache);
    return ok && budget->current == baseline;
}

static bool test_responsive_image_cancel(void *opaque,
                                         const char *phase, size_t units)
{
    (void) phase;
    (void) units;
    unsigned *calls = opaque;
    (*calls)++;
    return false;
}

static bool test_picture_source_media_selection(Budget *budget)
{
    static const char picture_html[] =
        "<!doctype html><body><picture>"
        "<source media='(min-width: 500px)' srcset='/b.svg'>"
        "<img id=picture src='/a.svg' width=25 height=25>"
        "</picture></body>";
    static const char sizes_html[] =
        "<!doctype html><body><picture>"
        "<source srcset='/a.svg 320w, /b.svg 640w' "
        "sizes='(max-width: 500px) 200px, 600px'>"
        "<img id=picture src='/b.svg' width=25 height=25>"
        "</picture></body>";
    static const char density_html[] =
        "<!doctype html><body><img id=picture src='/b.svg' "
        "srcset='/a.svg 1x, /b.svg 2x' width=25 height=25></body>";
    static const char calc_sizes_html[] =
        "<!doctype html><body><img id=picture src='/b.svg' "
        "srcset='/a.svg 320w, /b.svg 640w' "
        "sizes='calc(25vw + 10px)' width=25 height=25></body>";
    static const char conditional_calc_sizes_html[] =
        "<!doctype html><body><picture>"
        "<source srcset='/a.svg 320w, /b.svg 640w' "
        "sizes='(max-width: 500px) calc(25vw + 10px), 600px'>"
        "<img id=picture src='/b.svg' width=25 height=25>"
        "</picture></body>";
    static const char default_calc_sizes_html[] =
        "<!doctype html><body><img id=picture src='/a.svg' "
        "srcset='/a.svg 320w, /b.svg 640w' "
        "sizes='calc(100vw + 10px)' width=25 height=25></body>";
    static const char nested_sizes_html[] =
        "<!doctype html><body><img id=picture src='/b.svg' "
        "srcset='/a.svg 320w, /b.svg 640w' "
        "sizes='(min-width: 900px) 900px, "
        "clamp(120px, calc(25vw + 10px), 200px)' "
        "width=25 height=25></body>";
    static const char invalid_sizes_html[] =
        "<!doctype html><body><img id=picture src='/b.svg' "
        "srcset='/a.svg 320w, /b.svg 640w' "
        "sizes='calc(50%), calc(-10px), 600px' width=25 height=25></body>";
    static const char implicit_density_html[] =
        "<!doctype html><body><img id=picture src='/a.svg' "
        "srcset='/b.svg 2x' width=25 height=25></body>";
    static const char lazy_placeholder_html[] =
        "<!doctype html><body><img id=picture "
        "src='data:image/gif;base64,R0lGODlhAQABAIAAAAAAAP///ywAAAAAAQABAAACAUwAOw==' "
        "data-original='/b.svg' width=25 height=25></body>";
    static const char lazy_missing_html[] =
        "<!doctype html><body><img id=picture "
        "data-thumb='/a.svg' width=25 height=25></body>";
    static const char lazy_trimmed_html[] =
        "<!doctype html><body><img id=picture "
        "src='data:image/gif;base64,R0lGODlhAQABAIAAAAAAAP///ywAAAAAAQABAAACAUwAOw==' "
        "data-lazy-src='  /b.svg  ' width=25 height=25></body>";
    static const char lazy_unsafe_html[] =
        "<!doctype html><body><img id=picture "
        "src='data:image/gif;base64,AAAA' "
        "data-src='javascript:alert(1)' width=25 height=25></body>";
    static const struct {
        const char *html;
        size_t length;
        int width;
        unsigned char red;
        const char *selected;
    } cases[] = {
        {picture_html, sizeof(picture_html) - 1, 480, 0x12, "/a.svg"},
        {picture_html, sizeof(picture_html) - 1, 640, 0x65, "/b.svg"},
        {sizes_html, sizeof(sizes_html) - 1, 480, 0x12, "/a.svg"},
        {sizes_html, sizeof(sizes_html) - 1, 640, 0x65, "/b.svg"},
        {density_html, sizeof(density_html) - 1, 480, 0x12, "/a.svg"},
        {calc_sizes_html, sizeof(calc_sizes_html) - 1, 480, 0x12, "/a.svg"},
        {default_calc_sizes_html, sizeof(default_calc_sizes_html) - 1,
         480, 0x65, "/b.svg"},
        {conditional_calc_sizes_html, sizeof(conditional_calc_sizes_html) - 1,
         480, 0x12, "/a.svg"},
        {conditional_calc_sizes_html, sizeof(conditional_calc_sizes_html) - 1,
         640, 0x65, "/b.svg"},
        {nested_sizes_html, sizeof(nested_sizes_html) - 1, 480, 0x12, "/a.svg"},
        {invalid_sizes_html, sizeof(invalid_sizes_html) - 1, 480, 0x65, "/b.svg"},
        {implicit_density_html, sizeof(implicit_density_html) - 1, 480,
         0x12, "/a.svg"},
        {lazy_placeholder_html, sizeof(lazy_placeholder_html) - 1, 480,
         0x65, "/b.svg"},
        {lazy_missing_html, sizeof(lazy_missing_html) - 1, 480,
         0x12, "/a.svg"},
        {lazy_trimmed_html, sizeof(lazy_trimmed_html) - 1, 480,
         0x65, "/b.svg"},
        {lazy_unsafe_html, sizeof(lazy_unsafe_html) - 1, 480,
         0x00, "data:image/gif;base64,AAAA"}
    };
    char error[256] = {0};
    bool ok = true;
    for (size_t i = 0; ok && i < sizeof(cases) / sizeof(cases[0]); i++) {
        PocDocument document = {0};
        Stylesheet stylesheet = {0};
        ImageResources images = {0};
        ok = document_parse(
                &document, budget, cases[i].html, cases[i].length, 17)
            && stylesheet_build(
                &stylesheet, budget, &document, cases[i].width)
            && fetch_trace_replay_begin(
                TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-image-cap",
                error, sizeof(error))
            && images_load_external(
                &document, &stylesheet, &images, budget,
                "https://image-cap.test/", "https://image-cap.test/", NULL,
                2, 4096, 2048, 4096, 1000, NULL, NULL);
        lxb_dom_node_t *picture = ok ? find_id(
            lxb_dom_interface_node(document.html), "picture") : NULL;
        const ImageResource *resource = ok
            ? images_find_node(&images, picture) : NULL;
        size_t selected_length = 0;
        const char *selected = ok ? image_select_source(
            &stylesheet, picture, &selected_length) : NULL;
        bool expects_network = cases[i].red != 0;
        bool case_ok = ok && selected != NULL
            && selected_length == strlen(cases[i].selected)
            && memcmp(selected, cases[i].selected, selected_length) == 0
            && (expects_network
                ? resource != NULL && image_resource_available(resource)
                    && resource->pixels != NULL
                    && resource->pixels[0] == cases[i].red
                    && resource->width == 1 && resource->height == 1
                    && images.stats.loaded == 1
                : images.stats.loaded == 0);
        if (case_ok && cases[i].html == default_calc_sizes_html) {
            selected = image_select_source(NULL, picture, &selected_length);
            case_ok = selected != NULL && selected_length == 6
                && memcmp(selected, "/b.svg", 6) == 0;
        }
        if (!case_ok) {
            fprintf(stderr,
                    "responsive image case %zu width=%d selected=%.*s "
                    "expected=%s loaded=%zu pixel=%u error=%s\n",
                    i, cases[i].width, (int) selected_length,
                    selected == NULL ? "" : selected, cases[i].selected,
                    images.stats.loaded,
                    resource != NULL && resource->pixels != NULL
                        ? resource->pixels[0] : 0, error);
        }
        ok = case_ok;
        fetch_trace_end();
        images_destroy(&images);
        stylesheet_destroy(&stylesheet);
        document_destroy(&document);
        ok = ok && budget->current == 0;
    }
    static const char dynamic_html[] =
        "<!doctype html><body><picture><source id=source "
        "srcset='data:,a'><img id=dynamic src='data:,b' "
        "srcset='/small.svg 200w, /large.svg 400w' "
        "sizes='calc(25vw + 10px)'></picture></body>";
    PocDocument dynamic_document = {0};
    Stylesheet dynamic_sheet = {0};
    ok = ok && document_parse(
        &dynamic_document, budget, dynamic_html,
        sizeof(dynamic_html) - 1, 18)
        && stylesheet_build(
            &dynamic_sheet, budget, &dynamic_document, 480);
    lxb_dom_node_t *dynamic_image = ok ? find_id(
        lxb_dom_interface_node(dynamic_document.html), "dynamic") : NULL;
    lxb_dom_node_t *dynamic_source = ok ? find_id(
        lxb_dom_interface_node(dynamic_document.html), "source") : NULL;
    size_t selected_length = 0;
    const char *selected = ok ? image_select_source(
        &dynamic_sheet, dynamic_image, &selected_length) : NULL;
    ok = ok && selected != NULL && selected_length == 7
        && memcmp(selected, "data:,a", 7) == 0
        && lxb_dom_element_set_attribute(
            lxb_dom_interface_element(dynamic_source),
            (const lxb_char_t *) "media", 5,
            (const lxb_char_t *) "not all", 7) != NULL;
    selected = ok ? image_select_source(
        &dynamic_sheet, dynamic_image, &selected_length) : NULL;
    /* calc(25vw + 10px) is 130 CSS px at 480px, so 200w is the first
       density at or above the PSP's 1x device scale. */
    ok = ok && selected != NULL && selected_length == 10
        && memcmp(selected, "/small.svg", 10) == 0;
    stylesheet_destroy(&dynamic_sheet);
    document_destroy(&dynamic_document);
    ok = ok && budget->current == 0;
    /* Correct source selection must survive ordinary resource refusal and
       cancellation without publishing the old viewport fallback or keeping
       partial ownership. Every attempt is followed by an uninjected retry. */
    static const unsigned char expected_rgba[] = {0x12, 0x34, 0x56, 0xff};
    for (unsigned mode = 0; ok && mode < 65u; mode++) {
        PocDocument document = {0};
        Stylesheet sheet = {0};
        ImageResources images = {0};
        ok = document_parse(&document, budget, calc_sizes_html,
                sizeof(calc_sizes_html) - 1u, 17)
            && stylesheet_build(&sheet, budget, &document, 480)
            && fetch_trace_replay_begin(
                TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-image-cap",
                error, sizeof(error));
        size_t baseline = budget->current;
        unsigned cancelled_calls = 0;
        TilefinchPlatformServices services = {
            .context = &cancelled_calls,
            .cooperate = test_responsive_image_cancel
        };
        if (mode == 64u) tilefinch_platform_set_services(&services);
        else budget_inject_failure_after(budget, mode);
        if (ok) (void) images_load_external(&document, &sheet, &images,
            budget, "https://image-cap.test/", "https://image-cap.test/",
            NULL, 2, 4096, 2048, 4096, 1000, NULL, NULL);
        budget_clear_failure_injection(budget);
        tilefinch_platform_set_services(NULL);
        lxb_dom_node_t *node = ok ? find_id(
            lxb_dom_interface_node(document.html), "picture") : NULL;
        const ImageResource *resource = images_find_node(&images, node);
        size_t selected_length = 0;
        const char *selected = image_select_source(&sheet, node, &selected_length);
        /* A refused SVG scratch allocation must not publish partial pixels.
           Source parsing itself remains allocation-free. */
        ok = ok && selected != NULL && selected_length == 6u
            && memcmp(selected, "/a.svg", 6u) == 0
            && (resource == NULL
                || (image_resource_available(resource) && resource->pixels != NULL
                    && resource->width == 1 && resource->height == 1
                    && memcmp(resource->pixels, expected_rgba,
                              sizeof(expected_rgba)) == 0));
        if (mode == 64u) ok = ok && cancelled_calls != 0;
        images_destroy(&images);
        fetch_trace_end();
        if (budget->current != baseline)
            fprintf(stderr, "responsive refusal mode=%u ownership=%zu baseline=%zu\n",
                mode, budget->current, baseline);
        ok = ok && budget->current == baseline
            && fetch_trace_replay_begin(
                TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-image-cap",
                error, sizeof(error))
            && images_load_external(&document, &sheet, &images,
                budget, "https://image-cap.test/", "https://image-cap.test/",
                NULL, 2, 4096, 2048, 4096, 1000, NULL, NULL);
        resource = images_find_node(&images, node);
        ok = ok && resource != NULL && image_resource_available(resource)
            && resource->pixels != NULL && resource->width == 1
            && resource->height == 1
            && memcmp(resource->pixels, expected_rgba,
                      sizeof(expected_rgba)) == 0;
        images_destroy(&images);
        fetch_trace_end();
        stylesheet_destroy(&sheet);
        document_destroy(&document);
        ok = ok && budget->current == 0;
        if (!ok) fprintf(stderr, "responsive refusal mode=%u failed\n", mode);
    }
    return ok;
}

static bool test_deep_document_resource_walkers(Budget *budget)
{
    static const char html[] =
        "<!doctype html><title>Deep traversal</title><body></body>";
    static const lxb_char_t div_tag[] = "div";
    static const lxb_char_t meta_tag[] = "meta";
    static const lxb_char_t link_tag[] = "link";
    static const lxb_char_t style_tag[] = "style";
    static const lxb_char_t text[] = "deep body sentinel";
    static const lxb_char_t css[] = ".external-flex{display:grid}";
    static const lxb_char_t name_attr[] = "name";
    static const lxb_char_t viewport_value[] = "viewport";
    static const lxb_char_t content_attr[] = "content";
    static const lxb_char_t device_width_value[] = "width=device-width";
    enum { DEEP_WALK_DEPTH = 2048 };

    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    ImageResources images = {0};
    StylesheetDocumentResources stylesheet_resources = {0};
    ExternalStylesheetStats stylesheet_stats = {0};
    size_t baseline = budget->current;
    bool ok = document_parse(
        &document, budget, html, sizeof(html) - 1, 17);
    BudgetAllocationOwner previous = {0};
    if (ok) previous = document_allocation_owner_enter(&document);
    lxb_dom_node_t *cursor = ok ? document_body_node(&document) : NULL;
    for (size_t depth = 0; ok && depth < DEEP_WALK_DEPTH; depth++) {
        lxb_dom_element_t *element = lxb_dom_document_create_element(
            &document.html->dom_document, div_tag,
            sizeof(div_tag) - 1, NULL);
        ok = element != NULL
            && lxb_dom_node_append_child(
                   cursor, lxb_dom_interface_node(element))
                   == LXB_DOM_EXCEPTION_OK;
        /* A side branch every four levels forces the image pass to retain a
           few hundred inherited-style continuation records while the main
           chain remains deep enough to expose a recursive implementation. */
        if (ok && depth % 4u == 0) {
            lxb_dom_element_t *side = lxb_dom_document_create_element(
                &document.html->dom_document, div_tag,
                sizeof(div_tag) - 1, NULL);
            ok = side != NULL
                && lxb_dom_node_append_child(
                       cursor, lxb_dom_interface_node(side))
                       == LXB_DOM_EXCEPTION_OK;
        }
        if (ok) cursor = lxb_dom_interface_node(element);
    }
    lxb_dom_text_t *text_node = ok
        ? lxb_dom_document_create_text_node(
              &document.html->dom_document, text, sizeof(text) - 1)
        : NULL;
    lxb_dom_element_t *meta = ok
        ? lxb_dom_document_create_element(
              &document.html->dom_document, meta_tag,
              sizeof(meta_tag) - 1, NULL)
        : NULL;
    lxb_dom_element_t *link = ok
        ? lxb_dom_document_create_element(
              &document.html->dom_document, link_tag,
              sizeof(link_tag) - 1, NULL)
        : NULL;
    lxb_dom_element_t *style = ok
        ? lxb_dom_document_create_element(
              &document.html->dom_document, style_tag,
              sizeof(style_tag) - 1, NULL)
        : NULL;
    lxb_dom_text_t *style_text = ok
        ? lxb_dom_document_create_text_node(
              &document.html->dom_document, css, sizeof(css) - 1)
        : NULL;
    ok = ok && text_node != NULL && meta != NULL && link != NULL
        && style != NULL && style_text != NULL
        && lxb_dom_element_set_attribute(
               lxb_dom_interface_element(cursor),
               (const lxb_char_t *) "class", 5,
               (const lxb_char_t *) "external-flex", 13) != NULL
        && lxb_dom_element_set_attribute(
               link, (const lxb_char_t *) "rel", 3,
               (const lxb_char_t *) "stylesheet", 10) != NULL
        && lxb_dom_element_set_attribute(
               link, (const lxb_char_t *) "href", 4,
               (const lxb_char_t *) "https://fixture.test/layout.css", 31)
               != NULL
        && lxb_dom_node_append_child(
               cursor, lxb_dom_interface_node(link)) == LXB_DOM_EXCEPTION_OK
        && lxb_dom_node_append_child(
               lxb_dom_interface_node(style),
               lxb_dom_interface_node(style_text)) == LXB_DOM_EXCEPTION_OK
        && lxb_dom_node_append_child(
               cursor, lxb_dom_interface_node(style)) == LXB_DOM_EXCEPTION_OK
        && lxb_dom_node_append_child(
               cursor, lxb_dom_interface_node(text_node))
               == LXB_DOM_EXCEPTION_OK
        && lxb_dom_element_set_attribute(
               meta, name_attr, sizeof(name_attr) - 1,
               viewport_value, sizeof(viewport_value) - 1) != NULL
        && lxb_dom_element_set_attribute(
               meta, content_attr, sizeof(content_attr) - 1,
               device_width_value, sizeof(device_width_value) - 1) != NULL
        && lxb_dom_node_append_child(
               cursor, lxb_dom_interface_node(meta))
               == LXB_DOM_EXCEPTION_OK;
    if (document.html != NULL) {
        document_allocation_owner_leave(&document, previous);
    }

    MobileViewport viewport = {0};
    char replay_error[256] = {0};
    bool replaying = false;
    ok = ok && document_refresh(&document)
        && document.node_count > DEEP_WALK_DEPTH
        && document_body_text(&document) != NULL
        && strstr(document_body_text(&document),
                  (const char *) text) != NULL
        && document_mobile_viewport(&document, 480, 980, &viewport)
        && viewport.declared && viewport.device_width
        && viewport.layout_width == 480
        && stylesheet_build(&stylesheet, budget, &document, 480);
    if (ok) {
        replaying = fetch_trace_replay_begin(
            TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-section-external-layout",
            replay_error, sizeof(replay_error));
        ok = replaying && stylesheets_load_external_tracked(
            &document, &stylesheet, budget,
            "https://fixture.test/page", 4, 4096, 4096, 1000,
            NULL, NULL, &stylesheet_resources, &stylesheet_stats);
    }
    ComputedStyle deep_style = ok
        ? style_for_node(&stylesheet, cursor, NULL) : (ComputedStyle) {0};
    ok = ok && stylesheet_stats.discovered == 1
        && stylesheet_stats.loaded == 1
        && deep_style.display == DISPLAY_GRID
        && images_load_external(
            &document, &stylesheet, &images, budget,
            "https://deep-walk.test/", "https://deep-walk.test/", NULL,
            1, 4096, 4096, 4096, 1000, NULL, NULL)
        && images.stats.discovered == 0;
    if (replaying) fetch_trace_end();
    stylesheet_document_resources_destroy(&stylesheet_resources);
    images_destroy(&images);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    return ok && budget->current == baseline;
}

/* SVG presentation attributes are CSS values: `fill="var(--x)"` takes the
   element's custom property (Guardian's masthead logo), and a fallback
   applies when the property is missing. A color function the rasterizer
   cannot parse (MDN's light-dark() logo fill) is settled first, whether
   the CSS or the attribute's var() produced it (utility-CSS colour tokens
   are oklch()), and a fallback may itself be a var(). */
static bool test_inline_svg_presentation_var(Budget *budget)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0}"
        ":root{--logo-ink:#00ff00;--brand:oklch(62.8% 0.2577 29.23)}"
        "</style><body>"
        "<svg id=token width=8 height=8 viewBox='0 0 8 8' "
        "fill='var(--brand)' xmlns='http://www.w3.org/2000/svg'>"
        "<path d='M0 0h8v8H0z'/></svg>"
        "<svg id=nested width=8 height=8 viewBox='0 0 8 8' "
        "xmlns='http://www.w3.org/2000/svg'>"
        "<path fill='var(--missing, var(--logo-ink))' d='M0 0h8v8H0z'/>"
        "</svg>"
        "<svg id=invalid width=8 height=8 viewBox='0 0 8 8' "
        "xmlns='http://www.w3.org/2000/svg'>"
        "<path fill='var(--missing)' d='M0 0h8v8H0z'/></svg>"
        "<svg id=logo width=8 height=8 viewBox='0 0 8 8' "
        "fill='var(--logo-ink)' xmlns='http://www.w3.org/2000/svg'>"
        "<path d='M0 0h8v8H0z'/></svg>"
        "<svg id=fallback width=8 height=8 viewBox='0 0 8 8' "
        "xmlns='http://www.w3.org/2000/svg'>"
        "<path fill='var(--missing, #0000ff)' d='M0 0h8v8H0z'/></svg>"
        "<svg id=scheme width=8 height=8 viewBox='0 0 8 8' "
        "style='fill:light-dark(#ff0000,#00ffff)' "
        "xmlns='http://www.w3.org/2000/svg'><path d='M0 0h8v8H0z'/></svg>"
        "</body>";
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    ImageResources images = {0};
    bool ok = document_parse(&document, budget, html, sizeof(html) - 1, 17)
        && stylesheet_build(&stylesheet, budget, &document, 480)
        && images_load_external(
            &document, &stylesheet, &images, budget,
            "https://inline-svg-var.test/", "https://inline-svg-var.test/",
            NULL, 8, 64 * 1024, 32 * 1024, 64 * 1024, 1000, NULL, NULL);
    const ImageResource *logo = ok ? images_find_node(&images, find_id(
        lxb_dom_interface_node(document.html), "logo")) : NULL;
    const ImageResource *fallback = ok ? images_find_node(&images, find_id(
        lxb_dom_interface_node(document.html), "fallback")) : NULL;
    const ImageResource *scheme = ok ? images_find_node(&images, find_id(
        lxb_dom_interface_node(document.html), "scheme")) : NULL;
    const ImageResource *token = ok ? images_find_node(&images, find_id(
        lxb_dom_interface_node(document.html), "token")) : NULL;
    const ImageResource *nested = ok ? images_find_node(&images, find_id(
        lxb_dom_interface_node(document.html), "nested")) : NULL;
    const ImageResource *invalid = ok ? images_find_node(&images, find_id(
        lxb_dom_interface_node(document.html), "invalid")) : NULL;
    ok = ok && token != NULL && image_resource_available(token)
        && token->pixels[0] > 240 && token->pixels[1] < 32
        && token->pixels[2] < 32 && token->pixels[3] > 240
        && nested != NULL && image_resource_available(nested)
        && nested->pixels[0] < 16 && nested->pixels[1] > 240
        && nested->pixels[2] < 16
        /* Unset: the initial black fill, not an unknown colour's grey. */
        && invalid != NULL && image_resource_available(invalid)
        && invalid->pixels[0] < 16 && invalid->pixels[1] < 16
        && invalid->pixels[2] < 16 && invalid->pixels[3] > 240;
    if (!ok && token != NULL && token->pixels != NULL)
        fprintf(stderr, "svg var fill: token=%u,%u,%u,%u\n",
                token->pixels[0], token->pixels[1], token->pixels[2],
                token->pixels[3]);
    if (!ok && invalid != NULL && invalid->pixels != NULL)
        fprintf(stderr, "svg var fill: invalid=%u,%u,%u,%u\n",
                invalid->pixels[0], invalid->pixels[1], invalid->pixels[2],
                invalid->pixels[3]);
    ok = ok && scheme != NULL && image_resource_available(scheme)
        && scheme->pixels[0] > 240 && scheme->pixels[1] < 16
        && scheme->pixels[2] < 16;
    ok = ok && logo != NULL && fallback != NULL
        && image_resource_available(logo)
        && image_resource_available(fallback)
        && logo->pixels[0] < 16 && logo->pixels[1] > 240
        && logo->pixels[2] < 16 && logo->pixels[3] > 240
        && fallback->pixels[0] < 16 && fallback->pixels[1] < 16
        && fallback->pixels[2] > 240;
    if (!ok && logo != NULL && logo->pixels != NULL)
        fprintf(stderr, "svg var fill: logo=%u,%u,%u,%u\n",
                logo->pixels[0], logo->pixels[1], logo->pixels[2],
                logo->pixels[3]);
    images_destroy(&images);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    return ok;
}

static bool test_inline_svg_resource(Budget *budget)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0;padding:0}"
        "#icon{color:#ff0000}#fallback-icon{color:#0000ff;"
        "fill:var(--missing,currentColor)}"
        ".app-bar{display:flex;position:fixed;bottom:0;color:#fff;"
        "background:#333}.app-bar a{color:inherit}.app-icon{width:24px;height:24px;"
        "fill:var(--icon-fill,currentColor)}</style><body>"
        "<svg id=icon width=16 height=16 viewBox='0 0 16 16' "
        "color='#ff0000' xmlns='http://www.w3.org/2000/svg'>"
        "<path fill='currentColor' d='M0 0h16v16H0z'/></svg>"
        "<svg id=wide width=100 viewBox='0 0 1709 768' "
        "xmlns='http://www.w3.org/2000/svg'>"
        "<path fill='#000' d='M0 0h1709v768H0z'/></svg>"
        "<svg id=fallback-icon width=16 height=16 viewBox='0 0 16 16' "
        "xmlns='http://www.w3.org/2000/svg'>"
        "<path d='M0 0h16v16H0z'/></svg>"
        "<div class=app-bar><a href=/><svg id=app-icon class=app-icon "
        "viewBox='0 0 24 24'><path d='M13.5 1.515a3 3 0 0 0-3 0L3 "
        "5.845a2 2 0 0 0-1 1.732V21a1 1 0 0 0 1 1h6a1 1 0 0 0 "
        "1-1v-6h4v6a1 1 0 0 0 1 1h6a1 1 0 0 0 1-1V7.577a2 2 0 "
        "0 0-1-1.732z'/></svg></a></div></body>";
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    ImageResources images = {0};
    LayoutDocument layout = {0};
    bool ok = document_parse(&document, budget, html, sizeof(html) - 1, 17)
        && stylesheet_build(&stylesheet, budget, &document, 480)
        && images_load_external(
            &document, &stylesheet, &images, budget,
            "https://inline-svg.test/", "https://inline-svg.test/", NULL,
            8, 64 * 1024, 32 * 1024, 64 * 1024, 1000, NULL, NULL);
    lxb_dom_node_t *icon = ok ? find_id(
        lxb_dom_interface_node(document.html), "icon") : NULL;
    lxb_dom_node_t *wide = ok ? find_id(
        lxb_dom_interface_node(document.html), "wide") : NULL;
    lxb_dom_node_t *fallback = ok ? find_id(
        lxb_dom_interface_node(document.html), "fallback-icon") : NULL;
    lxb_dom_node_t *app_icon = ok ? find_id(
        lxb_dom_interface_node(document.html), "app-icon") : NULL;
    const ImageResource *resource = ok ? images_find_node(&images, icon) : NULL;
    const ImageResource *wide_resource = ok
        ? images_find_node(&images, wide) : NULL;
    const ImageResource *fallback_resource = ok
        ? images_find_node(&images, fallback) : NULL;
    const ImageResource *app_resource = ok
        ? images_find_node(&images, app_icon) : NULL;
    ok = ok && icon != NULL && resource != NULL && wide != NULL
        && wide_resource != NULL
        && image_resource_available(resource)
        && resource->width == 16 && resource->height == 16
        && image_resource_available(wide_resource)
        && wide_resource->width == 100 && wide_resource->height == 45
        && fallback_resource != NULL
        && image_resource_available(fallback_resource)
        && fallback_resource->width == 16 && fallback_resource->height == 16
        && app_resource != NULL && image_resource_available(app_resource)
        && app_resource->width == 24 && app_resource->height == 24
        && resource->pixels != NULL && images.stats.loaded == 4
        && images.stats.decoded_bytes
               == (16u * 16u + 100u * 45u + 16u * 16u + 24u * 24u) * 4u
        && resource->pixels[0] > 240 && resource->pixels[1] < 16
        && resource->pixels[2] < 16 && resource->pixels[3] > 240
        && fallback_resource->pixels[0] < 16
        && fallback_resource->pixels[1] < 16
        && fallback_resource->pixels[2] > 240
        && layout_build(&layout, budget, &document, &stylesheet,
                        NULL, &images, 480);
    bool draw_seen = false;
    bool wide_draw_seen = false;
    bool app_draw_seen = false;
    bool app_white_seen = false;
    if (app_resource != NULL && app_resource->pixels != NULL) {
        for (size_t i = 0; i < 24u * 24u; i++) {
            const unsigned char *pixel = app_resource->pixels + i * 4u;
            if (pixel[3] > 240 && pixel[0] > 240
                && pixel[1] > 240 && pixel[2] > 240) {
                app_white_seen = true;
                break;
            }
        }
    }
    if (ok) {
        for (size_t i = 0; i < layout.count; i++) {
            if (layout.commands[i].type == DRAW_IMAGE
                && layout.commands[i].image == resource
                && layout.commands[i].width == 16
                && layout.commands[i].height == 16) {
                draw_seen = true;
            }
            if (layout.commands[i].type == DRAW_IMAGE
                && layout.commands[i].image == wide_resource
                && layout.commands[i].width == 100
                && layout.commands[i].height == 45) {
                wide_draw_seen = true;
            }
            if (layout.commands[i].type == DRAW_IMAGE
                && layout.commands[i].image == app_resource
                && layout.commands[i].width == 24
                && layout.commands[i].height == 24) {
                app_draw_seen = true;
            }
        }
    }
    layout_destroy(&layout);
    images_destroy(&images);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    return ok && draw_seen && wide_draw_seen && app_draw_seen
        && app_white_seen && budget->current == 0;
}

/* Pixels of one resource, copied so they can be compared after the table
   that owned them has been replaced. */
typedef struct {
    unsigned char pixels[24 * 24 * 4];
    int width;
    int height;
} SvgRasterSnapshot;

static bool svg_raster_snapshot(const ImageResources *images,
                                lxb_dom_node_t *node,
                                SvgRasterSnapshot *snapshot)
{
    const ImageResource *resource = images_find_node(images, node);
    if (resource == NULL || resource->pixels == NULL
        || resource->width <= 0 || resource->height <= 0
        || resource->width > 24 || resource->height > 24) return false;
    snapshot->width = resource->width;
    snapshot->height = resource->height;
    memcpy(snapshot->pixels, resource->pixels,
           (size_t) resource->width * (size_t) resource->height * 4u);
    return true;
}

static bool svg_raster_matches(const ImageResources *images,
                               lxb_dom_node_t *node,
                               const SvgRasterSnapshot *snapshot)
{
    const ImageResource *resource = images_find_node(images, node);
    return resource != NULL && resource->pixels != NULL
        && resource->width == snapshot->width
        && resource->height == snapshot->height
        && memcmp(resource->pixels, snapshot->pixels,
                  (size_t) snapshot->width * (size_t) snapshot->height
                      * 4u) == 0;
}

static bool svg_refresh(PocDocument *document, Stylesheet *stylesheet,
                        ImageResources *images, Budget *budget,
                        lxb_dom_node_t *const *nodes, size_t count)
{
    return images_refresh_external_nodes(
        document, stylesheet, images, nodes, count, budget,
        "https://svg-refresh.test/", "https://svg-refresh.test/", NULL,
        8, 64 * 1024, 32 * 1024, 64 * 1024, 1000, NULL, NULL);
}

/* A table built from scratch for the current DOM, the reference a reused
   raster must equal byte for byte. */
static bool svg_fresh_matches(PocDocument *document, Stylesheet *stylesheet,
                              const ImageResources *images, Budget *budget,
                              lxb_dom_node_t *const *nodes, size_t count)
{
    ImageResources fresh = {0};
    bool ok = images_load_external(
        document, stylesheet, &fresh, budget,
        "https://svg-refresh.test/", "https://svg-refresh.test/", NULL,
        8, 64 * 1024, 32 * 1024, 64 * 1024, 1000, NULL, NULL);
    for (size_t i = 0; ok && i < count; i++) {
        SvgRasterSnapshot expected;
        ok = svg_raster_snapshot(&fresh, nodes[i], &expected)
            && svg_raster_matches(images, nodes[i], &expected);
    }
    images_destroy(&fresh);
    return ok;
}

static bool svg_pixel_is(const ImageResources *images, lxb_dom_node_t *node,
                         unsigned char red, unsigned char blue)
{
    const ImageResource *resource = images_find_node(images, node);
    if (resource == NULL || resource->pixels == NULL) return false;
    const unsigned char *pixel = resource->pixels
        + ((size_t) (resource->height / 2) * (size_t) resource->width
           + (size_t) (resource->width / 2)) * 4u;
    return pixel[3] > 240
        && (red > 128 ? pixel[0] > 240 : pixel[0] < 16)
        && (blue > 128 ? pixel[2] > 240 : pixel[2] < 16);
}

/* The committed page's load of a preview's table's markup. */
static bool svg_preview_page_load(PocDocument *document,
                                  Stylesheet *stylesheet,
                                  ImageResources *page,
                                  const ImageResources *preview,
                                  Budget *budget)
{
    images_lend_preview_rasters(page, preview);
    bool loaded = images_load_external(
        document, stylesheet, page, budget,
        "https://svg-refresh.test/", "https://svg-refresh.test/", NULL,
        8, 64 * 1024, 32 * 1024, 64 * 1024, 1000, NULL, NULL);
    images_lend_preview_rasters(page, NULL);
    return loaded;
}

/* Whether `node`'s page entry shows `preview`'s raster for `preview_node`
   through one more reference on the same body. */
static bool svg_preview_shared(const ImageResources *page,
                               lxb_dom_node_t *node,
                               const ImageResources *preview,
                               lxb_dom_node_t *preview_node,
                               size_t references)
{
    const ImageResource *item = images_find_node(page, node);
    const ImageResource *lent = images_find_node(preview, preview_node);
    return item != NULL && lent != NULL && lent->pixel_body != NULL
        && lent->shared_svg_raster && item->shared_svg_raster
        && item->pixels == lent->pixels
        && item->pixel_body == lent->pixel_body
        && lent->pixel_body->references == references;
}

/* A loading preview rasterizes the first screen's inline SVGs
   (images_rasterize_inline_svgs); the committed page's load shares those
   rasters instead of drawing the same markup again, and each table keeps
   its own reference, so either can go first (the stream drops the preview
   after the commit; a cancelled or replaced page goes before it). */
/* A response can be refused after an SVG preview, before the parser has
   committed a document. Cloning enough nodes grows the parser's DOM pools. */
static bool test_inline_svg_preview_abort(Budget *budget)
{
    static const char prefix[] =
        "<!doctype html><meta charset=utf-8><body><svg id=icon width=16 height=16>";
    static const char path[] = "<path d='M0 0h8v8z'/>";
    size_t baseline = budget->current;
    DocumentParser parser = {0};
    Stylesheet sheet = {0};
    ImageResources images = {0};
    bool ok = document_parser_begin(&parser, budget)
        && document_parser_feed(&parser, prefix, sizeof(prefix) - 1);
    for (unsigned i = 0; ok && i < 128; i++)
        ok = document_parser_feed(&parser, path, sizeof(path) - 1);
    ok = ok && document_parser_feed(&parser, "</svg>", 6)
        && stylesheet_build(&sheet, budget, &parser.document, 480);
    lxb_dom_node_t *node = ok
        ? find_id(lxb_dom_interface_node(parser.document.html), "icon") : NULL;
    size_t added = 0;
    ok = ok && node && images_rasterize_inline_svgs(
        &parser.document, &sheet, &images, &node, 1, budget, 128u * 1024u, &added)
        && added == 1;
    images_destroy(&images);
    stylesheet_destroy(&sheet);
    document_parser_abort(&parser);
    return ok && budget->current == baseline;
}

static bool test_inline_svg_preview_rasters_shared(Budget *budget)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0}.base{color:#ff0000}</style>"
        "<body><div class=base>"
        "<i id=a><svg width=16 height=16 viewBox='0 0 16 16'>"
        "<path fill=currentColor d='M0 0h16v16H0z'/></svg></i>"
        "<i id=b><svg width=16 height=16 viewBox='0 0 16 16'>"
        "<path fill=currentColor d='M0 0h16v16H0z'/></svg></i>"
        "<i id=c><svg width=16 height=16 viewBox='0 0 16 16'>"
        "<path fill=currentColor d='M0 8L8 0L16 8L8 16z'/></svg></i>"
        "<i id=d><svg width=12 height=12 viewBox='0 0 16 16'>"
        "<path fill=currentColor d='M0 8L8 0L16 8L8 16z'/></svg></i>"
        "</div></body>";
    size_t baseline = budget->current;
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    ImageResources preview = {0};
    bool ok = document_parse(&document, budget, html, sizeof(html) - 1, 17)
        && stylesheet_build(&stylesheet, budget, &document, 480);
    lxb_dom_node_t *root = ok ? lxb_dom_interface_node(document.html) : NULL;
    lxb_dom_node_t *nodes[4] = {NULL, NULL, NULL, NULL};
    static const char *const wrappers[4] = {"a", "b", "c", "d"};
    for (size_t i = 0; ok && i < 4; i++) {
        lxb_dom_node_t *wrapper = find_id(root, wrappers[i]);
        nodes[i] = wrapper == NULL ? NULL : wrapper->first_child;
        ok = nodes[i] != NULL;
    }
    /* The preview drew a and c; b is a's markup, d nothing it drew. */
    size_t added = 0;
    lxb_dom_node_t *drawn[2] = {nodes[0], nodes[2]};
    ok = ok && images_rasterize_inline_svgs(
            &document, &stylesheet, &preview, drawn, 2, budget,
            128u * 1024u, &added)
        && added == 2 && preview.stats.inline_svg_rasterized == 2;
    SvgRasterSnapshot expected[4];
    for (size_t i = 0; ok && i < 4; i++) {
        ImageResources fresh = {0};
        ok = images_load_external(
                &document, &stylesheet, &fresh, budget,
                "https://svg-refresh.test/", "https://svg-refresh.test/",
                NULL, 8, 64 * 1024, 32 * 1024, 64 * 1024, 1000, NULL, NULL)
            && svg_raster_snapshot(&fresh, nodes[i], &expected[i]);
        images_destroy(&fresh);
    }
    size_t preview_resident = budget->current;

    /* (a) The page shares a's and c's rasters (b aliases a) and draws only
       d; the pixels are a fresh decode's. */
    ImageResources page = {0};
    ok = ok && svg_preview_page_load(&document, &stylesheet, &page,
                                     &preview, budget)
        && page.count == 4
        && page.stats.inline_svg_preview_reused == 2
        && page.stats.inline_svg_rasterized == 1
        && page.stats.duplicate == 1
        && page.stats.decoded_bytes == 2u * 16u * 16u * 4u + 12u * 12u * 4u
        && svg_preview_shared(&page, nodes[0], &preview, nodes[0], 2)
        && svg_preview_shared(&page, nodes[2], &preview, nodes[2], 2);
    for (size_t i = 0; ok && i < 4; i++)
        ok = svg_raster_matches(&page, nodes[i], &expected[i]);

    /* (b) A mutation refresh reuses the shared rasters like plain ones. */
    size_t resident = budget->current;
    ok = ok && svg_refresh(&document, &stylesheet, &page, budget, nodes, 4)
        && page.stats.inline_svg_rasterized == 1
        && page.stats.inline_svg_refresh_reused == 3
        && budget->current == resident
        && svg_preview_shared(&page, nodes[0], &preview, nodes[0], 2)
        && svg_preview_shared(&page, nodes[2], &preview, nodes[2], 2);
    for (size_t i = 0; ok && i < 4; i++)
        ok = svg_raster_matches(&page, nodes[i], &expected[i]);

    /* (c) The preview goes first: the page keeps the pixels alone. */
    const BrowserSharedBody *a_body = ok
        ? images_find_node(&page, nodes[0])->pixel_body : NULL;
    images_destroy(&preview);
    ok = ok && a_body->references == 1;
    for (size_t i = 0; ok && i < 4; i++)
        ok = svg_raster_matches(&page, nodes[i], &expected[i]);
    images_destroy(&page);
    ok = ok && images_rasterize_inline_svgs(
            &document, &stylesheet, &preview, drawn, 2, budget,
            128u * 1024u, &added)
        && budget->current == preview_resident;

    /* (d) The page goes first (a cancelled load, or the next navigation):
       the preview's rasters are intact. */
    ok = ok && svg_preview_page_load(&document, &stylesheet, &page,
                                     &preview, budget)
        && page.stats.inline_svg_preview_reused == 2;
    images_destroy(&page);
    ok = ok && budget->current == preview_resident
        && svg_raster_matches(&preview, nodes[0], &expected[0])
        && svg_raster_matches(&preview, nodes[2], &expected[2])
        && images_find_node(&preview, nodes[0])->pixel_body->references == 1;

    /* (e) Under refusal at every allocation step the page either loads,
       sharing, or rolls back without a reference left behind. */
    bool loaded = false;
    for (size_t step = 0; ok && !loaded && step < 256; step++) {
        budget_inject_failure_after(budget, step);
        loaded = svg_preview_page_load(&document, &stylesheet, &page,
                                       &preview, budget);
        budget_clear_failure_injection(budget);
        for (size_t i = 0; ok && i < 4; i++) {
            const ImageResource *item = images_find_node(&page, nodes[i]);
            ok = item == NULL || item->pixels == NULL
                || svg_raster_matches(&page, nodes[i], &expected[i]);
        }
        images_destroy(&page);
        ok = ok && budget->current == preview_resident
            && images_find_node(&preview, nodes[0])->pixel_body->references
                   == 1
            && images_find_node(&preview, nodes[2])->pixel_body->references
                   == 1;
    }
    ok = ok && loaded;

    images_destroy(&preview);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    return ok && budget->current == baseline;
}

static bool test_inline_svg_refresh_shares_style_memos(Budget *budget)
{
    char html[8192];
    size_t used = (size_t) snprintf(html, sizeof(html),
        "<!doctype html><style>:root{--tone:#ff0000}"
        ".base{color:var(--tone)}.blue{--tone:#0000ff}");
    for (size_t i = 0; i < 64; i++) {
        int written = snprintf(html + used, sizeof(html) - used,
                               ".unused%zu{padding:1px}", i);
        if (written < 0 || (size_t) written >= sizeof(html) - used) return false;
        used += (size_t) written;
    }
    int written = snprintf(html + used, sizeof(html) - used,
        "</style><body><div id=bar class=base>"
        "<svg id=a width=8 height=8><path fill=currentColor d='M0 0h8v8H0z'/></svg>"
        "<svg id=b width=8 height=8><path fill=currentColor d='M0 0h8v8H0z'/></svg>"
        "</div><div class='base blue'>"
        "<svg id=c width=8 height=8><path fill=currentColor d='M0 0h8v8H0z'/></svg>"
        "</div></body>");
    if (written < 0 || (size_t) written >= sizeof(html) - used) return false;
    used += (size_t) written;
    size_t baseline = budget->current;
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    ImageResources images = {0};
    bool ok = document_parse(&document, budget, html, used, 17)
        && stylesheet_build(&stylesheet, budget, &document, 480)
        && images_load_external(&document, &stylesheet, &images, budget,
            "https://svg-refresh.test/", "https://svg-refresh.test/", NULL,
            8, 64 * 1024, 32 * 1024, 64 * 1024, 1000, NULL, NULL);
    lxb_dom_node_t *root = ok ? lxb_dom_interface_node(document.html) : NULL;
    lxb_dom_node_t *bar = root == NULL ? NULL : find_id(root, "bar");
    lxb_dom_node_t *nodes[3] = {
        root == NULL ? NULL : find_id(root, "a"),
        root == NULL ? NULL : find_id(root, "b"),
        root == NULL ? NULL : find_id(root, "c")
    };
    size_t ancestor_hits = images.stats.node_style_cache_hits;
    ok = ok && stylesheet.count >= 64 && bar != NULL
        && nodes[0] != NULL && nodes[1] != NULL && nodes[2] != NULL
        && svg_refresh(&document, &stylesheet, &images, budget, nodes, 3)
        && images.stats.node_style_cache_hits >= ancestor_hits + 5u
        && svg_pixel_is(&images, nodes[0], 255, 0)
        && svg_pixel_is(&images, nodes[2], 0, 255);
    /* A new batch must observe changed inherited variables, not retain the
       prior batch's memoized red value. */
    ok = ok && lxb_dom_element_set_attribute(lxb_dom_interface_element(bar),
            (const lxb_char_t *) "class", 5,
            (const lxb_char_t *) "base blue", 9) != NULL
        && svg_refresh(&document, &stylesheet, &images, budget, nodes, 3)
        && svg_pixel_is(&images, nodes[0], 0, 255)
        && svg_fresh_matches(&document, &stylesheet, &images, budget, nodes, 3);
    size_t resident = budget->current;
    SvgRasterSnapshot snapshots[3];
    for (size_t i = 0; ok && i < 3; i++)
        ok = svg_raster_snapshot(&images, nodes[i], &snapshots[i]);
    /* Memo admission is optional, and any later refusal rolls the image
       transaction back without retaining either memo or partial resources. */
    for (size_t step = 0; ok && step < 32; step++) {
        budget_inject_failure_after(budget, step);
        (void) svg_refresh(&document, &stylesheet, &images, budget, nodes, 3);
        budget_clear_failure_injection(budget);
        ok = budget->current == resident;
        for (size_t i = 0; ok && i < 3; i++)
            ok = svg_raster_matches(&images, nodes[i], &snapshots[i]);
    }
    if (!ok) fprintf(stderr, "SVG refresh ancestor hits before=%zu after=%zu\n",
                    ancestor_hits, images.stats.node_style_cache_hits);
    images_destroy(&images);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    return ok && budget->current == baseline;
}

static bool test_inline_svg_discovery_is_atomic(Budget *budget)
{
    char html[8192];
    size_t used = (size_t) snprintf(html, sizeof(html),
        "<!doctype html><style>body{color:#ff0000}</style><body>"
        "<svg id=icon width=8 height=8>");
    for (size_t i = 0; i < 32; i++) {
        int written = snprintf(html + used, sizeof(html) - used,
            "<g><path fill=currentColor d='M0 0h8v8H0z'/></g>");
        if (written < 0 || (size_t) written >= sizeof(html) - used) return false;
        used += (size_t) written;
    }
    int written = snprintf(html + used, sizeof(html) - used,
        "</svg><svg id=next width=8 height=8>"
        "<path fill='#0000ff' d='M0 0h8v8H0z'/></svg></body>");
    if (written < 0 || (size_t) written >= sizeof(html) - used) return false;
    used += (size_t) written;
    size_t baseline = budget->current;
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    ImageResources images = {0};
    bool ok = document_parse(&document, budget, html, used, 17)
        && stylesheet_build(&stylesheet, budget, &document, 480)
        && images_load_external(&document, &stylesheet, &images, budget,
            "https://svg-refresh.test/", "https://svg-refresh.test/", NULL,
            8, 64 * 1024, 32 * 1024, 64 * 1024, 1000, NULL, NULL);
    lxb_dom_node_t *root = ok ? lxb_dom_interface_node(document.html) : NULL;
    lxb_dom_node_t *icon = root == NULL ? NULL : find_id(root, "icon");
    lxb_dom_node_t *next = root == NULL ? NULL : find_id(root, "next");
    /* The serializer owns the SVG descendant cascade. Discovery must visit
       only html, body and the two atomic roots, even when the pseudo-image
       prefilter returns early. The following sibling must still be loaded. */
    ok = ok && images.stats.discovery_prefilter_checks == 4u
        && images.stats.discovery_prefilter_skips == 4u
        && images.count == 2u
        && svg_pixel_is(&images, icon, 255, 0)
        && svg_pixel_is(&images, next, 0, 255);
    SvgRasterSnapshot expected;
    ok = ok && svg_raster_snapshot(&images, icon, &expected)
        && svg_refresh(&document, &stylesheet, &images, budget, &icon, 1u)
        && svg_raster_matches(&images, icon, &expected);
    images_destroy(&images);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    return ok && budget->current == baseline;
}

static bool test_inline_svg_refresh_reuses_unchanged_rasters(Budget *budget)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0}"
        ".base{color:#ff0000}.base.tint{color:#0000ff}</style><body>"
        "<div id=bar class=base>"
        "<i id=a><svg width=16 height=16 viewBox='0 0 16 16'>"
        "<path fill=currentColor d='M0 0h16v16H0z'/></svg></i>"
        "<i id=b><svg width=16 height=16 viewBox='0 0 16 16'>"
        "<path fill=currentColor d='M0 0h16v16H0z'/></svg></i>"
        "<i id=c><svg width=16 height=16 viewBox='0 0 16 16'>"
        "<path fill=currentColor d='M0 8L8 0L16 8L8 16z'/></svg></i>"
        "</div><div class=base>"
        "<i id=keep><svg width=16 height=16 viewBox='0 0 16 16'>"
        "<path fill=currentColor d='M0 8L8 0L16 8L8 16z'/></svg></i>"
        "</div></body>";
    size_t baseline = budget->current;
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    ImageResources images = {0};
    bool ok = document_parse(&document, budget, html, sizeof(html) - 1, 17)
        && stylesheet_build(&stylesheet, budget, &document, 480)
        && images_load_external(
            &document, &stylesheet, &images, budget,
            "https://svg-refresh.test/", "https://svg-refresh.test/", NULL,
            8, 64 * 1024, 32 * 1024, 64 * 1024, 1000, NULL, NULL);
    lxb_dom_node_t *root = ok ? lxb_dom_interface_node(document.html) : NULL;
    lxb_dom_node_t *bar = ok ? find_id(root, "bar") : NULL;
    /* The serialized markup carries every attribute, so the identical
       icons are told apart by their wrappers rather than an id. */
    lxb_dom_node_t *nodes[3] = {NULL, NULL, NULL};
    static const char *const wrappers[3] = {"a", "b", "c"};
    for (size_t i = 0; ok && i < 3; i++) {
        lxb_dom_node_t *wrapper = find_id(root, wrappers[i]);
        nodes[i] = wrapper == NULL ? NULL : wrapper->first_child;
    }
    lxb_dom_node_t *keep_wrapper = ok ? find_id(root, "keep") : NULL;
    lxb_dom_node_t *keep = keep_wrapper == NULL
        ? NULL : keep_wrapper->first_child;
    SvgRasterSnapshot before[3];
    SvgRasterSnapshot kept;
    /* a and b share one raster; c and the untouched keep share another. */
    ok = ok && bar != NULL && nodes[0] != NULL && nodes[1] != NULL
        && nodes[2] != NULL && keep != NULL
        && images.stats.inline_svg_rasterized == 2
        && svg_raster_snapshot(&images, nodes[0], &before[0])
        && svg_raster_snapshot(&images, nodes[1], &before[1])
        && svg_raster_snapshot(&images, nodes[2], &before[2])
        && svg_raster_snapshot(&images, keep, &kept)
        && svg_pixel_is(&images, nodes[0], 255, 0);
    size_t decoded = images.stats.decoded_bytes;
    size_t attempted = images.stats.attempted;
    size_t resident = budget->current;

    /* (a) An unchanged refresh reuses both rasters, repeatedly, without
       drifting the decoded total, the attempt count or the allocator. */
    for (int round = 0; ok && round < 12; round++) {
        size_t reused = images.stats.inline_svg_refresh_reused;
        ok = svg_refresh(&document, &stylesheet, &images, budget, nodes, 3)
            && images.stats.inline_svg_rasterized == 2
            && images.stats.inline_svg_refresh_reused == reused + 2
            && images.stats.decoded_bytes == decoded
            && images.stats.attempted == attempted
            && budget->current == resident && images.count == 4;
        for (size_t i = 0; ok && i < 3; i++) {
            ok = svg_raster_matches(&images, nodes[i], &before[i]);
        }
        ok = ok && svg_raster_matches(&images, keep, &kept);
    }
    /* c borrowed from the retained keep, so keep still owns its raster and
       c is an alias; the retiring a/b raster moved into the new table. */
    const ImageResource *c = ok ? images_find_node(&images, nodes[2]) : NULL;
    const ImageResource *k = ok ? images_find_node(&images, keep) : NULL;
    const ImageResource *a = ok ? images_find_node(&images, nodes[0]) : NULL;
    const ImageResource *b = ok ? images_find_node(&images, nodes[1]) : NULL;
    ok = ok && c != NULL && k != NULL && a != NULL && b != NULL
        && c->pixels == k->pixels && k->owns_pixels && !c->owns_pixels
        && a->pixels == b->pixels && a->owns_pixels != b->owns_pixels
        && !a->borrows_previous && !b->borrows_previous
        && !c->borrows_previous;
    /* (c) Reused rasters equal a from-scratch decode byte for byte. */
    ok = ok && svg_fresh_matches(
        &document, &stylesheet, &images, budget, nodes, 3);

    /* A refused refresh leaves the committed table and its ownership
       intact at every allocation step, including after borrowing. */
    for (size_t step = 0; ok && step < 64; step++) {
        size_t reused = images.stats.inline_svg_refresh_reused;
        budget_inject_failure_after(budget, step);
        bool refreshed = svg_refresh(
            &document, &stylesheet, &images, budget, nodes, 3);
        budget_clear_failure_injection(budget);
        ok = budget->current == resident && images.count == 4
            && images.stats.decoded_bytes == decoded
            && images.stats.inline_svg_rasterized == 2;
        for (size_t i = 0; ok && i < 3; i++) {
            ok = svg_raster_matches(&images, nodes[i], &before[i]);
        }
        if (refreshed) {
            ok = ok && images.stats.inline_svg_refresh_reused == reused + 2;
            break;
        }
    }

    /* (b) An ancestor colour change reaches currentColor: both rasters in
       the bar are decoded again, the retained keep is untouched. */
    ok = ok && lxb_dom_element_set_attribute(
            lxb_dom_interface_element(bar), (const lxb_char_t *) "class", 5,
            (const lxb_char_t *) "base tint", 9) != NULL
        && svg_refresh(&document, &stylesheet, &images, budget, nodes, 3)
        && images.stats.inline_svg_rasterized == 4
        && images.stats.decoded_bytes == decoded + 16u * 16u * 4u
        && svg_pixel_is(&images, nodes[0], 0, 255)
        && svg_pixel_is(&images, nodes[2], 0, 255)
        && svg_pixel_is(&images, keep, 255, 0)
        && svg_raster_matches(&images, keep, &kept)
        && svg_fresh_matches(
            &document, &stylesheet, &images, budget, nodes, 3);

    /* A size change is a different raster too; the unchanged a/b raster
       is still reused alongside it. */
    size_t rasterized = images.stats.inline_svg_rasterized;
    size_t reused = images.stats.inline_svg_refresh_reused;
    ok = ok && lxb_dom_element_set_attribute(
            lxb_dom_interface_element(nodes[2]),
            (const lxb_char_t *) "width", 5, (const lxb_char_t *) "24", 2)
            != NULL
        && lxb_dom_element_set_attribute(
            lxb_dom_interface_element(nodes[2]),
            (const lxb_char_t *) "height", 6, (const lxb_char_t *) "24", 2)
            != NULL
        && svg_refresh(&document, &stylesheet, &images, budget, nodes, 3)
        && images.stats.inline_svg_rasterized == rasterized + 1
        && images.stats.inline_svg_refresh_reused == reused + 1
        && images_find_node(&images, nodes[2]) != NULL
        && images_find_node(&images, nodes[2])->width == 24
        && images_find_node(&images, nodes[2])->height == 24
        && svg_fresh_matches(
            &document, &stylesheet, &images, budget, nodes, 3);

    images_destroy(&images);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    return ok && budget->current == baseline;
}

static bool image_rebuild_near_budget_load(
    PocDocument *document, Stylesheet *stylesheet, ImageResources *images,
    Budget *budget)
{
    return images_load_external(
        document, stylesheet, images, budget,
        "https://image-rebuild.test/", "https://image-rebuild.test/", NULL,
        16, 64 * 1024, 32 * 1024, 1024 * 1024, 1000, NULL, NULL);
}

static bool image_rebuild_near_budget_rebuild(
    PocDocument *document, Stylesheet *stylesheet, ImageResources *images,
    Budget *budget)
{
    return images_rebuild_external_reusing_rasters(
        document, stylesheet, images, budget,
        "https://image-rebuild.test/", "https://image-rebuild.test/", NULL,
        16, 64 * 1024, 32 * 1024, 1024 * 1024, 1000, NULL, NULL, NULL,
        NULL, 480, NULL, 0);
}

/* The image-only rebuild keeps the outgoing table alive so unchanged SVG
   rasters can move into the new one. Everything else in the outgoing table
   (images the rebuild decodes again: here SVG rasters whose markup outweighs
   them, so they keep no markup) has to be released before the load, or a
   page whose images only just fit could not be rebuilt at all: both decodes
   of every image would be resident at once, where the destroy-first rebuild
   needed room for one. */
static bool test_image_rebuild_near_budget_releases_unlent_images(
    Budget *budget)
{
    static char html[65536];
    char padding[8400];
    memset(padding, 'x', sizeof(padding) - 1u);
    padding[sizeof(padding) - 1u] = '\0';
    int used = snprintf(html, sizeof(html),
        "<!doctype html><style>body{margin:0}img{display:block}</style>"
        "<body><svg id=icon width=16 height=16 viewBox='0 0 16 16'>"
        "<path fill='#00ff00' d='M0 0h16v16H0z'/></svg>");
    static const char *const fills[] = {
        "d02040", "20d040", "2040d0", "d0d020", "20d0d0", "d020d0"
    };
    for (size_t i = 0; used > 0 && i < 6; i++) {
        used += snprintf(html + used, sizeof(html) - (size_t) used,
            "<img width=64 height=64 src=\"data:image/svg+xml,"
            "%%3csvg%%20xmlns='http://www.w3.org/2000/svg'%%20width='64'"
            "%%20height='64'%%3e%%3cdesc%%3e%s%%3c/desc%%3e"
            "%%3cpath%%20fill='%%23%s'"
            "%%20d='M0%%200h64v64H0z'/%%3e%%3c/svg%%3e\">", padding,
            fills[i]);
    }
    size_t baseline = budget->current;
    size_t limit = budget->limit;
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    ImageResources images = {0};
    bool ok = used > 0 && (size_t) used < sizeof(html)
        && document_parse(&document, budget, html, (size_t) used, 17)
        && stylesheet_build(&stylesheet, budget, &document, 480);
    /* What a destroy-first rebuild needs: a fresh load's peak. */
    size_t base = budget->current;
    budget->peak = base;
    ok = ok && image_rebuild_near_budget_load(
        &document, &stylesheet, &images, budget);
    size_t fresh_peak = budget->peak;
    size_t loaded = images.stats.loaded;
    ok = ok && images.count == 7 && loaded == 7
        && images.stats.inline_svg_rasterized == 1
        && images.stats.decoded_bytes >= 6u * 64u * 64u * 4u;
    size_t resident = budget->current;
    lxb_dom_node_t *icon = ok ? find_id(
        lxb_dom_interface_node(document.html), "icon") : NULL;
    const ImageResource *icon_image =
        icon == NULL ? NULL : images_find_node(&images, icon);
    const unsigned char *icon_pixels =
        icon_image == NULL ? NULL : icon_image->pixels;
    ok = ok && icon_pixels != NULL;

    /* Room for the page and one decode of its images, not two. */
    budget->limit = fresh_peak + 16u * 1024u;
    ok = ok && budget->limit < resident + (fresh_peak - base)
        && image_rebuild_near_budget_rebuild(
            &document, &stylesheet, &images, budget);
    icon_image = icon == NULL ? NULL : images_find_node(&images, icon);
    bool near_ok = ok && images.count == 7 && images.stats.loaded == loaded
        && images.stats.failed == 0
        && images.stats.inline_svg_refresh_reused == 1
        && images.stats.inline_svg_rasterized == 0
        && icon_image != NULL && icon_image->pixels == icon_pixels
        && budget->current == resident;
    if (!near_ok) {
        fprintf(stderr, "near-budget image rebuild: ok=%d count=%zu "
                "loaded=%zu/%zu failed=%zu svg=%zu/%zu current=%zu "
                "resident=%zu limit=%zu fresh-peak=%zu\n", (int) ok,
                images.count, images.stats.loaded, loaded,
                images.stats.failed, images.stats.inline_svg_refresh_reused,
                images.stats.inline_svg_rasterized, budget->current,
                resident, budget->limit, fresh_peak);
    }
    budget->limit = limit;
    ok = near_ok;

    /* With room to spare the raster is still taken over, repeatedly, and
       the rebuild peaks where a fresh load did, give or take the kept
       raster and the outgoing entry array. */
    for (int round = 0; ok && round < 3; round++) {
        budget->peak = budget->current;
        ok = image_rebuild_near_budget_rebuild(
                &document, &stylesheet, &images, budget)
            && budget->peak <= fresh_peak + 4u * 1024u
            && images.count == 7 && images.stats.loaded == loaded
            && images.stats.inline_svg_refresh_reused == 1
            && images.stats.inline_svg_rasterized == 0
            && images_find_node(&images, icon) != NULL
            && images_find_node(&images, icon)->pixels == icon_pixels
            && budget->current == resident;
        if (getenv("TILEFINCH_TEST_VERBOSE") != NULL || !ok) {
            fprintf(stderr, "image rebuild peak: rebuild=%zu fresh=%zu "
                    "resident=%zu base=%zu\n", budget->peak, fresh_peak,
                    resident, base);
        }
    }
    images_destroy(&images);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    return ok && budget->current == baseline;
}

static bool svg_presentation_step(NavigationSession *navigation,
                                  const char *script)
{
    return script_runtime_evaluate_diagnostic(
               navigation->page.runtime, script, "<svg-presentation>",
               &navigation->page.script_result)
        && script_runtime_consume_relayout(navigation->page.runtime)
        && navigation_relayout(navigation);
}

static bool svg_presentation_open(NavigationSession *navigation,
                                  Budget *budget, const char *html)
{
    if (!navigation_init(navigation, budget, 2)) return false;
    navigation_enable_scripts(navigation, 3 * MIB, 1000);
    navigation_enable_external_resources(
        navigation, 2, 32 * 1024, 32 * 1024,
        8, 64 * 1024, 32 * 1024, 64 * 1024, 1000);
    uint64_t generation = navigation_begin(navigation);
    return navigation_commit_html(
        navigation, generation, "https://svg-presentation.test/", html,
        strlen(html), 480, NULL, NULL, true);
}

/* A selected refresh and the following layout share one invalidated cascade:
   changing the deepest host must not re-resolve every unchanged ancestor for
   every icon. Root defaults and inherited variables still match a complete
   authoritative discovery, including hidden/revealed resources. */
static bool test_inline_svg_refresh_reuses_layout_ancestry(Budget *budget)
{
    char html[8192];
    size_t used = (size_t) snprintf(html, sizeof(html),
        "<!doctype html><style>:root{--ink:red}.tone{color:var(--ink)}"
        ".blue{--ink:blue}.hidden{display:none}");
    for (size_t i = 0; i < 64; i++)
        used += (size_t) snprintf(html + used, sizeof(html) - used,
                                 ".unused%zu{padding:1px}", i);
    used += (size_t) snprintf(html + used, sizeof(html) - used, "</style><body>");
    /* The production owner only retains styles on documents of >=256 nodes. */
    for (size_t i = 0; i < 260; i++)
        used += (size_t) snprintf(html + used, sizeof(html) - used, "<i></i>");
    for (size_t i = 0; i < 16; i++)
        used += (size_t) snprintf(html + used, sizeof(html) - used, "<div>");
    used += (size_t) snprintf(html + used, sizeof(html) - used,
        "<div id=host class=tone>"
        "<svg id=a width=8 height=8><path fill=currentColor d='M0 0h8v8H0z'/></svg>"
        "<svg id=b width=8 height=8><path fill=currentColor d='M0 0h8v8H0z'/></svg>"
        "<svg id=c width=8 height=8><path fill=currentColor d='M0 0h8v8H0z'/></svg>"
        "</div>");
    size_t baseline = budget->current;
    static NavigationSession navigation;
    bool ready = svg_presentation_open(&navigation, budget, html);
    lxb_dom_node_t *root = ready
        ? lxb_dom_interface_node(navigation.page.document.html) : NULL;
    lxb_dom_node_t *icons[3] = {
        root == NULL ? NULL : find_id(root, "a"),
        root == NULL ? NULL : find_id(root, "b"),
        root == NULL ? NULL : find_id(root, "c")
    };
    size_t hits = navigation.page.images.stats.node_style_cache_hits;
    bool ok = ready && icons[0] != NULL && icons[1] != NULL && icons[2] != NULL
        && svg_presentation_step(&navigation,
            "document.getElementById('host').classList.add('blue')")
        && navigation.page.images.stats.node_style_cache_hits >= hits + 32u
        && svg_pixel_is(&navigation.page.images, icons[0], 0, 255)
        && svg_fresh_matches(&navigation.page.document,
            &navigation.page.stylesheet, &navigation.page.images, budget, icons, 3);
    SvgRasterSnapshot snapshots[3];
    for (size_t i = 0; ok && i < 3; i++)
        ok = svg_raster_snapshot(&navigation.page.images, icons[i], &snapshots[i]);
    size_t resident = budget->current;
    for (size_t step = 0; ok && step < 32; step++) {
        budget_inject_failure_after(budget, step);
        (void) images_refresh_external_nodes_reusing_layout_styles(
            &navigation.page.document, &navigation.page.stylesheet,
            &navigation.page.images, icons, 3, budget,
            "https://svg-presentation.test/", "https://svg-presentation.test/", NULL,
            8, 64 * 1024, 32 * 1024, 64 * 1024, 1000, NULL, NULL,
            navigation.page.layout_reuse, navigation.fonts,
            navigation.viewport.css_width);
        budget_clear_failure_injection(budget);
        ok = budget->current == resident;
        for (size_t i = 0; ok && i < 3; i++)
            ok = svg_raster_matches(&navigation.page.images, icons[i], &snapshots[i]);
    }
    ok = ok && svg_presentation_step(&navigation,
        "document.getElementById('host').classList.add('hidden')")
        && images_find_node(&navigation.page.images, icons[0]) == NULL
        && svg_presentation_step(&navigation,
            "document.getElementById('host').classList.remove('hidden');"
            "document.getElementById('host').classList.remove('blue')")
        && svg_pixel_is(&navigation.page.images, icons[0], 255, 0)
        && svg_fresh_matches(&navigation.page.document,
            &navigation.page.stylesheet, &navigation.page.images, budget, icons, 3);
    if (!ok) fprintf(stderr, "SVG layout ancestry reuse hits=%zu delta=%zu\n",
        navigation.page.images.stats.node_style_cache_hits,
        navigation.page.images.stats.node_style_cache_hits - hits);
    navigation_destroy(&navigation);
    return ok && budget->current == baseline;
}

static uint32_t late_init_text_color(const LayoutDocument *layout,
                                     const char *text);

static bool test_unobserved_data_attribute_style_reuse(Budget *budget)
{
    char html[16384];
    size_t used = (size_t) snprintf(html, sizeof(html),
        "<!doctype html><style>p{color:red}"
        "[data-color] p{color:blue}"
        "[data-a-very-long-attribute-name-beyond-journal] p{color:green}"
        "[data-theme]{--tone:blue}#custom{color:var(--tone,red)}"
        "#label{display:inline-block}#label:before{content:attr(data-label)}"
        "</style><body><span id=label data-label=OLD></span>"
        "<p id=custom>CUSTOM</p>");
    for (size_t i = 0; i < 200; ++i) {
        int n = snprintf(html + used, sizeof(html) - used, "<p>UNCHANGED</p>");
        if (n <= 0 || (size_t) n >= sizeof(html) - used) return false;
        used += (size_t) n;
    }
    size_t baseline = budget->current;
    static NavigationSession navigation;
    bool ok = svg_presentation_open(&navigation, budget, html)
        && svg_presentation_step(&navigation,
            "document.documentElement.setAttribute('data-warm','1')");
    LayoutReuseStats before = {0}, after = {0};
    lxb_dom_node_t *label = ok ? find_id(
        lxb_dom_interface_node(navigation.page.document.html), "label") : NULL;
    const LayoutNodeBox *box = label == NULL ? NULL
        : layout_box_for_node(&navigation.page.layout, label);
    int label_width = box == NULL ? -1 : box->width;
    layout_reuse_cache_stats(navigation.page.layout_reuse, &before);
    ok = ok && svg_presentation_step(&navigation,
        "document.documentElement.setAttribute('data-progress','1')");
    layout_reuse_cache_stats(navigation.page.layout_reuse, &after);
    if (ok && after.style_misses - before.style_misses > 8u) {
        fprintf(stderr, "unobserved data attribute style misses=%zu\n",
                after.style_misses - before.style_misses);
        ok = false;
    }
    ok = ok && svg_presentation_step(&navigation,
        "document.getElementById('label').setAttribute('data-label','NEW CONTENT')")
        && command_x(&navigation.page.layout, "NEW") >= 0
        && command_x(&navigation.page.layout, "CONTENT") >= 0;
    box = label == NULL ? NULL : layout_box_for_node(&navigation.page.layout, label);
    ok = ok && box != NULL && label_width > 0 && box->width > label_width
        && svg_presentation_step(&navigation,
            "document.documentElement.setAttribute('data-theme','yes')")
        && late_init_text_color(&navigation.page.layout, "CUSTOM") == 0x0000ff
        && svg_presentation_step(&navigation,
            "document.documentElement.setAttribute('data-color','yes')")
        && late_init_text_color(&navigation.page.layout, "UNCHANGED") == 0x0000ff
        && svg_presentation_step(&navigation,
            "document.documentElement.setAttribute('data-a-very-long-attribute-name-beyond-journal','yes')")
        && late_init_text_color(&navigation.page.layout, "UNCHANGED") == 0x008000;
    if (!ok) {
        fprintf(stderr, "data style reuse: misses=%zu new=%d color=%x error=%s\n",
                after.style_misses - before.style_misses,
                command_x(&navigation.page.layout, "CONTENT"),
                late_init_text_color(&navigation.page.layout, "UNCHANGED"),
                navigation.last_error);
    }
    navigation_destroy(&navigation);
    return ok && budget->current == baseline;
}

typedef struct {
    DrawCommand *commands;
    char *text;
    size_t count;
} DataAttributeLayoutSnapshot;

static bool data_attribute_snapshot(const LayoutDocument *layout,
                                    DataAttributeLayoutSnapshot *snapshot)
{
    size_t text_bytes = 0;
    for (size_t i = 0; i < layout->count; i++)
        text_bytes += layout->commands[i].text_length;
    snapshot->commands = malloc((layout->count + 1u) * sizeof(DrawCommand));
    snapshot->text = malloc(text_bytes + 1u);
    snapshot->count = layout->count;
    if (snapshot->commands == NULL || snapshot->text == NULL) return false;
    size_t used = 0;
    for (size_t i = 0; i < layout->count; i++) {
        snapshot->commands[i] = layout->commands[i];
        if (layout->commands[i].text_length != 0)
            memcpy(snapshot->text + used, layout->commands[i].text,
                   layout->commands[i].text_length);
        used += layout->commands[i].text_length;
    }
    return true;
}

/* The retained cascade after `script` must paint exactly what a cascade
   resolved from scratch over the same DOM paints. */
static bool data_attribute_step_matches_full(NavigationSession *navigation,
                                             const char *script,
                                             LayoutReuseStats *stats)
{
    if (!svg_presentation_step(navigation, script)) {
        fprintf(stderr, "data attribute step failed: %s: %s\n", script,
                navigation->last_error);
        return false;
    }
    if (stats != NULL)
        layout_reuse_cache_stats(navigation->page.layout_reuse, stats);
    DataAttributeLayoutSnapshot retained = {0};
    bool ok = data_attribute_snapshot(&navigation->page.layout, &retained);
    layout_reuse_cache_reset(navigation->page.layout_reuse);
    ok = ok && navigation_relayout(navigation);
    const LayoutDocument *full = &navigation->page.layout;
    if (ok && full->count != retained.count) {
        fprintf(stderr, "data attribute %s: commands %zu retained, %zu full\n",
                script, retained.count, full->count);
        ok = false;
    }
    size_t text_at = 0;
    for (size_t i = 0; ok && i < full->count; i++) {
        const DrawCommand *x = &retained.commands[i], *y = &full->commands[i];
        if (x->type != y->type || x->x != y->x || x->y != y->y
            || x->width != y->width || x->height != y->height
            || x->color != y->color || x->text_length != y->text_length
            || (y->text_length != 0 && memcmp(
                    retained.text + text_at, y->text, y->text_length) != 0)) {
            fprintf(stderr, "data attribute %s: command %zu retained "
                    "%d,%d %dx%d #%06x '%.*s', full %d,%d %dx%d #%06x "
                    "'%.*s'\n", script, i, x->x, x->y, x->width, x->height,
                    (unsigned) x->color, (int) x->text_length,
                    retained.text + text_at, y->x, y->y, y->width, y->height,
                    (unsigned) y->color, (int) y->text_length,
                    y->text == NULL ? "" : y->text);
            ok = false;
        }
        text_at += x->text_length;
    }
    free(retained.commands);
    free(retained.text);
    return ok;
}

/* Selector sources beyond the author <style>s -- shadow-tree <style>s,
   adopted constructed sheets, nesting, functional pseudo-classes and
   generated attr() content -- must all keep data-* reuse exact. */
static bool test_data_attribute_reuse_matches_full_cascade(Budget *budget)
{
    char html[16384];
    size_t used = (size_t) snprintf(html, sizeof(html),
        "<!doctype html><style>p{color:red;margin:0}"
        ".nest{&[data-nest] .nt{color:blue}}"
        ":is(#isbox[data-is]) .ist{color:blue}"
        ":where(#wh[data-wh]) .wht{color:blue}"
        "#nt:not([data-not]) .ntt{color:blue}"
        "#hs:has(>[data-has]) .hst{color:blue}"
        "#gen{display:inline-block}"
        "#gen::before{content:\"[\" attr(data-g) \"]\"}"
        ".data-\\[state\\=open\\]\\:blk[data-state=open]{display:block}"
        "x-host{display:block}"
        "</style><body>"
        "<div id=nest class=nest><p class=nt>NEST</p></div>"
        "<div id=isbox><p class=ist>IST</p></div>"
        "<div id=wh><p class=wht>WHT</p></div>"
        "<div id=nt><p class=ntt>NTT</p></div>"
        "<div id=hs><span id=hskid></span><p class=hst>HST</p></div>"
        "<span id=gen data-g=a></span>"
        "<x-host id=host><p id=light class=light>LIGHT</p></x-host>"
        "<div id=adopt><p class=adt>ADT</p></div>");
    for (size_t i = 0; i < 150; ++i) {
        int n = snprintf(html + used, sizeof(html) - used, "<p>FILLER</p>");
        if (n <= 0 || (size_t) n >= sizeof(html) - used) return false;
        used += (size_t) n;
    }
    size_t baseline = budget->current;
    static NavigationSession navigation;
    bool ok = svg_presentation_open(&navigation, budget, html)
        && data_attribute_step_matches_full(&navigation,
            "const host=document.getElementById('host');"
            "const root=host.attachShadow({mode:'open'});"
            "root.innerHTML='<style>:host([data-state=open]) .sh{color:blue}"
            "#inner[data-in] .si{color:blue}::slotted([data-sl]){color:blue}"
            "</style><div id=inner><p class=sh>SHOST</p><p class=si>SIN</p>"
            "<slot></slot></div>';"
            "const sheet=new CSSStyleSheet();"
            "sheet.replaceSync('#adopt[data-ad] .adt{color:blue}');"
            "document.adoptedStyleSheets=[sheet]", NULL);
    static const struct {
        const char *script;
        const char *text;
        uint32_t color;
    } steps[] = {
        {"document.getElementById('nest').setAttribute('data-nest','')",
         "NEST", 0x0000ff},
        {"document.getElementById('isbox').dataset.is='1'", "IST", 0x0000ff},
        {"document.getElementById('wh').setAttribute('data-wh','1')",
         "WHT", 0x0000ff},
        {"document.getElementById('nt').setAttribute('data-not','1')",
         "NTT", 0xff0000},
        {"document.getElementById('hskid').setAttribute('data-has','1')",
         "HST", 0x0000ff},
        {"document.getElementById('host').shadowRoot.getElementById('inner')"
         ".setAttribute('data-in','1')", "SIN", 0x0000ff},
        {"document.getElementById('adopt').setAttribute('data-ad','1')",
         "ADT", 0x0000ff},
        /* Neither :host() nor ::slotted() matches natively; the retained and
           full cascades must still agree. */
        {"document.getElementById('host').setAttribute('data-state','open')",
         "SHOST", UINT32_MAX},
        {"document.getElementById('light').setAttribute('data-sl','1')",
         "LIGHT", UINT32_MAX},
        {"document.getElementById('gen').setAttribute('data-g','NEWER TEXT')",
         "TEXT]", UINT32_MAX},
    };
    for (size_t i = 0; ok && i < sizeof(steps) / sizeof(steps[0]); i++) {
        ok = data_attribute_step_matches_full(
            &navigation, steps[i].script, NULL);
        uint32_t color = late_init_text_color(
            &navigation.page.layout, steps[i].text);
        if (ok && (color == UINT32_MAX
                   || (steps[i].color != UINT32_MAX
                       && color != steps[i].color))) {
            fprintf(stderr, "data attribute %s: %s color %06x\n",
                    steps[i].script, steps[i].text, (unsigned) color);
            ok = false;
        }
    }
    /* An escaped class name is not an attribute selector: an unobserved
       attribute still keeps the retained cascade. */
    LayoutReuseStats before = {0}, after = {0};
    ok = ok && svg_presentation_step(&navigation,
        "document.documentElement.setAttribute('data-warm','1')");
    layout_reuse_cache_stats(navigation.page.layout_reuse, &before);
    ok = ok && data_attribute_step_matches_full(&navigation,
        "document.documentElement.setAttribute('data-progress','1')", &after);
    if (ok && after.style_misses - before.style_misses > 8u) {
        fprintf(stderr, "unobserved data attribute beside escaped class: "
                "style misses=%zu\n", after.style_misses - before.style_misses);
        ok = false;
    }
    navigation_destroy(&navigation);
    return ok && budget->current == baseline;
}

/* A class, id or inline-style change that alters only what an inline SVG
   resolves (an ancestor's colour, a custom property feeding it, a
   presentation property inside it, its size) must refresh that raster.
   One that cannot must not re-rasterize, and a page without inline SVG
   rasters must not refresh images at all. */
static bool test_inline_svg_presentation_mutations_refresh(Budget *budget)
{
#define ICON "<svg width=8 height=8 viewBox='0 0 8 8'>" \
             "<path fill=currentColor d='M0 0h8v8H0z'/></svg>"
    static const char html[] =
        "<!doctype html><style>html,body{margin:0}:root{--ic:#ff0000}"
        ".host{color:#ff0000}.tint{color:#0000ff}.var{color:var(--ic)}"
        ".theme{--ic:#0000ff}.sz{width:8px;height:8px}"
        ".big .sz{width:16px;height:16px}"
        ".blue{fill:#0000ff}.same{color:#ff0000}.pad{padding-left:1px}"
        "</style><body>"
        "<div id=a class=host>" ICON "</div>"
        "<div id=b class=host>" ICON "</div>"
        "<div id=c class=var>" ICON "</div>"
        "<div id=d class=var>" ICON "</div>"
        "<div id=e class=host><svg class=sz viewBox='0 0 8 8'>"
        "<path fill=currentColor d='M0 0h8v8H0z'/></svg></div>"
        "<div id=f class=host><svg width=8 height=8 viewBox='0 0 8 8'>"
        "<path id=fp fill=currentColor d='M0 0h8v8H0z'/></svg></div>"
        "</body>";
#undef ICON
    size_t baseline = budget->current;
    static NavigationSession navigation;
    bool ok = svg_presentation_open(&navigation, budget, html);
    lxb_dom_node_t *root = ok
        ? lxb_dom_interface_node(navigation.page.document.html) : NULL;
    lxb_dom_node_t *icons[6] = {NULL};
    static const char *const hosts[6] = {"a", "b", "c", "d", "e", "f"};
    for (size_t i = 0; ok && i < 6; i++) {
        lxb_dom_node_t *host = find_id(root, hosts[i]);
        icons[i] = host == NULL ? NULL : host->first_child;
        ok = icons[i] != NULL
            && svg_pixel_is(&navigation.page.images, icons[i], 255, 0);
    }
    const ExternalImageStats *stats = &navigation.page.images.stats;
    const char *failed = ok ? NULL : "setup";
    static const struct {
        const char *label;
        const char *script;
        size_t icon;
        unsigned char red;
        int width;
    } recolors[] = {
        {"ancestor class colour",
         "document.getElementById('a').classList.add('tint')", 0, 0, 8},
        {"ancestor inline colour",
         "document.getElementById('b').style.color='#0000ff'", 1, 0, 8},
        {"class custom property",
         "document.getElementById('c').classList.add('theme')", 2, 0, 8},
        {"inline custom property",
         "document.getElementById('d').style.setProperty('--ic','#0000ff')",
         3, 0, 8},
        {"ancestor class size",
         "document.getElementById('e').classList.add('big')", 4, 255, 16},
        {"presentation class inside",
         "document.getElementById('fp').classList.add('blue')", 5, 0, 8},
    };
    /* Every case runs, so one report names each missed refresh. */
    for (size_t i = 0; ok && i < sizeof(recolors) / sizeof(recolors[0]);
         i++) {
        size_t scans = navigation.performance.mutation_image_resource_scans;
        size_t walks = navigation.performance.resource_fingerprint_scans;
        const ImageResource *icon = NULL;
        /* The refresh keeps the resource fingerprint: class and style
           writes cannot change it, so the document is not walked again. */
        if (!svg_presentation_step(&navigation, recolors[i].script)
            || navigation.performance.mutation_image_resource_scans
                   != scans + 1
            || navigation.performance.resource_fingerprint_scans != walks
            || (icon = images_find_node(&navigation.page.images,
                                        icons[recolors[i].icon])) == NULL
            || icon->width != recolors[i].width
            || !svg_pixel_is(&navigation.page.images,
                             icons[recolors[i].icon], recolors[i].red,
                             255 - recolors[i].red)) {
            fprintf(stderr, "inline SVG presentation case missed: %s\n",
                    recolors[i].label);
            failed = recolors[i].label;
        }
    }
    /* A colour rule that resolves to the same value refreshes, but the
       raster is reused rather than decoded again. */
    size_t scans = navigation.performance.mutation_image_resource_scans;
    size_t rasterized = stats->inline_svg_rasterized;
    size_t reused = stats->inline_svg_refresh_reused;
    if (failed == NULL
        && (!svg_presentation_step(
                &navigation,
                "document.getElementById('e').classList.add('same')")
            || navigation.performance.mutation_image_resource_scans
                   != scans + 1
            || stats->inline_svg_rasterized != rasterized
            || stats->inline_svg_refresh_reused != reused + 1
            || !svg_pixel_is(&navigation.page.images, icons[4], 255, 0))) {
        failed = "unchanged colour reuse";
    }
    /* A class no colour, size or presentation rule depends on schedules no
       refresh at all. */
    scans = navigation.performance.mutation_image_resource_scans;
    rasterized = stats->inline_svg_rasterized;
    reused = stats->inline_svg_refresh_reused;
    if (failed == NULL
        && (!svg_presentation_step(
                &navigation,
                "document.getElementById('a').classList.add('pad');"
                "document.getElementById('c').id='c2'")
            || navigation.performance.mutation_image_resource_scans != scans
            || stats->inline_svg_rasterized != rasterized
            || stats->inline_svg_refresh_reused != reused
            || !svg_pixel_is(&navigation.page.images, icons[0], 0, 255))) {
        failed = "unrelated class";
    }
    if (failed != NULL) {
        fprintf(stderr, "inline SVG presentation mutation failed: %s "
                "scans=%zu rasterized=%zu reused=%zu error=%s\n", failed,
                navigation.performance.mutation_image_resource_scans,
                stats->inline_svg_rasterized,
                stats->inline_svg_refresh_reused, navigation.last_error);
    }
    navigation_destroy(&navigation);

    /* Without inline SVG rasters, neither a colour class nor inline colour
       and custom-property writes on a container too large for the bounded
       descendant walk schedule an image refresh. */
    char plain[8192];
    size_t used = (size_t) snprintf(
        plain, sizeof(plain),
        "<!doctype html><style>.tint{color:#0000ff}.theme{--ic:#0000ff}"
        "</style><body><div id=box>");
    for (unsigned i = 0; i < 300u && used < sizeof(plain) - 32u; i++) {
        used += (size_t) snprintf(plain + used, sizeof(plain) - used,
                                  "<b>t</b>");
    }
    snprintf(plain + used, sizeof(plain) - used, "</div></body>");
    bool plain_ok = failed == NULL
        && svg_presentation_open(&navigation, budget, plain);
    plain_ok = plain_ok
        && svg_presentation_step(
               &navigation,
               "const box=document.getElementById('box');"
               "box.classList.add('tint');box.classList.add('theme')")
        && svg_presentation_step(
               &navigation,
               "const box2=document.getElementById('box');"
               "box2.style.color='#ff0000';"
               "box2.style.setProperty('--ic','#ff0000');"
               "box2.style.fill='#ff0000'")
        && navigation.performance.mutation_image_resource_scans == 0;
    if (failed == NULL && !plain_ok) {
        fprintf(stderr, "page without inline SVG refreshed images: "
                "scans=%zu\n",
                navigation.performance.mutation_image_resource_scans);
    }
    if (failed == NULL) navigation_destroy(&navigation);
    return failed == NULL && plain_ok && budget->current == baseline;
}

static bool test_visible_inline_svg_priority_resource(Budget *budget)
{
    static const char html[] =
        "<!doctype html><style>"
        ".compact{display:none}@media(max-width:600px){"
        ".compact{display:flex}}"
        "</style><body><nav><span class=compact>"
        "<svg id=icon width=17 height=48 viewBox='0 0 17 48' "
        "xmlns='http://www.w3.org/2000/svg'>"
        "<path fill='#111111' d='M1 1h15v46H1z'/></svg>"
        "</span></nav></body>";
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    ImageResources images = {0};
    bool ok = document_parse(&document, budget, html, sizeof(html) - 1, 17)
        && stylesheet_build(&stylesheet, budget, &document, 480);
    lxb_dom_node_t *icon = ok ? find_id(
        lxb_dom_interface_node(document.html), "icon") : NULL;
    ImagePriorityTarget target = {
        .node = icon,
        .kind = IMAGE_PRIORITY_KIND_DOCUMENT,
        .pseudo = (uint8_t) PSEUDO_NONE
    };
    ok = ok && icon != NULL
        && images_load_external_priority_targets(
            &document, &stylesheet, &images, &target, 1, budget,
            "https://visible-svg.test/", "https://visible-svg.test/", NULL,
            4, 64 * 1024, 32 * 1024, 128 * 1024, 1000, NULL, NULL);
    const ImageResource *resource = ok
        ? images_find_node(&images, icon) : NULL;
    ok = ok && resource != NULL && image_resource_available(resource)
        && resource->width == 17 && resource->height == 48
        && images.stats.loaded == 1;
    images_destroy(&images);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    return ok && budget->current == 0;
}

static bool test_bounded_large_data_svg_resource(Budget *budget)
{
    static const char prefix[] =
        "<!doctype html><style>#row{display:flex}#icon{height:24px}"
        "</style><body><div id=row><img id=icon src=\""
        "data:image/svg+xml,"
        "%3csvg%20xmlns='http://www.w3.org/2000/svg'%20width='16'"
        "%20height='16'%20viewBox='0%200%2016%2016'%3e"
        "%3cpath%20fill='%23d02040'%20d='M0%200h16v16H0z'/%3e"
        "%3c/svg%3e";
    static const char suffix[] = "\"></div></body>";
    enum { PADDING_TRIPLETS = 800 };
    size_t baseline = budget->current;
    size_t html_length = sizeof(prefix) - 1u
        + PADDING_TRIPLETS * 3u + sizeof(suffix) - 1u;
    char *html = budget_malloc(budget, html_length + 1u);
    if (html == NULL) return false;
    size_t offset = 0;
    memcpy(html + offset, prefix, sizeof(prefix) - 1u);
    offset += sizeof(prefix) - 1u;
    for (size_t i = 0; i < PADDING_TRIPLETS; i++) {
        memcpy(html + offset, "%20", 3);
        offset += 3;
    }
    memcpy(html + offset, suffix, sizeof(suffix));

    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    ImageResources images = {0};
    LayoutDocument layout = {0};
    bool ok = html_length > 2048
        && document_parse(&document, budget, html, html_length, 17)
        && stylesheet_build(&stylesheet, budget, &document, 480)
        && images_load_external(
            &document, &stylesheet, &images, budget,
            "https://data-svg.test/", "https://data-svg.test/", NULL,
            2, 8 * 1024, 8 * 1024, 8 * 1024, 1000, NULL, NULL);
    lxb_dom_node_t *icon = ok ? find_id(
        lxb_dom_interface_node(document.html), "icon") : NULL;
    const ImageResource *resource = ok ? images_find_node(&images, icon) : NULL;
    ok = ok && layout_build(
        &layout, budget, &document, &stylesheet, NULL, &images, 480);
    const LayoutNodeBox *box = ok
        ? layout_box_for_node(&layout, icon) : NULL;
    ok = ok && resource != NULL && image_resource_available(resource)
        && resource->width == 16 && resource->height == 16
        && resource->pixels != NULL && resource->pixels[0] >= 0xcc
        && resource->pixels[0] <= 0xd4 && resource->pixels[1] >= 0x1c
        && resource->pixels[1] <= 0x24 && resource->pixels[2] >= 0x3c
        && resource->pixels[2] <= 0x44 && images.stats.loaded == 1
        && images.stats.failed == 0 && box != NULL
        && box->width == 24 && box->height == 24;
    layout_destroy(&layout);
    images_destroy(&images);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    budget_free(budget, html);
    return ok && budget->current == baseline;
}

static bool test_inline_svg_extreme_edge_resource(Budget *budget)
{
    /* A nearly horizontal edge produces a fixed-point slope far outside an
       int even though the SVG viewport and decoded output are tiny. The
       pinned NanoSVG guard must bound it before raster scan conversion. */
    static const char html[] =
        "<!doctype html><body>"
        "<svg id=edge width=16 height=16 viewBox='0 0 16 16' "
        "xmlns='http://www.w3.org/2000/svg'>"
        "<path fill='#123456' d='M0 0 L16 0.000000001 L0 16z'/>"
        "</svg></body>";
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    ImageResources images = {0};
    bool ok = document_parse(&document, budget, html, sizeof(html) - 1, 19)
        && stylesheet_build(&stylesheet, budget, &document, 480)
        && images_load_external(
            &document, &stylesheet, &images, budget,
            "https://svg-edge.test/", "https://svg-edge.test/", NULL,
            2, 16 * 1024, 16 * 1024, 16 * 1024, 1000, NULL, NULL);
    lxb_dom_node_t *edge = ok ? find_id(
        lxb_dom_interface_node(document.html), "edge") : NULL;
    const ImageResource *resource = ok ? images_find_node(&images, edge) : NULL;
    ok = ok && edge != NULL && resource != NULL
        && image_resource_available(resource)
        && resource->width == 16 && resource->height == 16
        && images.stats.loaded == 1
        && images.stats.decoded_bytes == 16u * 16u * 4u;
    images_destroy(&images);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    return ok && budget->current == 0;
}

static bool test_inline_svg_presentation_resource(Budget *budget)
{
    static const char html[] =
        "<!doctype html><style>"
        "#container{color:#008000}.class>#use-rect{fill:#008000}"
        "#clip-rule{clip-rule:evenodd}"
        "@supports(fill:green){#supports{color:#008000}}"
        "</style><body>"
        "<div id=container><svg id=paint-svg "
        "xmlns='http://www.w3.org/2000/svg'>"
        "<rect id=paint-rect x=25 y=25 width=50 height=50 "
        "fill=currentColor stroke=currentColor stroke-width=50></rect>"
        "<defs><clipPath><path id=clip-rule d='M0 0h10v10z'></path>"
        "</clipPath></defs>"
        "</svg></div>"
        "<svg id=use-svg width=100 height=100 "
        "xmlns='http://www.w3.org/2000/svg'>"
        "<use href='#tmpl'></use><defs><g id=tmpl class=class>"
        "<rect id=use-rect width=100 height=100 "
        "style=\"--label:'a;b:c'\"></rect>"
        "</g></defs></svg>"
        "<i id=supports></i></body>";
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    ImageResources images = {0};
    bool ok = document_parse(
            &document, budget, html, sizeof(html) - 1, 23)
        && stylesheet_build(&stylesheet, budget, &document, 480)
        && images_load_external(
            &document, &stylesheet, &images, budget,
            "https://inline-svg-paint.test/",
            "https://inline-svg-paint.test/", NULL,
            4, 64 * 1024, 64 * 1024, 256 * 1024, 1000, NULL, NULL);
    lxb_dom_node_t *root = ok
        ? lxb_dom_interface_node(document.html) : NULL;
    lxb_dom_node_t *paint_svg = ok ? find_id(root, "paint-svg") : NULL;
    lxb_dom_node_t *paint_rect = ok ? find_id(root, "paint-rect") : NULL;
    lxb_dom_node_t *clip_rule = ok ? find_id(root, "clip-rule") : NULL;
    lxb_dom_node_t *use_svg = ok ? find_id(root, "use-svg") : NULL;
    lxb_dom_node_t *use_rect = ok ? find_id(root, "use-rect") : NULL;
    lxb_dom_node_t *supports = ok ? find_id(root, "supports") : NULL;
    const ImageResource *paint = ok
        ? images_find_node(&images, paint_svg) : NULL;
    const ImageResource *use = ok
        ? images_find_node(&images, use_svg) : NULL;
    char fill[32] = {0};
    char winding[32] = {0};
    char label[32] = {0};
    StyleRetainedPresentationValues retained = {0};
    bool retained_batch = ok && style_retained_presentation_values(
        &stylesheet, use_rect, &retained);
    size_t fill_index = 0;
    while (fill_index < STYLE_RETAINED_PRESENTATION_COUNT
           && strcmp(style_retained_presentation_name(fill_index),
                     "fill") != 0) {
        fill_index++;
    }
    bool supports_query = stylesheet_supports_matches(
        &stylesheet, "(fill:green)", 12);
    bool rejects_invalid_fill = !stylesheet_supports_matches(
        &stylesheet, "(fill:not-a-paint)", 18);
    bool rejects_invalid_linecap = !stylesheet_supports_matches(
        &stylesheet, "(stroke-linecap:banana)", 23);
    ComputedStyle supports_style = ok
        ? style_for_node(&stylesheet, supports, NULL) : (ComputedStyle) {0};
    ok = ok && paint != NULL && use != NULL
        && image_resource_available(paint)
        && image_resource_available(use)
        && paint->width == 300 && paint->height == 150
        && use->width == 100 && use->height == 100
        && paint->pixels[0] < 8 && paint->pixels[1] >= 120
        && paint->pixels[1] <= 136 && paint->pixels[2] < 8
        && paint->pixels[3] > 240
        && use->pixels[0] < 8 && use->pixels[1] >= 120
        && use->pixels[1] <= 136 && use->pixels[2] < 8
        && use->pixels[3] > 240
        && !style_retained_presentation_value(
            &stylesheet, paint_rect, "stroke", 6, fill, sizeof(fill))
        && style_retained_presentation_value(
            &stylesheet, use_rect, "fill", 4, fill, sizeof(fill))
        && strcmp(fill, "#008000") == 0
        && style_retained_presentation_value(
            &stylesheet, clip_rule, "fill-rule", 9,
            winding, sizeof(winding))
        && strcmp(winding, "evenodd") == 0
        && style_custom_property_value(
            &stylesheet, use_rect, PSEUDO_NONE,
            "--label", 7, label, sizeof(label))
        && strcmp(label, "'a;b:c'") == 0
        && retained_batch
        && fill_index < STYLE_RETAINED_PRESENTATION_COUNT
        && (retained.present_mask & (UINT16_C(1) << fill_index)) != 0
        && strcmp(retained.values[fill_index], fill) == 0
        && supports_query && rejects_invalid_fill
        && rejects_invalid_linecap && supports_style.color == 0x008000
        && images.stats.loaded == 2;
    if (!ok) {
        fprintf(stderr,
                "svg-presentation paint=%p %dx%d use=%p %dx%d "
                "loaded=%zu unsupported=%zu fill=%s supports=%d/%06x\n",
                (void *) paint, paint == NULL ? 0 : paint->width,
                paint == NULL ? 0 : paint->height, (void *) use,
                use == NULL ? 0 : use->width,
                use == NULL ? 0 : use->height,
                images.stats.loaded, images.stats.unsupported, fill,
                supports_query,
                supports_style.color);
    }
    images_destroy(&images);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    return ok && budget->current == 0;
}

static bool test_inline_svg_symbol_use_resource(Budget *budget)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0}#sprite{display:none}"
        "#href-icon{color:#12ab34}#xlink-icon{color:#3456cd}</style><body>"
        "<svg id=sprite xmlns='http://www.w3.org/2000/svg' "
        "xmlns:xlink='http://www.w3.org/1999/xlink'>"
        "<symbol id=solid viewBox='0 0 16 16'>"
        "<path fill='currentColor' d='M0 0h16v16H0z'/></symbol>"
        "<symbol id=nested viewBox='0 0 16 16'>"
        "<use href='#solid'/></symbol>"
        "<symbol id=cycle-a><use href='#cycle-b'/></symbol>"
        "<symbol id=cycle-b><use href='#cycle-a'/></symbol></svg>"
        "<svg id=href-icon width=16 height=16 "
        "xmlns='http://www.w3.org/2000/svg'><use href='#nested'/></svg>"
        "<svg id=xlink-icon width=16 height=16 "
        "xmlns='http://www.w3.org/2000/svg' "
        "xmlns:xlink='http://www.w3.org/1999/xlink'>"
        "<use xlink:href='#solid'/></svg>"
        "<svg id=missing-icon width=16 height=16><use href='#missing'/></svg>"
        "<svg id=cycle-icon width=16 height=16><use href='#cycle-a'/></svg>"
        "</body>";
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    ImageResources images = {0};
    bool ok = document_parse(&document, budget, html, sizeof(html) - 1, 17)
        && stylesheet_build(&stylesheet, budget, &document, 480)
        && images_load_external(
            &document, &stylesheet, &images, budget,
            "https://inline-svg-use.test/",
            "https://inline-svg-use.test/", NULL,
            8, 64 * 1024, 32 * 1024, 128 * 1024, 1000, NULL, NULL);
    lxb_dom_node_t *root = ok
        ? lxb_dom_interface_node(document.html) : NULL;
    lxb_dom_node_t *href_icon = ok ? find_id(root, "href-icon") : NULL;
    lxb_dom_node_t *xlink_icon = ok ? find_id(root, "xlink-icon") : NULL;
    lxb_dom_node_t *missing_icon = ok ? find_id(root, "missing-icon") : NULL;
    lxb_dom_node_t *cycle_icon = ok ? find_id(root, "cycle-icon") : NULL;
    const ImageResource *href_resource = ok
        ? images_find_node(&images, href_icon) : NULL;
    const ImageResource *xlink_resource = ok
        ? images_find_node(&images, xlink_icon) : NULL;
    ok = ok && href_resource != NULL && xlink_resource != NULL
        && image_resource_available(href_resource)
        && image_resource_available(xlink_resource)
        && href_resource->width == 16 && href_resource->height == 16
        && xlink_resource->width == 16 && xlink_resource->height == 16
        && href_resource->pixels[0] >= 0x10
        && href_resource->pixels[0] <= 0x14
        && href_resource->pixels[1] >= 0xa8
        && href_resource->pixels[1] <= 0xae
        && href_resource->pixels[2] >= 0x31
        && href_resource->pixels[2] <= 0x37
        && href_resource->pixels[3] > 240
        && xlink_resource->pixels[0] >= 0x31
        && xlink_resource->pixels[0] <= 0x37
        && xlink_resource->pixels[1] >= 0x53
        && xlink_resource->pixels[1] <= 0x59
        && xlink_resource->pixels[2] >= 0xca
        && xlink_resource->pixels[2] <= 0xd0
        && xlink_resource->pixels[3] > 240
        && images_find_node(&images, missing_icon) == NULL
        && images_find_node(&images, cycle_icon) == NULL
        && images.stats.loaded == 2 && images.stats.unsupported >= 2
        && images.stats.decoded_bytes == 2u * 16u * 16u * 4u;
    images_destroy(&images);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    return ok && budget->current == 0;
}

static bool inline_svg_resource_is(const ImageResources *images,
                                   lxb_dom_node_t *node, uint8_t red,
                                   uint8_t green, uint8_t blue)
{
    const ImageResource *resource = images_find_node(images, node);
    if (resource == NULL || !image_resource_available(resource)
        || resource->width != 16 || resource->height != 16) return false;
    static const size_t samples[] = {0, 5, 120, 255};
    for (size_t i = 0; i < sizeof(samples) / sizeof(samples[0]); i++) {
        const uint8_t *pixel = resource->pixels + samples[i] * 4u;
        if (abs(pixel[0] - red) > 3 || abs(pixel[1] - green) > 3
            || abs(pixel[2] - blue) > 3 || pixel[3] < 240) return false;
    }
    return true;
}

/* What the page's rules and other <svg> elements give an inline SVG. The
   colors are those of the 16x16 picture near its left and right edge. */
static bool test_inline_svg_uses_and_rules(Budget *budget)
{
    static const char page[] =
        "<!doctype html><style>.g{fill:#0f0}.b{fill:#00f}.no{display:none}"
        ".hid{visibility:hidden}.vis{visibility:visible}"
        ".half{clip-path:url(#half)}.stop{stop-color:#0f0}"
        ".turn{transform:rotate(180deg);transform-origin:50%% 50%%}"
        ".fade{opacity:50%%}</style><body>"
        "<svg style='display:none'><symbol id=sheet viewBox='0 0 16 16'>"
        "<rect class=g width=16 height=16 /></symbol><g id=plain>"
        "<rect width=8 height=16 /></g><clipPath id=half>"
        "<rect width=8 height=16 /></clipPath><linearGradient id=fade>"
        "<stop class=stop /></linearGradient></svg>"
        "<svg id=t width=16 height=16 viewBox='0 0 16 16'%s</svg></body>";
    static const struct {
        const char *markup;
        uint8_t left[4], right[4];
    } cases[] = {
        /* A name nothing has, and a circle, leave out that <use> alone. */
        {"><rect width=16 height=16 fill='#f00'/><use href='#none'/>",
         {255, 0, 0, 255}, {255, 0, 0, 255}},
        {"><g id=a><use href='#b'/><rect width=8 height=16 fill='#0f0'/></g>"
         "<g id=b><use href='#a'/><rect x=8 width=8 height=16 fill='#00f'/>"
         "</g>", {0, 255, 0, 255}, {0, 0, 255, 255}},
        /* A rule of the page reaches the sprite; the paint of the <use>
           goes under it, and over that of the <svg>. */
        {" fill=none><use href='#sheet' fill='#f00'/>",
         {0, 255, 0, 255}, {0, 255, 0, 255}},
        {" fill=none><use href='#plain' fill='#f00'/>",
         {255, 0, 0, 255}, {0, 0, 0, 0}},
        /* The place of a <use> is inside its transform. */
        {"><use href='#plain' x=4 transform='scale(2 1)'/>",
         {0, 0, 0, 0}, {0, 0, 0, 255}},
        /* A <use> of a <use>, and of an element between spaces. */
        {"><use id=c href=' #plain ' class=b /><use href='#c' x=8 />",
         {0, 0, 255, 255}, {0, 0, 255, 255}},
        {"><rect class=no width=8 height=16 /><g class=hid>"
         "<rect class=vis x=8 width=8 height=16 /><rect width=8 height=16 />"
         "</g>", {0, 0, 0, 0}, {0, 0, 0, 255}},
        {"><rect class='half g' width=16 height=16 />",
         {0, 255, 0, 255}, {0, 0, 0, 0}},
        {"><rect class=turn width=8 height=16 fill='url(#fade)'/>",
         {0, 0, 0, 0}, {0, 255, 0, 255}},
        {"><rect class='fade b' width=16 height=16 />",
         {0, 0, 255, 128}, {0, 0, 255, 128}},
        {"><style>rect{fill:#0f0}</style><rect width=16 height=16 />",
         {0, 255, 0, 255}, {0, 255, 0, 255}},
    };
    bool all = true;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char html[2048];
        int length = snprintf(html, sizeof(html), page, cases[i].markup);
        PocDocument document = {0};
        Stylesheet stylesheet = {0};
        ImageResources images = {0};
        bool ok = length > 0 && (size_t) length < sizeof(html)
            && document_parse(&document, budget, html, (size_t) length, 17)
            && stylesheet_build(&stylesheet, budget, &document, 480)
            && images_load_external(
                &document, &stylesheet, &images, budget,
                "https://inline-svg-rules.test/",
                "https://inline-svg-rules.test/",
                NULL, 8, 64 * 1024, 32 * 1024, 128 * 1024, 1000, NULL, NULL);
        const ImageResource *drawn = !ok ? NULL : images_find_node(
            &images, find_id(lxb_dom_interface_node(document.html), "t"));
        ok = ok && drawn != NULL && image_resource_available(drawn)
            && drawn->width == 16 && drawn->height == 16
            && drawn->lacks_definition == (i == 0);
        for (unsigned side = 0; ok && side < 2u; side++) {
            const uint8_t *pixel = drawn->pixels
                + (8u * 16u + (side == 0 ? 2u : 13u)) * 4u;
            const uint8_t *want = side == 0 ? cases[i].left : cases[i].right;
            for (unsigned c = 0; c < 4u; c++)
                ok = ok && abs(pixel[c] - want[c]) <= 3;
            if (!ok)
                fprintf(stderr, "inline svg case %zu side %u: %u,%u,%u,%u\n",
                        i, side, pixel[0], pixel[1], pixel[2], pixel[3]);
        }
        if (!ok) fprintf(stderr, "inline svg case %zu failed\n", i);
        all = all && ok;
        images_destroy(&images);
        stylesheet_destroy(&stylesheet);
        document_destroy(&document);
        all = all && budget->current == 0;
    }

    /* As many uses as the page has, drawn where they are put. */
    enum { USES = 300 };
    size_t capacity = 512u + USES * 48u;
    char *many = budget_malloc(budget, capacity);
    if (many == NULL) return false;
    size_t used = (size_t) snprintf(many, capacity,
        "<!doctype html><body><svg id=t width=300 height=8><defs>"
        "<rect id=u width=1 height=8 fill='#0f0'/></defs>");
    for (int i = 0; i < USES; i++)
        used += (size_t) snprintf(many + used, capacity - used,
                                  "<use href='#u' x=%d />", i);
    used += (size_t) snprintf(many + used, capacity - used, "</svg></body>");
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    ImageResources images = {0};
    bool ok = document_parse(&document, budget, many, used, 17)
        && stylesheet_build(&stylesheet, budget, &document, 480)
        && images_load_external(
            &document, &stylesheet, &images, budget,
            "https://inline-svg-many.test/", "https://inline-svg-many.test/",
            NULL, 8, 64 * 1024, 32 * 1024, 128 * 1024, 1000, NULL, NULL);
    budget_free(budget, many);
    const ImageResource *drawn = !ok ? NULL : images_find_node(
        &images, find_id(lxb_dom_interface_node(document.html), "t"));
    ok = ok && drawn != NULL && image_resource_available(drawn)
        && drawn->width == 300;
    for (size_t x = 0; ok && x < 300u; x++)
        ok = drawn->pixels[(4u * 300u + x) * 4u + 1u] > 240
            && drawn->pixels[(4u * 300u + x) * 4u + 3u] > 240;
    if (!ok) fprintf(stderr, "inline svg: %d uses\n", (int) USES);
    images_destroy(&images);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    return all && ok && budget->current == 0;
}

/* RS-09 and RS-11: a <use> resolves its id once per inline <svg>, by
   Lexbor's id pointer, preferring the svg's own elements, and a target
   holding its own <use> leaves that out instead of copying itself round
   after round. */
static bool test_inline_svg_use_ids_resolve_once(Budget *budget)
{
    enum { FILLER = 2000, ICONS = 6 };
    static const char icon[] =
        "<svg class=icon width=16 height=16 viewBox='0 0 16 16'>"
        "<use href='#bar'/><use href='#bar' x=4 /><use href='#bar' x=8 />"
        "<use href='#bar' x=12 /></svg>";
    static const char tail[] =
        "<div id=mark></div>"
        "<svg id=local-icon width=16 height=16 viewBox='0 0 16 16'>"
        "<symbol id=mark><rect width=16 height=16 fill='#c02040'/></symbol>"
        "<use href='#mark'/></svg>"
        "<svg style='display:none'><symbol id=bar>"
        "<rect width=4 height=16 fill='#20c040'/></symbol></svg></body>";
    size_t capacity = 128 + FILLER * 8 + ICONS * sizeof(icon) + sizeof(tail);
    char *html = budget_malloc(budget, capacity);
    if (html == NULL) return false;
    size_t length = (size_t) snprintf(
        html, capacity, "<!doctype html><style>body{margin:0}</style><body>");
    for (size_t i = 0; i < FILLER; i++) {
        memcpy(html + length, "<p>x</p>", 8);
        length += 8;
    }
    for (size_t i = 0; i < ICONS; i++) {
        memcpy(html + length, icon, sizeof(icon) - 1);
        length += sizeof(icon) - 1;
    }
    memcpy(html + length, tail, sizeof(tail));
    length += sizeof(tail) - 1;
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    ImageResources images = {0};
    bool ok = document_parse(&document, budget, html, length, 17)
        && stylesheet_build(&stylesheet, budget, &document, 480)
        && images_load_external(
            &document, &stylesheet, &images, budget,
            "https://inline-svg-ids.test/", "https://inline-svg-ids.test/",
            NULL, 16, 64 * 1024, 32 * 1024, 256 * 1024, 1000, NULL, NULL);
    budget_free(budget, html);
    lxb_dom_node_t *root = ok ? lxb_dom_interface_node(document.html) : NULL;
    size_t document_nodes = 0;
    for (lxb_dom_node_t *node = root; node != NULL;) {
        document_nodes++;
        if (node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        while (node != root && node->next == NULL) node = node->parent;
        node = node == root ? NULL : node->next;
    }
    size_t icons = 0;
    for (lxb_dom_node_t *node = ok ? document_body_node(&document)->first_child
                                   : NULL;
         node != NULL; node = node->next) {
        if (node->type != LXB_DOM_NODE_TYPE_ELEMENT) continue;
        size_t class_length = 0;
        const char *klass = document_attribute(node, "class", &class_length);
        if (klass == NULL || class_length != 4) continue;
        ok = ok && inline_svg_resource_is(&images, node, 0x20, 0xc0, 0x40);
        icons++;
    }
    lxb_dom_node_t *local = ok ? find_id(root, "local-icon") : NULL;
    bool local_drawn = ok
        && inline_svg_resource_is(&images, local, 0xc0, 0x20, 0x40);
    size_t visits = images.stats.inline_svg_id_visits;
    if (!local_drawn || visits > ICONS * document_nodes + 64) {
        fprintf(stderr, "inline svg ids: %zu visits for %d icons over %zu "
                "nodes, local reference %s\n", visits, ICONS, document_nodes,
                local_drawn ? "drawn" : "refused");
    }
    ok = ok && icons == ICONS && local_drawn && visits >= ICONS
        && visits <= ICONS * document_nodes + 64;
    images_destroy(&images);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    if (!ok || budget->current != 0) return false;

    /* The page's first #a is empty; the drawn one holds a <use href=#a>. */
    static const char feeding[] =
        "<!doctype html><body><svg width=0 height=0><symbol id=a></symbol>"
        "</svg><svg id=feed width=16 height=16 viewBox='0 0 16 16'><g id=a>"
        "<use href='#a'/><path d='M0 0h8v8z'/></g>"
        "<use href='#a'/><use href='#a'/><use href='#a'/><use href='#a'/>"
        "<use href='#a'/><use href='#a'/><use href='#a'/><use href='#a'/>"
        "<use href='#a'/><use href='#a'/><use href='#a'/><use href='#a'/>"
        "<use href='#a'/><use href='#a'/><use href='#a'/><use href='#a'/>"
        "<use href='#a'/><use href='#a'/><use href='#a'/><use href='#a'/>"
        "<use href='#a'/><use href='#a'/><use href='#a'/><use href='#a'/>"
        "<use href='#a'/><use href='#a'/><use href='#a'/><use href='#a'/>"
        "<use href='#a'/><use href='#a'/></svg></body>";
    Budget local_budget;
    budget_init(&local_budget, 8 * MIB);
    budget_install_lexbor(&local_budget);
    PocDocument feed_document = {0};
    Stylesheet feed_sheet = {0};
    ImageResources feed_images = {0};
    bool parsed = document_parse(&feed_document, &local_budget, feeding,
                                 sizeof(feeding) - 1, 17)
        && stylesheet_build(&feed_sheet, &local_budget, &feed_document, 480);
    size_t failures = local_budget.failure_count;
    bool loaded = parsed && images_load_external(
        &feed_document, &feed_sheet, &feed_images, &local_budget,
        "https://inline-svg-feed.test/", "https://inline-svg-feed.test/",
        NULL, 8, 64 * 1024, 32 * 1024, 128 * 1024, 1000, NULL, NULL);
    lxb_dom_node_t *feed = parsed
        ? find_id(lxb_dom_interface_node(feed_document.html), "feed") : NULL;
    const ImageResource *fed = !loaded || feed == NULL ? NULL
        : images_find_node(&feed_images, feed);
    bool drawn = fed != NULL && image_resource_available(fed)
        && fed->pixels[(1u * 16u + 5u) * 4u + 3u] > 240
        && local_budget.failure_count == failures;
    if (!drawn) {
        fprintf(stderr, "self-feeding use: loaded=%d unsupported=%zu "
                "budget failures %zu -> %zu, peak %zu\n", loaded,
                feed_images.stats.unsupported, failures,
                local_budget.failure_count, local_budget.peak);
    }
    images_destroy(&feed_images);
    stylesheet_destroy(&feed_sheet);
    document_destroy(&feed_document);
    budget_install_lexbor(budget);
    return parsed && drawn && local_budget.current == 0;
}

static bool test_compact_adopted_sheet_indices(Budget *budget)
{
    const char *html = "<!doctype html><style id=a></style>"
        "<style id=b></style><style id=c></style><body>content";
    PocDocument document = {0};
    bool ok = document_parse(&document, budget, html, strlen(html), 17);
    lxb_dom_node_t *root = lxb_dom_interface_node(document.html);
    lxb_dom_node_t *a = find_id(root, "a"), *b = find_id(root, "b"),
                   *c = find_id(root, "c");
    size_t before = budget->current;
    bool active = false;
    ok = ok && document_constructed_sheet_note_text(&document, a, 0, &active)
        && budget->current - before <= 16u * 1024u
        && document_constructed_sheet_note_text(&document, b, 0, &active)
        && document_constructed_sheet_note_text(&document, c, 0, &active);
    lxb_dom_node_t *adopted[2] = {b, c};
    ok = ok && document_adoption_set(&document, NULL, adopted, 2, NULL, NULL);
    uint64_t signature = document_adopted_sheets_signature(&document);
    (void) document_adoptions_discard_subtree(&document, a, NULL, 0);
    lxb_dom_node_t *copied[DOCUMENT_ADOPTED_SHEETS_PER_ROOT] = {0};
    const lxb_dom_node_t *adopter = NULL;
    size_t count = 0;
    ok = ok && document_adoption_list_at(&document, 0, &adopter, copied,
        &count, &active) && adopter == NULL && active && count == 2
        && copied[0] == b && copied[1] == c
        && signature == document_adopted_sheets_signature(&document);
    (void) document_adoptions_discard_subtree(&document, b, NULL, 0);
    ok = ok && document_adoption_list_at(&document, 0, &adopter, copied,
        &count, &active) && count == 1 && copied[0] == c;
    /* Exercise every list/index growth and its rollback, including index
       255 and past it. A refused grow must not publish a partial
       adoption. */
    for (size_t i = 1; ok && i < DOCUMENT_ADOPTION_ROOT_LIMIT; i++) {
        lxb_dom_element_t *element = lxb_dom_document_create_element(
            &document.html->dom_document, (const lxb_char_t *) "div", 3, NULL);
        lxb_dom_node_t *node = element == NULL ? NULL
            : lxb_dom_interface_node(element);
        ok = node != NULL && lxb_dom_node_append_child(
            document_body_node(&document), node) == LXB_DOM_EXCEPTION_OK;
        if (!ok) break;
        if (i >= 8 && (i & (i - 1u)) == 0) {
            uint64_t before_refusal = document_adopted_sheets_signature(&document);
            budget_inject_failure_after(budget, 0);
            bool accepted = document_adoption_set(&document, node, &c, 1, NULL, NULL);
            budget_clear_failure_injection(budget);
            ok = !accepted && before_refusal
                == document_adopted_sheets_signature(&document);
        }
        ok = ok && document_adoption_set(&document, node, &c, 1, NULL, NULL);
    }
    ok = ok && !document_adoption_set(&document, root, &c, 1, NULL, NULL)
        && document_adoption_list_at(&document, DOCUMENT_ADOPTION_ROOT_LIMIT - 1u,
            &adopter, copied, &count, &active) && count == 1 && copied[0] == c;
    document_destroy(&document);
    return ok && budget->current == 0;
}

static bool test_external_svg_symbol_use_resource(Budget *budget)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0}#icon{color:#12ab34}"
        "#second{color:#cd3456}</style>"
        "<body><svg id=icon width=16 height=16>"
        "<use href='icons.svg#solid'/></svg>"
        "<svg id=second width=16 height=16><use href='icons.svg#solid'/></svg>"
        "<svg id=empty width=16 height=16><use href='icons.svg#unused'/></svg>"
        "<div hidden><svg id=hidden width=16 height=16>"
        "<use href='icons.svg#solid'/></svg></div></body>";
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    ImageResources images = {0};
    char error[256] = {0};
    bool ok = document_parse(&document, budget, html, sizeof(html) - 1, 17)
        && stylesheet_build(&stylesheet, budget, &document, 480)
        && fetch_trace_replay_begin(
            TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-svg-sprite",
            error, sizeof(error))
        && images_load_external(
            &document, &stylesheet, &images, budget,
            "https://svg-sprite.test/", "https://svg-sprite.test/", NULL,
            4, 64 * 1024, 32 * 1024, 128 * 1024, 1000, NULL, NULL);
    lxb_dom_node_t *icon = ok
        ? find_id(lxb_dom_interface_node(document.html), "icon") : NULL;
    const ImageResource *resource = ok
        ? images_find_node(&images, icon) : NULL;
    ok = ok && resource != NULL && image_resource_available(resource)
        && resource->width == 16 && resource->height == 16
        && resource->pixels[0] >= 0x10 && resource->pixels[0] <= 0x14
        && resource->pixels[1] >= 0xa8 && resource->pixels[1] <= 0xae
        && resource->pixels[2] >= 0x31 && resource->pixels[2] <= 0x37
        && resource->pixels[3] > 240;
    const ImageResource *second = images_find_node(&images,
        find_id(lxb_dom_interface_node(document.html), "second"));
    const ImageResource *empty = images_find_node(&images,
        find_id(lxb_dom_interface_node(document.html), "empty"));
    FetchTraceReplayStats replay = {0};
    ok = ok && second != NULL && image_resource_available(second)
        && second->pixels[0] >= 0xca && second->pixels[0] <= 0xd0
        && second->pixels[1] >= 0x31 && second->pixels[1] <= 0x37
        && empty != NULL && image_resource_available(empty)
        && empty->pixels[3] == 0 && images.stats.loaded == 3
        && images_find_node(&images,
            find_id(lxb_dom_interface_node(document.html), "hidden")) == NULL
        && fetch_trace_replay_stats(&replay) && replay.request_count == 1;
    fetch_trace_end();
    images_destroy(&images);
    size_t baseline = budget->current;
    for (size_t refused_after = 0; ok && refused_after < 96u; refused_after++) {
        ok = fetch_trace_replay_begin(
            TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-svg-sprite",
            error, sizeof(error));
        budget_inject_failure_after(budget, refused_after);
        (void) images_load_external(
            &document, &stylesheet, &images, budget,
            "https://svg-sprite.test/", "https://svg-sprite.test/", NULL,
            4, 64 * 1024, 32 * 1024, 128 * 1024, 1000, NULL, NULL);
        budget_clear_failure_injection(budget);
        fetch_trace_end();
        images_destroy(&images);
        ok = ok && budget->current == baseline;
    }
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    if (!ok && error[0] != '\0') {
        fprintf(stderr, "external SVG sprite replay: %s\n", error);
    }
    return ok && budget->current == 0;
}

/* fill and stroke inherit into an icon from the elements around it, whether
   its artwork is in the page or in a sprite file. */
static bool test_svg_inherits_outer_presentation(Budget *budget)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0}.r{fill:#c80000}"
        ".k{fill:currentColor;color:#0000c8}.k svg{color:#00c800}"
        ".v{--q:#0a141e;fill:var(--q)}.in svg{fill:inherit}"
        ".ini svg{fill:initial}</style><body>"
        "<span class=r><b><svg id=a width=16 height=16><path d='M0 0h16v16H0z'/>"
        "</svg></b></span>"
        "<span class=k><svg id=b width=16 height=16><path d='M0 0h16v16H0z'/>"
        "</svg></span>"
        "<span class=v><svg id=c width=16 height=16><path d='M0 0h16v16H0z'/>"
        "</svg></span>"
        "<span class='r in'><svg id=d width=16 height=16>"
        "<path d='M0 0h16v16H0z'/></svg></span>"
        "<span class='r ini'><svg id=e width=16 height=16>"
        "<path d='M0 0h16v16H0z'/></svg></span>"
        "<span class=r><svg id=f fill='#010203' width=16 height=16>"
        "<path d='M0 0h16v16H0z'/></svg></span>"
        "<span><svg id=g width=16 height=16><path d='M0 0h16v16H0z'/></svg>"
        "</span>"
        "<span class=r><svg id=h width=16 height=16>"
        "<use href='a.svg#a'/></svg></span>"
        "<svg id=i style='fill:#0a141e' width=16 height=16>"
        "<use href='a.svg#a'/></svg>"
        "<svg id=j width=16 height=16><use fill='#00c800' href='a.svg#a'/>"
        "</svg></body>";
    static const struct { const char *id; unsigned char rgb[3]; } rows[] = {
        {"a", {200, 0, 0}}, {"b", {0, 200, 0}}, {"c", {10, 20, 30}},
        {"d", {200, 0, 0}}, {"e", {0, 0, 0}}, {"f", {1, 2, 3}},
        {"g", {0, 0, 0}}, {"h", {200, 0, 0}}, {"i", {10, 20, 30}},
        {"j", {0, 200, 0}}};
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    ImageResources images = {0};
    char error[256] = {0};
    bool ok = document_parse(&document, budget, html, sizeof(html) - 1, 17)
        && stylesheet_build(&stylesheet, budget, &document, 480)
        && fetch_trace_replay_begin(
            TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-svg-fill-icon",
            error, sizeof(error))
        && images_load_external(
            &document, &stylesheet, &images, budget,
            "https://svg-fill.test/", "https://svg-fill.test/", NULL,
            16, 64 * 1024, 32 * 1024, 128 * 1024, 1000, NULL, NULL);
    for (size_t i = 0; ok && i < sizeof(rows) / sizeof(rows[0]); i++) {
        const ImageResource *icon = images_find_node(&images,
            find_id(lxb_dom_interface_node(document.html), rows[i].id));
        ok = icon != NULL && image_resource_available(icon)
            && icon->width == 16 && icon->height == 16;
        const unsigned char *middle = !ok ? NULL
            : icon->pixels + (8 * 16 + 8) * 4;
        ok = ok && middle[3] == 255 && memcmp(middle, rows[i].rgb, 3) == 0;
        if (!ok) fprintf(stderr, "SVG inherited presentation %s: %d,%d,%d %s\n",
                         rows[i].id, middle == NULL ? -1 : middle[0],
                         middle == NULL ? -1 : middle[1],
                         middle == NULL ? -1 : middle[2], error);
    }
    fetch_trace_end();
    images_destroy(&images);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    return ok && budget->current == 0;
}

/* Icon-sprite pages reference many symbols of one response. The sprite is
   indexed once, so materializing every sibling icon visits the sprite bytes
   a bounded number of times instead of once per icon. */
/* Sites that keep one icon to a file name its root, not a <symbol>, and
   link a logo from an SVG that holds nothing else. */
static bool test_external_svg_file_icons(Budget *budget)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0}svg{color:#12ab34}</style><body>"
        "<svg id=a width=16 height=16><use href='a.svg#a'/></svg>"
        "<svg id=b width=16 height=16><use href='b.svg#b'/></svg>"
        "<svg id=c width=16 height=16><use href='c.svg#c'/></svg>"
        "<svg id=d width=16 height=16><use href='d.svg#d'/></svg>"
        "<svg id=e width=16 height=16><use href='e.svg#e'/></svg>"
        "<svg id=logo viewBox='0 0 24 24' width=24 height=24>"
        "<image href='logo.svg' width='100%' height='100%'/></svg></body>";
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    ImageResources images = {0};
    char error[256] = {0};
    bool ok = document_parse(&document, budget, html, sizeof(html) - 1, 17)
        && stylesheet_build(&stylesheet, budget, &document, 480)
        && fetch_trace_replay_begin(
            TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-svg-file-icons",
            error, sizeof(error))
        && images_load_external(
            &document, &stylesheet, &images, budget,
            "https://svg-files.test/", "https://svg-files.test/", NULL,
            16, 64 * 1024, 32 * 1024, 128 * 1024, 1000, NULL, NULL);
    static const char *const ids[] = {"a", "b", "c", "d", "e", "logo"};
    for (size_t i = 0; ok && i < sizeof(ids) / sizeof(ids[0]); i++) {
        const ImageResource *icon = images_find_node(
            &images, find_id(lxb_dom_interface_node(document.html), ids[i]));
        bool logo = i == 5u;
        ok = icon != NULL && image_resource_available(icon)
            && icon->width == (logo ? 24 : 16) && icon->height == icon->width;
        const unsigned char *last = !ok ? NULL
            : icon->pixels + (icon->width * icon->height - 1) * 4;
        ok = ok && last[0] == (logo ? 0xcd : 0x12)
            && last[1] == (logo ? 0x34 : 0xab) && last[3] == 255;
        if (!ok) fprintf(stderr, "external SVG file icon %s: %s\n",
                         ids[i], error);
    }
    fetch_trace_end();
    images_destroy(&images);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    return ok && budget->current == 0;
}

/* What places an inline icon is layout's to apply. Read again from its style
   attribute by the rasterizer, it moved the artwork out of its own picture
   or hid it. */
static bool test_inline_svg_placement_styles(Budget *budget)
{
    static const char *const styles[] = {
        "top:50%;transform:translateY(-50%)", "transform:translateY(-12px)",
        "opacity:calc(1 - 0)", "opacity:.4", "--f:0;opacity:calc(1 - var(--f))",
        "transform:scale(calc(1 - 0))"
    };
    bool ok = true;
    for (size_t i = 0; ok && i <= sizeof(styles) / sizeof(styles[0]); i++) {
        bool inner = i == sizeof(styles) / sizeof(styles[0]);
        char html[512];
        int length = snprintf(html, sizeof(html),
            "<!doctype html><body><svg id=icon viewBox='0 0 16 16' width=16 "
            "height=16 style='%s'><path d='M0 0h16v16H0z' style='%s'/></svg>",
            inner ? "" : styles[i],
            inner ? "fill:var(--none,#0a0b0c);opacity:calc(1 - 0)" : "");
        PocDocument document = {0};
        Stylesheet stylesheet = {0};
        ImageResources images = {0};
        ok = document_parse(&document, budget, html, (size_t) length, 17)
            && stylesheet_build(&stylesheet, budget, &document, 480)
            && images_load_external(
                &document, &stylesheet, &images, budget,
                "https://icons.test/", "https://icons.test/", NULL,
                4, 64 * 1024, 32 * 1024, 128 * 1024, 1000, NULL, NULL);
        const ImageResource *icon = !ok ? NULL : images_find_node(
            &images, find_id(lxb_dom_interface_node(document.html), "icon"));
        ok = icon != NULL && image_resource_available(icon)
            && icon->pixels[3] == 255
            && icon->pixels[(icon->width * icon->height - 1) * 4 + 3] == 255
            && icon->pixels[0] == (inner ? 0x0a : 0);
        if (!ok) fprintf(stderr, "inline SVG placement style %zu\n", i);
        images_destroy(&images);
        stylesheet_destroy(&stylesheet);
        document_destroy(&document);
    }
    return ok && budget->current == 0;
}

static bool test_external_svg_sprite_indexed_once(Budget *budget)
{
    enum { ICONS = 40, SPRITE_BYTES = 27537 };
    char html[ICONS * 96 + 256];
    int used = snprintf(html, sizeof(html),
        "<!doctype html><style>body{margin:0}svg{color:#12ab34}"
        "#i270{color:#cd3456}</style><body>");
    for (int i = 0; i < ICONS && used > 0 && (size_t) used < sizeof(html); i++)
        used += snprintf(html + used, sizeof(html) - (size_t) used,
            "<svg id=i%d width=16 height=16><use href='icons.svg#i%d'/></svg>",
            299 - i, 299 - i);
    if (used <= 0 || (size_t) used >= sizeof(html) - 16u) return false;
    used += snprintf(html + used, sizeof(html) - (size_t) used, "</body>");
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    ImageResources images = {0};
    char error[256] = {0};
    tilefinch_test_faults()->external_svg_symbol_scan_bytes = 0;
    bool ok = document_parse(&document, budget, html, (size_t) used, 17)
        && stylesheet_build(&stylesheet, budget, &document, 480)
        && fetch_trace_replay_begin(
            TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-svg-sprite-index",
            error, sizeof(error))
        && images_load_external(
            &document, &stylesheet, &images, budget,
            "https://svg-sprite-index.test/", "https://svg-sprite-index.test/",
            NULL, 64, 64 * 1024, 32 * 1024, 256 * 1024, 1000, NULL, NULL);
    unsigned long scanned = tilefinch_test_faults()->external_svg_symbol_scan_bytes;
    lxb_dom_node_t *root = ok ? lxb_dom_interface_node(document.html) : NULL;
    const ImageResource *first = ok ? images_find_node(&images, find_id(root, "i299")) : NULL;
    const ImageResource *colored = ok ? images_find_node(&images, find_id(root, "i270")) : NULL;
    const ImageResource *last = ok ? images_find_node(&images, find_id(root, "i260")) : NULL;
    FetchTraceReplayStats replay = {0};
    ok = ok && first != NULL && colored != NULL && last != NULL
        && image_resource_available(first) && image_resource_available(last)
        && image_resource_available(colored)
        && last->width == 16 && last->pixels[1] >= 0xa8 && last->pixels[3] > 240
        && colored->pixels[0] >= 0xca && colored->pixels[0] <= 0xd0
        && images.stats.loaded == ICONS
        && fetch_trace_replay_stats(&replay) && replay.request_count == 1;
    /* Another color redraws an icon from the markup it kept. */
    lxb_dom_node_t *icon = ok ? find_id(root, "i299") : NULL;
    ok = ok && lxb_dom_element_set_attribute(
            lxb_dom_interface_element(icon), (const lxb_char_t *) "style", 5,
            (const lxb_char_t *) "color:#0000ff", 13) != NULL
        && images_refresh_external_nodes(
            &document, &stylesheet, &images, &icon, 1, budget,
            "https://svg-sprite-index.test/", "https://svg-sprite-index.test/",
            NULL, 64, 64 * 1024, 32 * 1024, 256 * 1024, 1000, NULL, NULL)
        && (first = images_find_node(&images, icon)) != NULL
        && image_resource_available(first) && first->pixels[2] >= 0xf0
        && first->pixels[1] <= 8
        && fetch_trace_replay_stats(&replay) && replay.request_count == 1;
    if (!ok || scanned > 3u * SPRITE_BYTES) {
        fprintf(stderr, "external SVG sprite index: ok=%d loaded=%zu "
            "scanned=%lu %s\n", ok, images.stats.loaded, scanned, error);
        ok = false;
    }
    fetch_trace_end();
    images_destroy(&images);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    return ok && budget->current == 0;
}

static bool test_stylesheet_shared_cache_body(Budget *budget)
{
    static const char html[] =
        "<!doctype html><link rel=stylesheet "
        "href=https://fixture.test/layout.css>"
        "<link rel=stylesheet href=https://fixture.test/quota.css>"
        "<body>shared css";
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    StylesheetDocumentResources resources = {0};
    BrowserSession session = {0};
    ExternalStylesheetStats stats = {0};
    char error[256] = {0};
    bool ok = document_parse(
            &document, budget, html, sizeof(html) - 1, 17)
        && stylesheet_build(&stylesheet, budget, &document, 480)
        && browser_session_init(&session, budget, 64 * 1024)
        && fetch_trace_replay_begin(
            TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-section-external-layout",
            error, sizeof(error))
        && stylesheets_load_external_tracked(
            &document, &stylesheet, budget, "https://fixture.test/page",
            1, 4096, 4096, 1000, NULL, &session, &resources, &stats)
        && stats.loaded == 1 && stats.terminal_failures == 1;
    TilefinchRequestContext cache_context = {
        .target_url = "https://fixture.test/layout.css",
        .initiator_url = "https://fixture.test/page",
        .top_level_url = "https://fixture.test/page",
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_STYLE
    };
    const BrowserCacheEntry *entry = NULL;
    BrowserCacheStatus cache_status = ok
        ? browser_session_cache_match_resource(
            &session, cache_context.target_url, &cache_context,
            tilefinch_platform_monotonic_time_ns(), &entry)
        : BROWSER_CACHE_MISS;
    ok = ok && cache_status != BROWSER_CACHE_MISS
        && entry != NULL && entry->body != NULL
        && entry->data == entry->body->data
        && entry->body->references == 2
        && budget_usable_size(entry->data) > entry->length
        && entry->data[entry->length] == 0;
    fetch_trace_end();
    browser_session_destroy(&session);
    stylesheet_destroy(&stylesheet);
    ok = ok && stylesheet_build(&stylesheet, budget, &document, 480)
        && stylesheets_load_external_tracked(
            &document, &stylesheet, budget, "https://fixture.test/page",
            1, 4096, 4096, 1000, NULL, NULL, &resources, &stats)
        && stats.loaded == 1 && stats.failed == 1
        && stats.retained_body_hits == 1
        && stats.retry_suppressed == 1
        && stats.terminal_failures == 1;
    stylesheet_document_resources_destroy(&resources);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    return ok && budget->current == 0;
}

static bool test_stylesheet_transient_retry_recovers(Budget *budget)
{
    static const char html[] =
        "<!doctype html><link rel=stylesheet "
        "href=https://fixture.test/layout.css><body>retry css";
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    StylesheetDocumentResources resources = {0};
    BrowserSession session = {0};
    ExternalStylesheetStats stats = {0};
    char error[256] = {0};
    bool ok = document_parse(
            &document, budget, html, sizeof(html) - 1, 17)
        && stylesheet_build(&stylesheet, budget, &document, 480)
        && browser_session_init(&session, budget, 64 * 1024)
        && fetch_trace_replay_begin(
            TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-section-external-layout",
            error, sizeof(error));
    if (ok) {
        fetch_inject_failure_once(FETCH_INJECT_TLS);
        ok = stylesheets_load_external_tracked(
                &document, &stylesheet, budget,
                "https://fixture.test/page", 1, 4096, 4096, 1000,
                NULL, &session, &resources, &stats)
            && stats.loaded == 0 && stats.failed == 1
            && stats.transient_failures == 1;
    }
    stylesheet_destroy(&stylesheet);
    if (ok) {
        ok = stylesheet_build(&stylesheet, budget, &document, 480)
            && stylesheets_load_external_tracked(
                &document, &stylesheet, budget,
                "https://fixture.test/page", 1, 4096, 4096, 1000,
                NULL, &session, &resources, &stats)
            && stats.loaded == 1 && stats.transient_retries == 1
            && stats.transient_failures == 1
            && stats.retry_suppressed == 0;
    }
    fetch_trace_end();
    stylesheet_document_resources_destroy(&resources);
    browser_session_destroy(&session);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    return ok && budget->current == 0;
}

static bool test_stylesheet_transient_retry_cap(Budget *budget)
{
    static const char html[] =
        "<!doctype html><link rel=stylesheet "
        "href=https://fixture.test/layout.css><body>retry cap";
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    StylesheetDocumentResources resources = {0};
    BrowserSession session = {0};
    ExternalStylesheetStats stats = {0};
    char error[256] = {0};
    bool ok = document_parse(
            &document, budget, html, sizeof(html) - 1, 17)
        && browser_session_init(&session, budget, 64 * 1024)
        && fetch_trace_replay_begin(
            TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-section-external-layout",
            error, sizeof(error));
    for (size_t attempt = 0;
         ok && attempt < STYLESHEET_TRANSIENT_ATTEMPT_LIMIT; attempt++) {
        stylesheet_destroy(&stylesheet);
        ok = stylesheet_build(&stylesheet, budget, &document, 480);
        fetch_inject_failure_once(FETCH_INJECT_TLS);
        ok = ok && stylesheets_load_external_tracked(
                &document, &stylesheet, budget,
                "https://fixture.test/page", 1, 4096, 4096, 1000,
                NULL, &session, &resources, &stats)
            && stats.loaded == 0 && stats.failed == 1
            && stats.transient_failures == attempt + 1
            && stats.transient_retries == attempt;
    }
    stylesheet_destroy(&stylesheet);
    ok = ok && stylesheet_build(&stylesheet, budget, &document, 480)
        && stylesheets_load_external_tracked(
            &document, &stylesheet, budget,
            "https://fixture.test/page", 1, 4096, 4096, 1000,
            NULL, &session, &resources, &stats)
        && stats.loaded == 0 && stats.failed == 1
        && stats.transient_failures == STYLESHEET_TRANSIENT_ATTEMPT_LIMIT
        && stats.transient_retries
               == STYLESHEET_TRANSIENT_ATTEMPT_LIMIT - 1
        && stats.retry_suppressed == 1;
    stylesheet_document_resources_open_final_retry(&resources);
    stylesheet_destroy(&stylesheet);
    ok = ok && stylesheet_build(&stylesheet, budget, &document, 480)
        && stylesheets_load_external_tracked(
            &document, &stylesheet, budget,
            "https://fixture.test/page", 1, 4096, 4096, 1000,
            NULL, &session, &resources, &stats)
        && stats.loaded == 1 && stats.final_retry_grants == 1
        && stats.transient_retries == STYLESHEET_TRANSIENT_ATTEMPT_LIMIT
        && stats.retry_suppressed == 1;
    fetch_trace_end();
    stylesheet_document_resources_destroy(&resources);
    browser_session_destroy(&session);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    return ok && budget->current == 0;
}

/* amazon.com links more stylesheets than the 32-entry page ledger holds.
   A link whose URL found the ledger full had its failure recorded nowhere,
   so every parser checkpoint rebuild fetched it again (the census replay
   saw 8 failing AUI sheets requested 27 times each). A failure past the full
   ledger now keeps the same attempt limit: once the ledger's own failures
   are suppressed, rebuilds stop requesting the overflow URL too. */
static bool test_stylesheet_failure_past_full_ledger_is_suppressed(
    Budget *budget)
{
    enum { LINKS = STYLESHEET_DOCUMENT_RESOURCE_LIMIT * 2 + 8 };
    char html[LINKS * 80 + 160];
    int used = snprintf(html, sizeof(html), "<!doctype html>");
    for (int i = 0; i < LINKS && used > 0 && (size_t) used < sizeof(html);
         i++) {
        used += snprintf(html + used, sizeof(html) - (size_t) used,
                         "<link rel=stylesheet "
                         "href=https://fixture.test/missing-%02d.css>", i);
    }
    if (used <= 0 || (size_t) used >= sizeof(html) - 112) return false;
    used += snprintf(html + used, sizeof(html) - (size_t) used,
                     "<link rel=preload as=style "
                     "href=https://fixture.test/missing-71.css><body>many");
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    StylesheetDocumentResources resources = {0};
    ExternalStylesheetStats stats = {0};
    FetchTraceReplayStats replay = {0};
    char error[256] = {0};
    bool ok = document_parse(&document, budget, html, (size_t) used, 17)
        && fetch_trace_replay_begin(
            TILEFINCH_TEST_SOURCE_DIR
            "/fixtures/http-section-external-layout",
            error, sizeof(error));
    size_t requests_before_last = 0;
    for (size_t pass = 0;
         ok && pass <= STYLESHEET_TRANSIENT_ATTEMPT_LIMIT; pass++) {
        stylesheet_destroy(&stylesheet);
        if (pass == STYLESHEET_TRANSIENT_ATTEMPT_LIMIT) {
            ok = fetch_trace_replay_stats(&replay);
            requests_before_last = replay.request_count;
        }
        ok = ok && stylesheet_build(&stylesheet, budget, &document, 480)
            && stylesheets_load_external_tracked(
                &document, &stylesheet, budget, "https://fixture.test/page",
                STYLESHEET_DOCUMENT_RESOURCE_LIMIT, 64 * 1024, 4096, 1000,
                NULL, NULL, &resources, &stats)
            && stats.loaded == 0;
    }
    ok = ok && resources.count == STYLESHEET_DOCUMENT_RESOURCE_LIMIT
        && fetch_trace_replay_stats(&replay)
        && replay.request_count == requests_before_last
        && replay.request_count >= LINKS;
    if (!ok) {
        fprintf(stderr, "stylesheet ledger overflow: requests=%zu/%zu "
                "ledger=%zu %s\n", replay.request_count,
                requests_before_last, resources.count, error);
    }
    fetch_trace_end();
    stylesheet_document_resources_destroy(&resources);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    return ok && budget->current == 0;
}

static bool test_script_shared_cache_lifetimes(Budget *budget)
{
    static const unsigned char classic[] =
        "globalThis.classicValue='classic'";
    static const unsigned char root_module[] =
        "import {dep} from './dep.js';globalThis.moduleValue=dep";
    static const unsigned char dependency[] =
        "export const dep='module'";
    static const char html[] =
        "<!doctype html><body><script src=/classic.js></script>"
        "<script>document.addEventListener('DOMContentLoaded',()=>"
        "globalThis.pocSummary=(globalThis.classicValue||'x')+':' +"
        "(globalThis.moduleValue||'x'))</script>"
        "<script type=module src=/root.js></script>";
    BrowserSession session = {0};
    NavigationSession navigation = {0};
    TilefinchRequestContext classic_context = {
        .target_url = "https://scripts.test/classic.js",
        .initiator_url = "https://scripts.test/",
        .top_level_url = "https://scripts.test/",
        .method = "GET", .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_SCRIPT
    };
    TilefinchResourceGrant classic_grant = {
        .destination = TILEFINCH_DESTINATION_SCRIPT,
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .final_same_origin = true
    };
    unsigned char *classic_copy = budget_malloc(budget, sizeof(classic) - 1);
    if (classic_copy != NULL) {
        memcpy(classic_copy, classic, sizeof(classic) - 1);
    }
    BrowserSharedBody *seeded_classic_body = classic_copy == NULL ? NULL
        : browser_shared_body_take(
            budget, classic_copy, sizeof(classic) - 1);
    uint64_t cache_now = tilefinch_platform_monotonic_time_ns();
    bool session_ready = browser_session_init(&session, budget, 64 * 1024)
        && seeded_classic_body != NULL
        && browser_session_cache_put_http_shared_classic_script(
            &session, classic_context.target_url, seeded_classic_body,
            NULL, NULL, "text/javascript", "max-age=3600", NULL,
            cache_now, &classic_context, &classic_grant)
        && test_cache_put_module(
            &session, "https://scripts.test/root.js", root_module,
            sizeof(root_module) - 1, "https://scripts.test")
        && test_cache_put_module(
            &session, "https://scripts.test/dep.js", dependency,
            sizeof(dependency) - 1, "https://scripts.test");
    browser_shared_body_release(seeded_classic_body);
    const BrowserCacheEntry *classic_entry = NULL;
    if (session_ready) {
        (void) browser_session_cache_match_classic_script(
            &session, classic_context.target_url, &classic_context,
            cache_now + 1, &classic_entry);
    }
    const BrowserCacheEntry *root_entry = NULL;
    const BrowserCacheEntry *dep_entry = NULL;
    if (session_ready) {
        (void) browser_session_cache_match_module(
            &session, "https://scripts.test/root.js",
            "https://scripts.test", "https://scripts.test", false,
            TILEFINCH_CREDENTIALS_SAME_ORIGIN,
            cache_now + 1, &root_entry);
        (void) browser_session_cache_match_module(
            &session, "https://scripts.test/dep.js",
            "https://scripts.test", "https://scripts.test", false,
            TILEFINCH_CREDENTIALS_SAME_ORIGIN,
            cache_now + 1, &dep_entry);
    }
    BrowserSharedBody *classic_body = classic_entry == NULL
        ? NULL : classic_entry->body;
    BrowserSharedBody *root_body = root_entry == NULL ? NULL : root_entry->body;
    BrowserSharedBody *dep_body = dep_entry == NULL ? NULL : dep_entry->body;
    bool navigation_ready = session_ready
        && classic_body != NULL && root_body != NULL && dep_body != NULL
        && navigation_init(&navigation, budget, 2);
    if (navigation_ready) {
        navigation_attach_browser_session(&navigation, &session);
        navigation_enable_scripts(&navigation, 3 * MIB, 1000);
        navigation_enable_document_scripts(
            &navigation, 8, 32 * 1024, 16 * 1024, 1000);
    }
    uint64_t generation = navigation_ready
        ? navigation_begin(&navigation) : 0;
    bool ok = navigation_ready && navigation_commit_html(
            &navigation, generation, "https://scripts.test/", html,
            sizeof(html) - 1, 480, NULL, NULL, true)
        && strcmp(navigation.page.script_result.summary,
                  "classic:module") == 0
        && navigation.script_cache_hits == 3
        && classic_body->references == 1
        && root_body->references == 1
        && dep_body->references == 1;
    if (navigation_ready) navigation_destroy(&navigation);
    if (session_ready) browser_session_destroy(&session);
    return ok && budget->current == 0;
}

typedef struct { unsigned calls; bool cancel; } ImageStyleProbe;

static bool image_style_probe_cooperate(void *opaque, const char *phase, size_t units)
{
    (void) units;
    ImageStyleProbe *probe = opaque;
    if (strcmp(phase, "image-style") != 0) return true;
    probe->calls++;
    return !probe->cancel;
}

static int test_image_style_scope(Budget *budget)
{
    char html[16000];
    size_t used = (size_t) snprintf(html, sizeof(html),
        "<!doctype html><style>.root{--ink:red}");
    for (unsigned i = 0; i < 64; i++)
        used += (size_t) snprintf(html + used, sizeof(html) - used,
            ".root .branch .leaf:not(.unused%u){color:var(--ink);padding:%upx}",
            i, i % 3);
    used += (size_t) snprintf(html + used, sizeof(html) - used,
        "</style><body class=root><div class=branch>");
    for (unsigned i = 0; i < 150; i++)
        used += (size_t) snprintf(html + used, sizeof(html) - used,
            "<span class=leaf>text</span>");
    PocDocument document = {0};
    Stylesheet sheet = {0};
    CHECK(document_parse(&document, budget, html, used, 17)
        && stylesheet_build(&sheet, budget, &document, 480));
    CHECK(sheet.count >= 64u);
    for (unsigned mode = 0; mode < 4; mode++) {
        ImageStyleProbe probe = { .cancel = mode == 1 };
        ImageResources images = {0};
        bool outer = mode == 2 && style_variable_cache_begin(&sheet, budget);
        CHECK(mode != 2 || outer);
        FetchScheduler *scheduler = fetch_scheduler_create(budget, 3, 12288);
        CHECK(scheduler != NULL);
        TilefinchPlatformServices services = { .context = &probe,
            .cooperate = image_style_probe_cooperate };
        tilefinch_platform_set_services(&services);
        if (mode == 3) budget_inject_failure_after(budget, 0);
        bool loaded = images_load_external(&document, &sheet, &images, budget,
            "https://resource.test/", "https://resource.test/", NULL,
            1, 4096, 4096, 4096, 1000, scheduler, NULL);
        tilefinch_platform_set_services(NULL);
        budget_clear_failure_injection(budget);
        fetch_scheduler_destroy(scheduler);
        CHECK(loaded == !probe.cancel && probe.calls != 0
            && sheet.selector_cooperate == NULL
            && sheet.variable_cache_peak_bytes != 0);
        CHECK((style_variable_cache_bytes(&sheet) != 0) == outer);
        if (outer) style_variable_cache_end(&sheet);
        images_destroy(&images);
    }
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    return budget->current != 0;
}

static bool test_image_virtual_cancel_bound(Budget *budget)
{
    static const char html[] =
        "<!doctype html><body><img src=/cancel.svg>";
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    ImageResources images = {0};
    char error[256] = {0};
    bool ok = document_parse(&document, budget, html, sizeof(html) - 1, 17)
        && stylesheet_build(&stylesheet, budget, &document, 480)
        && fetch_trace_replay_begin(
            TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-image-cancel",
            error, sizeof(error))
        && images_load_external(
            &document, &stylesheet, &images, budget,
            "https://image-cancel.test/", "https://image-cancel.test/", NULL,
            1, 4096, 4096, 4096,
            15000, NULL, NULL)
        && images.count == 0 && images.stats.failed == 1
        && images.stats.deadline_cancelled == 1
        /* 256 is the idle-poll ceiling; the extra one is the checkpoint
           each completed request now takes so a burst of completions cannot
           chain their decodes into one un-yielding stretch. */
        && images.stats.cooperative_yields <= 257
        && images.stats.work_units < 400;
    fetch_trace_end();
    images_destroy(&images);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    return ok && budget->current == 0;
}

/* A finite replay delay advances even before response bytes arrive. Keep
   ordinary and generated backgrounds on the same bounded ownership path. */
static bool test_image_virtual_delayed_progress(Budget *budget)
{
    static const char html[] =
        "<!doctype html><style>"
        "#header .wordmark a{color:transparent;font:0/0 a;display:block;"
        "width:80px;height:44px;background-image:url(/delayed.svg);"
        "background-size:80px 20px;background-position:center center;"
        "background-repeat:no-repeat}"
        "#generated:before{content:'';display:block;width:8px;height:8px;"
        "background-image:url(/delayed.svg)}"
        "#hidden{display:none;background-image:url(/never.svg)}"
        "</style><body><div id=header><h2 class=wordmark>"
        "<a id=logo href=/>Brand</a></h2></div><div id=generated></div>"
        "<div id=hidden></div><img id=picture src=/delayed.svg>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    ImageResources images = {0};
    char error[256] = {0};
    bool ready = document_parse(
            &document, budget, html, sizeof(html) - 1, 17)
        && stylesheet_build(&sheet, budget, &document, 480)
        && fetch_trace_replay_begin(
            TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-image-delayed-progress",
            error, sizeof(error));
    bool loaded = ready && images_load_external(
        &document, &sheet, &images, budget,
        "https://image-progress.test/", "https://image-progress.test/", NULL,
        3, 4096, 4096, 4096, 15000, NULL, NULL);
    lxb_dom_node_t *root = document.html == NULL ? NULL
        : lxb_dom_interface_node(document.html);
    const ImageResource *logo = images_find_background_node(
        &images, find_id(root, "logo"));
    const ImageResource *generated = images_find_pseudo_background(
        &images, find_id(root, "generated"), PSEUDO_BEFORE);
    const ImageResource *picture = images_find_node(
        &images, find_id(root, "picture"));
    bool ok = loaded && images.count == 3 && images.stats.attempted == 1
        && images.stats.failed == 0 && images.stats.deadline_cancelled == 0
        && images.stats.cooperative_yields > 256
        && images.stats.cooperative_yields < 700
        && image_resource_available(logo)
        && image_resource_available(generated)
        && image_resource_available(picture);
    if (!ok) fprintf(stderr,
        "delayed image progress: ready=%d loaded=%d count=%zu attempts=%zu "
        "failed=%zu deadline=%zu yields=%zu resources=%d/%d/%d error=%s\n",
        ready, loaded, images.count, images.stats.attempted,
        images.stats.failed, images.stats.deadline_cancelled,
        images.stats.cooperative_yields, image_resource_available(logo),
        image_resource_available(generated), image_resource_available(picture),
        error);
    if (ready) fetch_trace_end();
    images_destroy(&images);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    return ok && budget->current == 0;
}

static bool test_zero_font_background_anchor_paints(Budget *budget,
                                                  unsigned mode)
{
    bool generated_stack = mode == 2;
    char html[2048];
    const char *pseudo = generated_stack
        ? "#header .wordmark:after{content:'';display:block;position:absolute;"
          "top:0;left:0;width:80px;height:43px;background:blue;z-index:-1}"
          "#header .wordmark:before{content:'';display:block;position:absolute;"
          "top:20px;left:0;width:4px;height:4px;background:lime;z-index:1}"
        : "";
    int length = snprintf(html, sizeof(html),
        "<!doctype html><style>body{margin:0;background:white}"
        "#header{height:44px;width:480px;position:fixed;top:0;left:0;"
        "z-index:20;background:#333}"
        "#header .wordmark{margin:0;float:left;position:relative}"
        "%s"
        "#header .wordmark a{color:transparent;font:0/0 a;display:block;"
        "height:44px;background-position:center center;"
        "background-repeat:no-repeat%s"
        "width:80px;background-image:url(\"data:image/svg+xml,"
        "%%3Csvg xmlns='http://www.w3.org/2000/svg' width='8' height='8'%%3E"
        "%%3Crect width='8' height='8' fill='red'/%%3E%%3C/svg%%3E\");"
        "background-size:80px 20px%s}</style><body><div id=header>"
        "<h2 class=wordmark><a id=logo href=/>Brand</a></h2></div>",
        pseudo, mode == 0 ? "}#header .wordmark a{" : ";",
        generated_stack ? ";background-position:center center;background-repeat:no-repeat"
                       : mode == 3 ? ";background-size:10px invalid"
                       : mode == 4 ? ";background:no-repeat center/auto 20px "
                         "url(\"data:image/svg+xml,"
                         "%3Csvg xmlns='http://www.w3.org/2000/svg' width='8' height='8'%3E"
                         "%3Crect width='8' height='8' fill='red'/%3E%3C/svg%3E\"),"
                         "linear-gradient(transparent,transparent)" : "");
    if (length < 0 || (size_t) length >= sizeof(html)) return false;
    PocDocument document = {0};
    Stylesheet sheet = {0};
    ImageResources images = {0};
    LayoutDocument layout = {0};
    TileCache cache = {0};
    uint16_t *frame = NULL;
    bool ok = document_parse(&document, budget, html, (size_t) length, 17)
        && stylesheet_build(&sheet, budget, &document, 480)
        && images_load_external(&document, &sheet, &images, budget,
            "https://wordmark.test/", "https://wordmark.test/", NULL,
            1, 4096, 4096, 4096, 1000, NULL, NULL)
        && layout_build(&layout, budget, &document, &sheet, NULL, &images, 480);
    lxb_dom_node_t *node = document.html == NULL ? NULL
        : find_id(lxb_dom_interface_node(document.html), "logo");
    const ImageResource *logo = images_find_background_node(&images, node);
    const DrawCommand *image = NULL;
    for (size_t i = 0; i < layout.count; i++) {
        if (layout.commands[i].type == DRAW_IMAGE
            && layout.commands[i].image == logo) image = &layout.commands[i];
    }
    ok = ok && image_resource_available(logo) && image != NULL
        && image->x == 0 && image->y == 0
        && image->width == 80 && image->height == 44;
    if (ok) frame = budget_malloc(budget, 480u * 272u * sizeof(*frame));
    ok = ok && frame != NULL && tile_cache_init(&cache, budget, &layout, 8)
        && tile_cache_set_frame(&cache, frame, 480u * 272u)
        && tile_cache_render_frame(&cache, 0, 480, 272, NULL)
        && frame[20u * 480u + 40u] == UINT16_C(0xf800)
        && (!generated_stack || frame[21u * 480u + 1u] == UINT16_C(0x07e0))
        && frame[5u * 480u + 40u] != UINT16_C(0xf800)
        && frame[38u * 480u + 40u] != UINT16_C(0xf800)
        && (mode != 4 || (frame[20u * 480u + 32u] == UINT16_C(0xf800)
                         && frame[20u * 480u + 25u] != UINT16_C(0xf800)))
        && (!generated_stack || (frame[5u * 480u + 40u] == UINT16_C(0x001f)
                                && frame[38u * 480u + 40u] == UINT16_C(0x001f)));
    if (!ok && frame != NULL) fprintf(stderr,
        "zero-font pixels stack=%d center=%04x front=%04x top=%04x bottom=%04x\n",
        generated_stack, frame[20u * 480u + 40u], frame[21u * 480u + 1u],
        frame[5u * 480u + 40u], frame[38u * 480u + 40u]);
    if (!ok) fprintf(stderr,
        "zero-font background: available=%d command=%d geometry=%d,%d %dx%d\n",
        image_resource_available(logo), image != NULL,
        image == NULL ? -1 : image->x, image == NULL ? -1 : image->y,
        image == NULL ? -1 : image->width, image == NULL ? -1 : image->height);
    tile_cache_destroy(&cache);
    budget_free(budget, frame);
    layout_destroy(&layout);
    /* Refusal while admitting transient pseudo stacking contexts and their
       paint tree must leave the loaded pixels and all source owners intact. */
    size_t resident = budget->current;
    for (size_t fail = 0; fail < 48; fail++) {
        LayoutDocument candidate = {0};
        budget_inject_failure_after(budget, fail);
        (void) layout_build(&candidate, budget, &document, &sheet,
                           NULL, &images, 480);
        budget_clear_failure_injection(budget);
        layout_destroy(&candidate);
        ok = ok && budget->current == resident
            && image_resource_available(logo);
    }
    images_destroy(&images);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    return ok && budget->current == 0;
}

static bool test_generated_pseudo_opacity(Budget *budget)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0;background:black}"
        "div{position:absolute;top:0;width:20px;height:20px}"
        "div:before{content:'';display:block;width:20px;height:20px;background:red}"
        "#normal{left:0}#hidden{left:40px}#half{left:80px}#parent{left:120px;opacity:.5}"
        "#hidden:before{opacity:0}#half:before{opacity:.5}</style>"
        "<body><div id=normal></div><div id=hidden></div>"
        "<div id=half></div><div id=parent></div>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    LayoutDocument layout = {0};
    TileCache cache = {0};
    uint16_t *frame = NULL;
    bool ok = document_parse(&document, budget, html, sizeof(html) - 1, 17)
        && stylesheet_build(&sheet, budget, &document, 480)
        && layout_build(&layout, budget, &document, &sheet, NULL, NULL, 480);
    if (ok) frame = budget_malloc(budget, 480u * 272u * sizeof(*frame));
    ok = ok && frame != NULL && tile_cache_init(&cache, budget, &layout, 8)
        && tile_cache_set_frame(&cache, frame, 480u * 272u)
        && tile_cache_render_frame(&cache, 0, 480, 272, NULL)
        && frame[10u * 480u + 10u] == UINT16_C(0xf800)
        && frame[10u * 480u + 50u] == 0
        && frame[10u * 480u + 90u] != 0
        && frame[10u * 480u + 90u] != UINT16_C(0xf800)
        && frame[10u * 480u + 130u] == frame[10u * 480u + 90u];
    if (!ok && frame != NULL) fprintf(stderr,
        "pseudo opacity: default=%04x hidden=%04x half=%04x parent=%04x\n",
        frame[10u * 480u + 10u], frame[10u * 480u + 50u],
        frame[10u * 480u + 90u], frame[10u * 480u + 130u]);
    tile_cache_destroy(&cache);
    budget_free(budget, frame);
    layout_destroy(&layout);
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    return ok && budget->current == 0;
}

static bool test_generated_literal_storage_bounds(Budget *budget)
{
    static const char html[] = "<!doctype html><body><span id=target></span>";
    PocDocument document = {0};
    Stylesheet sheet = {0};
    bool ok = document_parse(&document, budget, html, sizeof(html) - 1, 17)
        && stylesheet_build(&sheet, budget, &document, 480);
    lxb_dom_node_t *target = document.html == NULL ? NULL
        : find_id(lxb_dom_interface_node(document.html), "target");
    if (!ok || target == NULL) goto done;
    char css[160];
    for (unsigned i = 0; ok && i < 96; i++) {
        int count = snprintf(css, sizeof(css),
            ".s%u:before{content:'s%03u'}", i, i);
        ok = count > 0 && stylesheet_add_css(&sheet, css, (size_t) count);
    }
    static const char plus[] = "#target:before{content:'+'}";
    ok = ok && stylesheet_add_css(&sheet, plus, sizeof(plus) - 1);
    ComputedStyle parent = style_for_node(&sheet, target, NULL);
    ComputedStyle pseudo = style_for_pseudo(&sheet, target, PSEUDO_BEFORE, &parent);
    ok = ok && sheet.generated_text_count == 97
        && sheet.generated_text_bytes == 482
        && pseudo.generated_text_length == 1
        && pseudo.generated_text != NULL && pseudo.generated_text[0] == '+';
    const char *retained = pseudo.generated_text;
    static const char duplicate[] = ".duplicate:after{content:'s000'}";
    ok = ok && stylesheet_add_css(&sheet, duplicate, sizeof(duplicate) - 1)
        && sheet.generated_text_count == 97 && retained[0] == '+';
    stylesheet_destroy(&sheet);

    /* Many texts and long ones all stay, up to the length of one. */
    if (!ok) goto done;
    ok = ok && stylesheet_build(&sheet, budget, &document, 480);
    if (!ok) goto done;
    for (unsigned i = 0; ok && i < 2000u; i++) {
        int count = snprintf(css, sizeof(css),
            ".literal%u:before{content:'%04x'}", i, i);
        ok = count > 0 && stylesheet_add_css(&sheet, css, (size_t) count);
    }
    ok = ok && sheet.generated_text_count == 2000u;
    static char long_css[STYLE_GENERATED_TEXT_LENGTH_LIMIT + 64u];
    static const char opening[] = "#target:before{content:'";
    static const size_t lengths[] = {
        63u, 64u, 300u, 5000u, STYLE_GENERATED_TEXT_LENGTH_LIMIT + 20u
    };
    for (size_t i = 0; ok && i < sizeof(lengths) / sizeof(lengths[0]); i++) {
        size_t length = sizeof(opening) - 1u;
        memcpy(long_css, opening, length);
        memset(long_css + length, 'a' + (int) i, lengths[i]);
        length += lengths[i];
        long_css[length++] = '\'';
        long_css[length++] = '}';
        size_t kept = lengths[i] < STYLE_GENERATED_TEXT_LENGTH_LIMIT
            ? lengths[i] : STYLE_GENERATED_TEXT_LENGTH_LIMIT;
        ok = stylesheet_add_css(&sheet, long_css, length);
        parent = style_for_node(&sheet, target, NULL);
        pseudo = style_for_pseudo(&sheet, target, PSEUDO_BEFORE, &parent);
        if (!ok || pseudo.generated_text_length != kept)
            fprintf(stderr, "generated text of %zu bytes: %u\n", lengths[i],
                    (unsigned) pseudo.generated_text_length);
        ok = ok && pseudo.generated_text_length == kept
            && pseudo.generated_text != NULL
            && pseudo.generated_text[kept - 1u] == (char) ('a' + i);
    }
    stylesheet_destroy(&sheet);

    if (!ok) goto done;
    size_t resident = budget->current;
    for (size_t fail = 0; fail < 48; fail++) {
        Stylesheet candidate = {0};
        bool built = stylesheet_build(&candidate, budget, &document, 480);
        budget_inject_failure_after(budget, fail);
        if (built) (void) stylesheet_add_css(&candidate, plus, sizeof(plus) - 1);
        budget_clear_failure_injection(budget);
        stylesheet_destroy(&candidate);
        ok = ok && budget->current == resident;
    }
done:
    stylesheet_destroy(&sheet);
    document_destroy(&document);
    return ok && budget->current == 0;
}

static uint64_t test_image_progress_clock(void *opaque)
{
    uint64_t *now = opaque;
    *now += UINT64_C(250000000);
    return *now;
}

static bool test_image_request_no_progress_bound(Budget *budget)
{
    static const char html[] =
        "<!doctype html><body><img src=/cancel.svg>";
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    ImageResources images = {0};
    char error[256] = {0};
    uint64_t clock = 0;
    TilefinchPlatformServices services = {
        .context = &clock,
        .monotonic_time_ns = test_image_progress_clock
    };
    bool ready = document_parse(
            &document, budget, html, sizeof(html) - 1, 17)
        && stylesheet_build(&stylesheet, budget, &document, 480)
        && fetch_trace_replay_begin(
            TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-image-cancel",
            error, sizeof(error));
    if (ready) tilefinch_platform_set_services(&services);
    bool loaded = ready && images_load_external(
        &document, &stylesheet, &images, budget,
        "https://image-cancel.test/", "https://image-cancel.test/", NULL,
        1, 4096, 4096, 4096, 15000, NULL, NULL);
    tilefinch_platform_set_services(NULL);
    bool ok = loaded && images.count == 0 && images.stats.failed == 1
        && images.stats.no_progress_cancelled == 1
        && images.stats.deadline_cancelled == 0
        && images.stats.maximum_no_progress_ms >= 3000
        && images.stats.cooperative_yields < 16;
    if (ready) fetch_trace_end();
    images_destroy(&images);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    return ok && budget->current == 0;
}

static bool test_image_request_policy_and_cookies(Budget *budget)
{
    static const char html[] =
        /* The authored HTTP image must be upgraded to the HTTPS replay. A
           failed HTTPS attempt must never retry this original URL. */
        "<!doctype html><body>"
        "<img src='http://assets-image.test/policy.svg'>";
    static const char document_url[] =
        "https://page-image.test/document";
    static const char asset_base_url[] =
        "https://assets-image.test/root/";
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    ImageResources images = {0};
    BrowserSession session = {0};
    char error[256] = {0};
    char cookies[4096] = {0};
    TilefinchRequestContext image_context = {
        .target_url = "https://assets-image.test/policy.svg",
        .initiator_url = document_url,
        .top_level_url = document_url,
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_IMAGE
    };
    TilefinchRequestContext cache_context = image_context;
    cache_context.target_url =
        "http://assets-image.test/policy.svg";
    bool ok = document_parse(
            &document, budget, html, sizeof(html) - 1, 17)
        && stylesheet_build(&stylesheet, budget, &document, 480)
        && browser_session_init(&session, budget, 64 * 1024)
        && browser_session_cookie_set_http_context(
            &session, &image_context,
            "asset_auth=1; Path=/; Secure; SameSite=None; Partitioned")
        && fetch_trace_replay_begin(
#if defined(TILEFINCH_DISABLE_GIF)
            TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-image-policy-no-gif",
#else
            TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-image-policy",
#endif
            error, sizeof(error))
        && images_load_external(
            &document, &stylesheet, &images, budget, asset_base_url,
            document_url, NULL, 1, 4096, 4096, 4096,
            1000, NULL, &session)
        && images.count == 1 && images.stats.loaded == 1
        && browser_session_cookie_header_context(
            &session, &image_context, cookies, sizeof(cookies))
        && strstr(cookies, "image_seen=x") != NULL;
    const BrowserCacheEntry *cached_image = NULL;
    ok = ok
        && browser_session_cache_lookup(
               &session, cache_context.target_url) == NULL
        && browser_session_cache_match_resource(
               &session, cache_context.target_url, &cache_context,
               tilefinch_platform_monotonic_time_ns(), &cached_image)
               == BROWSER_CACHE_FRESH
        && cached_image != NULL && cached_image->resource_grant_valid
        && cached_image->resource_grant.destination
               == TILEFINCH_DESTINATION_IMAGE
        && cached_image->body != NULL
        && cached_image->data == cached_image->body->data
        && cached_image->body->references == 1;
    if (!ok) {
        fprintf(stderr,
                "mixed image diagnostic replay='%s' images=%zu loaded=%zu "
                "failed=%zu cookies='%s' cache=%p\n",
                error, images.count, images.stats.loaded,
                images.stats.failed, cookies, (const void *) cached_image);
    }
    fetch_trace_end();
    images_destroy(&images);
    browser_session_destroy(&session);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    return ok && budget->current == 0;
}

static bool test_decoded_image_cache_partition_and_lifetime(Budget *budget)
{
    static const char page_url[] = "https://page-image.test/document";
    static const char image_url[] = "https://assets-image.test/thumb.jpg";
    static const unsigned char encoded[] = {0xff, 0xd8, 1, 2, 3, 0xff, 0xd9};
    BrowserSession session = {0};
    TilefinchRequestContext context = {
        .target_url = image_url,
        .initiator_url = page_url,
        .top_level_url = page_url,
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_IMAGE
    };
    TilefinchResourceGrant grant = {
        .destination = TILEFINCH_DESTINATION_IMAGE,
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .final_same_origin = false,
        .final_same_site = false,
        .cors_validated = false
    };
    bool ok = browser_session_init(&session, budget, 64u * 1024u);
    unsigned char *source_copy = ok
        ? budget_malloc(budget, sizeof(encoded)) : NULL;
    if (source_copy != NULL) memcpy(source_copy, encoded, sizeof(encoded));
    BrowserSharedBody *source = source_copy == NULL ? NULL
        : browser_shared_body_take(budget, source_copy, sizeof(encoded));
    ok = ok && source != NULL
        && browser_session_cache_put_http_shared_resource(
            &session, image_url, source, NULL, NULL, "image/jpeg",
            "immutable", NULL, 0, &context, &grant);
    if (source != NULL) browser_shared_body_release(source);

    unsigned char *rgba = ok ? budget_malloc(budget, 2u * 2u * 4u) : NULL;
    if (rgba != NULL) memset(rgba, 0x5a, 2u * 2u * 4u);
    BrowserSharedBody *pixels = rgba == NULL ? NULL
        : browser_shared_body_take(budget, rgba, 2u * 2u * 4u);
    const BrowserCacheEntry *cached = NULL;
    ok = ok && pixels != NULL
        && browser_session_cache_match_resource(
            &session, image_url, &context,
            tilefinch_platform_monotonic_time_ns(), &cached)
               == BROWSER_CACHE_FRESH
        && cached != NULL
        && browser_session_decoded_image_put(
            &session, image_url, &context, cached->data, cached->length,
            pixels, 8, 8, 2, 2, false, false);
    if (pixels != NULL) browser_shared_body_release(pixels);

    BrowserDecodedImage decoded = {0};
    cached = NULL;
    ok = ok && browser_session_cache_match_resource(
            &session, image_url, &context,
            tilefinch_platform_monotonic_time_ns(), &cached)
               == BROWSER_CACHE_FRESH
        && cached != NULL
        && browser_session_decoded_image_acquire(
            &session, image_url, &context, cached->data, cached->length,
            &decoded)
        && decoded.pixels != NULL && decoded.pixels->length == 16u
        && decoded.source_width == 8 && decoded.source_height == 8
        && decoded.width == 2 && decoded.height == 2
        && decoded.pixels->data[0] == 0x5a;
    if (decoded.pixels != NULL) browser_shared_body_release(decoded.pixels);

    TilefinchRequestContext other_partition = context;
    other_partition.top_level_url = "https://other-page.test/";
    other_partition.initiator_url = other_partition.top_level_url;
    decoded = (BrowserDecodedImage) {0};
    ok = ok && !browser_session_decoded_image_acquire(
        &session, image_url, &other_partition,
        cached == NULL ? encoded : cached->data,
        cached == NULL ? sizeof(encoded) : cached->length, &decoded);

    browser_session_destroy(&session);
    return ok && budget->current == 0;
}

static const char page[] =
    "<!doctype html><title>Test</title><style>"
    "body{background:#ffffff;color:#000000;padding:4px}"
    ".box{background:#eee8f8;padding:5px;margin:3px}h1{color:#253a67}"
    "</style><body><h1>Stage one</h1><div class=box>"
    "This malformed-ish page <b>still parses and wraps across a narrow device."
    "</div><p>Second <a href='/next'>link for scrolling</a>.</p>"
    "<script>const xs=[1,2,3].map(x=>x*2);globalThis.pocSummary="
    "`${document.title}:${xs.join('-')}:`;</script>";

static bool attribute_equals(lxb_dom_node_t *node, const char *name,
                             const char *wanted)
{
    size_t length = 0;
    const char *value = document_attribute(node, name, &length);
    size_t wanted_length = strlen(wanted);
    return value != NULL && length == wanted_length
           && memcmp(value, wanted, length) == 0;
}

typedef struct {
    ScriptRuntime *target;
    ScriptResult *result;
} MessageTestTarget;

typedef struct {
    size_t calls;
    long last_target;
} MessageOpaqueProbe;

static bool count_test_message(void *opaque, ScriptRuntime *source,
                               long target_frame_handle,
                               const char *json,
                               const char *target_origin,
                               const char *task_kind,
                               uint64_t task_sequence,
                               const uint8_t *key_bytes, size_t key_length)
{
    (void) source;
    (void) json; (void) target_origin;
    (void) task_kind; (void) task_sequence;
    if (key_bytes != NULL || key_length != 0) return false;
    MessageOpaqueProbe *probe = opaque;
    if (probe == NULL) return false;
    probe->calls++;
    probe->last_target = target_frame_handle;
    return true;
}

static bool forward_test_message(void *opaque, ScriptRuntime *source,
                                 long target_frame_handle,
                                 const char *json,
                                 const char *target_origin,
                                 const char *task_kind,
                                 uint64_t task_sequence,
                                 const uint8_t *key_bytes, size_t key_length)
{
    (void) source; (void) target_frame_handle; (void) target_origin;
    (void) task_kind; (void) task_sequence;
    MessageTestTarget *target = opaque;
    return script_runtime_dispatch_message_with_keys(
        target->target, json, "https://child.test", 7, key_bytes, key_length,
        target->result);
}

/* Appends a message to the owner queue as navigation_queue_frame_message
   would, with bytes no page encoder produces. Key bytes trail the JSON's
   NUL, as in the real queue. */
static bool queue_raw_frame_message(NavigationSession *session,
                                    ScriptRuntime *source,
                                    long source_handle,
                                    uint64_t source_generation,
                                    long target_handle,
                                    uint64_t target_generation,
                                    const char *json,
                                    const uint8_t *key_bytes,
                                    size_t key_length)
{
    if (session->page.message_count >= NAVIGATION_MESSAGE_LIMIT) return false;
    NavigationMessage *message =
        &session->page.messages[session->page.message_count];
    size_t length = strlen(json);
    *message = (NavigationMessage) {0};
    message->json = budget_malloc_category(
        session->budget, BUDGET_CATEGORY_NAVIGATION, length + 1 + key_length);
    message->target_origin = budget_malloc_category(
        session->budget, BUDGET_CATEGORY_NAVIGATION, 2);
    if (message->json == NULL || message->target_origin == NULL) return false;
    memcpy(message->json, json, length + 1);
    if (key_length != 0) {
        message->key_offset = length + 1;
        memcpy(message->json + length + 1, key_bytes, key_length);
        message->key_length = key_length;
    }
    memcpy(message->target_origin, "*", 2);
    message->source = source;
    message->source_frame_handle = source_handle;
    message->source_generation = source_generation;
    message->target_frame_handle = target_handle;
    message->target_generation = target_generation;
    snprintf(message->source_origin, sizeof(message->source_origin),
             "https://frame-owner.test");
    message->sequence = ++session->next_frame_message_sequence;
    session->page.message_count++;
    return true;
}

static uint64_t test_platform_wall(void *context)
{
    return *(const uint64_t *) context;
}

static uint64_t test_platform_monotonic(void *context)
{
    return *(const uint64_t *) context + 1;
}

static uint64_t test_platform_monotonic_us(void *context)
{
    return *(const uint64_t *) context + 2;
}

static bool test_platform_random(void *context, void *data, size_t length)
{
    (void) context;
    memset(data, 0xa5, length);
    return true;
}

static bool test_platform_asset(void *context, Budget *budget,
                                const char *path, size_t maximum_bytes,
                                unsigned char **data, size_t *length)
{
    (void) context;
    if (strcmp(path, "test.asset") != 0 || maximum_bytes < 3) return false;
    *data = budget_malloc(budget, 3);
    if (*data == NULL) return false;
    memcpy(*data, "PSP", 3);
    *length = 3;
    return true;
}

static bool test_platform_input(void *context, TilefinchPlatformInput *input)
{
    (void) context;
    *input = (TilefinchPlatformInput) {
        .buttons = 0x1234, .analog_x = -7, .analog_y = 9
    };
    return true;
}

static bool test_platform_present(void *context, const uint16_t *pixels,
                                  size_t width, size_t height, size_t stride)
{
    (void) context;
    return pixels[0] == 0xbeef && width == 1 && height == 1 && stride == 1;
}

static bool test_platform_cooperate(void *context, const char *phase,
                                    size_t completed_work_units)
{
    (void) context;
    return strcmp(phase, "test") == 0 && completed_work_units == 7;
}

typedef struct {
    size_t calls;
    size_t index_calls;
    size_t resource_calls;
    size_t script_calls;
    size_t style_calls;
    size_t cancel_at;
    size_t cancel_index_at;
    size_t cancel_resource_at;
    size_t cancel_script_at;
    size_t cancel_style_at;
} LayoutCooperateProbe;

static uint32_t late_init_text_color(const LayoutDocument *layout,
                                     const char *text)
{
    size_t length = strlen(text);
    for (size_t i = 0; i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (command->type == DRAW_TEXT && command->text_length == length
            && memcmp(command->text, text, length) == 0) return command->color;
    }
    return UINT32_MAX;
}

/* Constructed stylesheets (Lit's static styles, shared through
   adoptedStyleSheets). Each script leaves its verdict in pocSummary. */
static bool constructed_sheet_step(NavigationSession *navigation,
                                   const char *script, const char *expected)
{
    bool ok = svg_presentation_step(navigation, script);
    const char *summary = navigation->page.script_result.summary;
    if (!ok || strcmp(summary, expected) != 0) {
        fprintf(stderr, "constructed sheet step: ok=%d summary=%s error=%s "
                "navigation=%s\n", (int) ok, summary,
                navigation->page.script_result.error, navigation->last_error);
        return false;
    }
    return true;
}

/* Constructed-sheet steps build and parse sheets of a few hundred
   kilobytes under the session's 1 s script watchdog. That is a backstop,
   not the subject, but with the real clock a loaded host stretched one
   step past it and the step ended "InternalError: interrupted". These
   sessions run on a counting clock (1 us per read) from open to close, so
   the watchdog and the layout slices count clock reads instead. */
static TestCountingClock constructed_sheet_clock;
static const TilefinchPlatformServices constructed_sheet_clock_services = {
    .context = &constructed_sheet_clock,
    .wall_time_ns = test_counting_clock_wall_ns,
    .monotonic_time_ns = test_counting_clock_ns
};

static void constructed_sheet_close(NavigationSession *navigation)
{
    navigation_destroy(navigation);
    tilefinch_platform_set_services(NULL);
}

static bool constructed_sheet_open(NavigationSession *navigation,
                                   Budget *budget, const char *body)
{
    constructed_sheet_clock = (TestCountingClock) {.step_ns = UINT64_C(1000)};
    tilefinch_platform_set_services(&constructed_sheet_clock_services);
    char html[16384];
    int used = snprintf(html, sizeof(html),
        "<!doctype html><style>p{color:#000000}x-host{display:block}"
        "</style><body>%s", body);
    if (used <= 0 || (size_t) used >= sizeof(html)) return false;
    for (size_t i = 0; i < 40; i++) {
        int n = snprintf(html + used, sizeof(html) - (size_t) used,
                         "<p>FILLER</p>");
        if (n <= 0 || (size_t) n >= sizeof(html) - (size_t) used) return false;
        used += n;
    }
    return svg_presentation_open(navigation, budget, html);
}

/* A user-CSS transaction parks the incumbent sheet where the reclaim hook
   cannot reach it: its style-attribute memo is freed when the transaction
   opens, and a rollback brings the sheet back without one (rebuilt on use). */
static bool test_user_css_transaction_drops_inline_memo(Budget *budget)
{
    size_t baseline = budget->current;
    static NavigationSession navigation;
    bool ok = constructed_sheet_open(&navigation, budget,
        "<p style='color:#00ff00'>INLINE</p>");
    ok = ok && navigation.page.stylesheet.inline_scans != NULL;
    static const char css[] = "body{color:#123456}";
    const int owed[] = {11, 12, 17, 18};
    memcpy(navigation.owed_damage, owed, sizeof(owed));
    navigation.owed_layout_damage = false;
    size_t generation = navigation.incremental_relayouts;
    NavigationUserCssTransaction *transaction = ok
        ? navigation_apply_user_css_begin(&navigation, css, sizeof(css) - 1u)
        : NULL;
    ok = ok && transaction != NULL;
    if (transaction != NULL) {
        bool unpublished = navigation.incremental_relayouts == generation;
        /* A second candidate cannot take ownership of the first while
           the host is still deciding whether it can display that one. */
        NavigationUserCssTransaction *nested = navigation_apply_basic_presentation_begin(
            &navigation, css, sizeof(css) - 1u, false, false);
        if (nested) {
            fprintf(stderr, "Basic accepted during pending presentation\n");
            navigation_apply_user_css_rollback(&navigation, nested);
            ok = false;
        }
        ok = navigation_apply_user_css_rollback(&navigation, transaction) && ok;
        if (!unpublished || navigation.incremental_relayouts != generation
            || navigation.owed_layout_damage
            || memcmp(navigation.owed_damage, owed, sizeof(owed))) {
            fprintf(stderr, "rejected presentation published damage\n");
            ok = false;
        }
    }
    if (ok && navigation.page.stylesheet.inline_scans != NULL) {
        fprintf(stderr, "rolled-back sheet kept its inline memo\n");
        ok = false;
    }
    ok = ok && late_init_text_color(&navigation.page.layout, "INLINE")
        == 0x00ff00;
    if (ok) {
        transaction = navigation_apply_basic_presentation_begin(
            &navigation, css, sizeof(css) - 1u, false, false);
        ok = transaction && navigation_apply_user_css_rollback(&navigation, transaction)
            && !navigation.page.basic_presentation
            && late_init_text_color(&navigation.page.layout, "INLINE") == 0x00ff00;
    }
    constructed_sheet_close(&navigation);
    return ok && budget->current == baseline;
}

/* Real browsers have no rule cap: a Lit component whose shared sheet has
   more than 1,024 rules must still render, and insertRule must keep
   working past that count. A Tailwind escape (\') is not a quote. */
static bool test_constructed_sheet_without_rule_cap(Budget *budget)
{
    size_t baseline = budget->current;
    static NavigationSession navigation;
    bool ok = constructed_sheet_open(&navigation, budget,
        "<x-host id=host></x-host><p class=r1400>DOC1400</p>"
        "<p class=\"tw['a']\">ESCAPED</p>");
    ok = ok && constructed_sheet_step(&navigation,
        "(()=>{const host=document.getElementById('host');"
        "const root=host.attachShadow({mode:'open'});"
        "root.innerHTML='<p class=r1400>SHADOW1400</p>';"
        "let css='';"
        "for(let i=0;i<1500;i++)css+='.r'+i+'{color:#'"
        "+(i===1400?'0000ff':'ff0000')+'}';"
        "const sheet=new CSSStyleSheet(),escaped=new CSSStyleSheet();"
        "let errors=[];"
        "try{sheet.replaceSync(css)}catch(error){errors.push(error.message)}"
        "try{escaped.replaceSync(String.raw`.tw\\[\\'a\\'\\]{color:#0000ff}`)}"
        "catch(error){errors.push(error.message)}"
        "root.adoptedStyleSheets=[sheet];"
        "document.adoptedStyleSheets=[sheet,escaped];"
        "const replaced=sheet.cssRules.length===1500"
        "&&escaped.cssRules.length===1;let at=-1;"
        "try{at=sheet.insertRule('.late{color:#00ff00}',1500)}"
        "catch(error){errors.push(error.message)}"
        "const inserted=at===1500&&sheet.cssRules.length===1501"
        "&&sheet.cssRules[1500].selectorText==='.late';"
        "if(inserted)sheet.deleteRule(1500);"
        "const grown=new CSSStyleSheet();"
        "try{for(let i=0;i<1100;i++)grown.insertRule('.g'+i+'{color:red}',i)}"
        "catch(error){errors.push('grow:'+error.message)}"
        "const deleted=sheet.cssRules.length===1500"
        "&&sheet.cssRules[1499].selectorText==='.r1499';"
        "globalThis.pocSummary=replaced&&inserted&&deleted"
        "&&grown.cssRules.length===1100?'RULES-OK':"
        "'RULES-FAILED:'+JSON.stringify({errors,rules:sheet.cssRules.length,"
        "escaped:escaped.cssRules.length,grown:grown.cssRules.length})})()",
        "RULES-OK");
    uint32_t shadow = late_init_text_color(&navigation.page.layout,
                                           "SHADOW1400");
    uint32_t document_color = late_init_text_color(&navigation.page.layout,
                                                   "DOC1400");
    uint32_t escaped = late_init_text_color(&navigation.page.layout,
                                            "ESCAPED");
    if (ok && (shadow != 0x0000ff || document_color != 0x0000ff
               || escaped != 0x0000ff)) {
        fprintf(stderr, "constructed rule cap colours: shadow=%06x "
                "document=%06x escaped=%06x\n", (unsigned) shadow,
                (unsigned) document_color, (unsigned) escaped);
        ok = false;
    }
    constructed_sheet_close(&navigation);
    return ok && budget->current == baseline;
}

/* CSSOM edits preserve author DOM identities and source order. */
static bool test_cssom_rule_edits_preserve_dom(Budget *budget)
{
    size_t baseline = budget->current;
    static NavigationSession navigation;
    bool ok = constructed_sheet_open(&navigation, budget,
        "<style id=rules>.target{color:#ff0000}</style>"
        "<style>.target{color:#00ff00}</style>"
        "<p class=target>TARGET</p>");
    size_t dom_before = budget->categories[BUDGET_CATEGORY_DOM].current;
    ok = ok && constructed_sheet_step(&navigation,
        "(()=>{globalThis.owner=document.getElementById('rules');"
        "globalThis.sheet=owner.sheet;globalThis.text=owner.firstChild;"
        "const source=owner.textContent,observer=new MutationObserver(()=>{});"
        "observer.observe(owner,{childList:true,characterData:true,subtree:true});"
        "for(let i=0;i<700;i++)sheet.insertRule('.f'+i+'{width:'+i+'px}',sheet.cssRules.length);"
        "sheet.insertRule('.target{color:#0000ff}',sheet.cssRules.length);"
        "const unchanged=owner.textContent===source&&owner.firstChild===text"
        "&&observer.takeRecords().length===0&&owner.sheet===sheet"
        "&&sheet.cssRules.length===702;observer.disconnect();"
        "globalThis.pocSummary=unchanged?'CSSOM-OK':'CSSOM-FAILED'})()", "CSSOM-OK");
    /* Later author sources still win: edits keep the original source slot. */
    ok = ok && late_init_text_color(&navigation.page.layout, "TARGET") == 0x00ff00;
    size_t dom_after = budget->categories[BUDGET_CATEGORY_DOM].current;
    if (ok && dom_after > dom_before
        && dom_after - dom_before > 128u * 1024u) {
        fprintf(stderr, "CSSOM retained DOM grew %zu -> %zu\n", dom_before, dom_after);
        ok = false;
    }
    printf("CSSOM 700 edits: DOM current %zu -> %zu\n", dom_before, dom_after);
    ok = ok && constructed_sheet_step(&navigation,
        "owner.remove();sheet.deleteRule(701);"
        "sheet.insertRule('.target{color:#2468ac}',701);document.body.appendChild(owner);"
        "globalThis.pocSummary=owner.sheet===sheet&&owner.firstChild===text"
        "&&sheet.cssRules.length===702?'RECONNECTED':'RECONNECT-FAILED:'"
        "+JSON.stringify({sameSheet:owner.sheet===sheet,sameText:owner.firstChild===text,"
        "count:sheet.cssRules.length,source:owner.textContent})", "RECONNECTED");
    ok = ok && late_init_text_color(&navigation.page.layout, "TARGET") == 0x2468ac;
    /* Force another complete source/cache rebuild without a DOM source edit. */
    static const char user_css[] = ".unused-cssom-probe{color:#abcdef}";
    ok = ok && navigation_set_user_css(&navigation, user_css,
        sizeof(user_css)-1u);
    ok = ok && navigation_relayout(&navigation)
        && script_runtime_evaluate_diagnostic(navigation.page.runtime,
            "globalThis.pocSummary=sheet.cssRules.length===702?'REBUILT':'REBUILD-FAILED'",
            "<cssom-rebuild>", &navigation.page.script_result)
        && strcmp(navigation.page.script_result.summary, "REBUILT") == 0;
    ok = ok && late_init_text_color(&navigation.page.layout, "TARGET") == 0x2468ac;
    ok = ok && constructed_sheet_step(&navigation,
        "globalThis.clone=owner.cloneNode(true);document.body.appendChild(clone);"
        "globalThis.pocSummary=clone.sheet.cssRules.length===1"
        "&&sheet.cssRules.length===702?'CLONED':'CLONE-FAILED'", "CLONED");
    ok = ok && late_init_text_color(&navigation.page.layout, "TARGET") == 0xff0000;
    ok = ok && constructed_sheet_step(&navigation,
        "clone.remove();globalThis.pocSummary='UNCLONED'", "UNCLONED");
    ok = ok && late_init_text_color(&navigation.page.layout, "TARGET") == 0x2468ac;
    ok = ok && constructed_sheet_step(&navigation,
        /* An identical author data write must reset the CSSOM-only edits. */
        "text.data=text.data;globalThis.pocSummary=sheet.cssRules.length===1"
        "&&owner.sheet===sheet?'RESET':'RESET-FAILED'", "RESET");
    ok = ok && late_init_text_color(&navigation.page.layout, "TARGET") == 0xff0000;
    ok = ok && constructed_sheet_step(&navigation,
        "sheet.insertRule('.target{color:#0000ff}',1);"
        "owner.appendChild(document.createTextNode('.target{color:#123456}'));"
        "globalThis.pocSummary=owner.sheet.cssRules.length===2"
        "?'CHILD-RESET':'CHILD-RESET-FAILED'", "CHILD-RESET");
    ok = ok && late_init_text_color(&navigation.page.layout, "TARGET") == 0x123456;
    ok = ok && constructed_sheet_step(&navigation,
        "(()=>{const host=document.createElement('x-host');document.body.append(host);"
        "const root=host.attachShadow({mode:'open'});"
        "root.innerHTML='<style>.scoped{color:#ff0000}</style>'"
        "+'<p class=scoped>CSSOMSHADOW</p>';"
        "const style=root.querySelector('style'),child=style.firstChild;"
        "style.sheet.insertRule('.scoped{color:#0000ff}',1);"
        "const outside=document.createElement('p');outside.className='scoped';"
        "outside.textContent='CSSOMOUTSIDE';document.body.append(outside);"
        "globalThis.pocSummary=style.firstChild===child?'SHADOW-EDIT':'SHADOW-FAILED'})()",
        "SHADOW-EDIT");
    ok = ok && late_init_text_color(&navigation.page.layout, "CSSOMSHADOW") == 0x0000ff
        && late_init_text_color(&navigation.page.layout, "CSSOMOUTSIDE") != 0x0000ff;
    constructed_sheet_close(&navigation);
    return ok && budget->current == baseline;
}

static bool test_cssom_author_bounds(Budget *budget)
{
    size_t baseline = budget->current;
    char html[8192];
    size_t used = 0;
    for (size_t i = 0; i < 132; i++)
        used += (size_t) snprintf(html + used, sizeof(html) - used,
            "<style id=s%zu>.x{color:red}</style>", i);
    PocDocument document = {0};
    bool ok = document_parse(&document, budget, html, used, 17);
    static char payload[200u * 1024u];
    memset(payload, ' ', sizeof(payload));
    static const char small[] = ".x{color:blue}";
    for (size_t i = 0; ok && i < 132; i++) {
        char id[16];
        snprintf(id, sizeof(id), "s%zu", i);
        lxb_dom_node_t *node = find_id(lxb_dom_interface_node(document.html), id);
        const char *text = i < 6 ? payload : small;
        size_t length = i < 6 ? sizeof(payload) : sizeof(small)-1u;
        bool active = false;
        ok = document_cssom_sheet_set_text(&document, node, text, length,
            false, &active) && active;
    }
    /* Author sources are not newly limited to 128 sheets or 1 MiB total;
       their existing per-source JS quota and shared Budget remain bounds. */
    size_t before = budget->current;
    lxb_dom_node_t *node = ok ? find_id(lxb_dom_interface_node(document.html), "s0") : NULL;
    uint32_t revision = document_cssom_sheet_revision(node);
    ok = ok && !document_cssom_sheet_set_text(&document, node, small,
        DOCUMENT_CONSTRUCTED_TEXT_LIMIT + 1u, false, NULL)
        && budget->current == before
        && document_cssom_sheet_revision(node) == revision;
    document_destroy(&document);
    return ok && budget->current == baseline;
}

/* One rule goes into a sheet's text without the rest being written again,
   counted from the end in script's units, and never into other text. */
static bool test_cssom_text_insertion(Budget *budget)
{
    size_t baseline = budget->current;
    static const char html[] = "<style id=a>x</style>";
    static const char initial[] = "a{}\n.e::after{content:'\xe2\x80\xa2"
        "\xf0\x9f\x8e\x84'}\nz{}";
    static const char expected[] = "a{}\nm{}\n.e::after{content:'\xe2\x80\xa2"
        "\xf0\x9f\x8e\x84'}\nz{}\nl{}";
    PocDocument document = {0};
    bool ok = document_parse(&document, budget, html, sizeof(html) - 1u, 17);
    lxb_dom_node_t *node = ok
        ? find_id(lxb_dom_interface_node(document.html), "a") : NULL;
    bool active = false;
    ok = ok && !document_cssom_sheet_insert_text(&document, node, 0, 0, "m{}",
                                                 3, false, &active)
        && document_cssom_sheet_set_text(&document, node, initial,
               sizeof(initial) - 1u, false, &active);
    size_t held = budget->current;
    uint32_t revision = document_cssom_sheet_revision(node);
    /* "l{}" at the end, then "m{}" before the 26 units after "a{}\n". */
    ok = ok && document_cssom_sheet_insert_text(&document, node, revision, 0,
                                                "\nl{}", 4, false, &active)
        && active && document_cssom_sheet_revision(node) == revision + 1u
        && document_cssom_sheet_insert_text(&document, node, revision + 1u,
               sizeof(".e::after{content:'...'}\nz{}\nl{}") - 1u, "m{}\n", 4,
               false, &active)
        && budget->current == held;
    size_t length = 0;
    const char *text = document_cssom_sheet_text(node, &length);
    ok = ok && text != NULL && length == sizeof(expected) - 1u
        && memcmp(text, expected, sizeof(expected)) == 0;
    /* A stale revision, a place outside the text or inside a character, and
       more than there is room for change nothing. */
    char large[256];
    memset(large, ' ', sizeof(large));
    revision = document_cssom_sheet_revision(node);
    ok = ok && !document_cssom_sheet_insert_text(&document, node,
                   revision - 1u, 0, "n{}", 3, false, &active)
        && !document_cssom_sheet_insert_text(&document, node, revision, 1000,
               "n{}", 3, false, &active)
        && !document_cssom_sheet_insert_text(&document, node, revision,
               sizeof("'}\nz{}\nl{}"), "n{}", 3, false, &active)
        && !document_cssom_sheet_insert_text(&document, node, revision, 0,
               large, sizeof(large), false, &active)
        && document_cssom_sheet_revision(node) == revision
        && memcmp(document_cssom_sheet_text(node, NULL), expected,
                  sizeof(expected)) == 0;
    document_destroy(&document);
    return ok && budget->current == baseline;
}

/* Rules added one by one at the end, the front and between, beyond ASCII
   too: the cascade reads what cssRules lists. */
static bool test_inserted_rules_keep_their_places(Budget *budget)
{
    size_t baseline = budget->current;
    static NavigationSession navigation;
    bool ok = constructed_sheet_open(&navigation, budget,
        "<style id=own>.u{top:1px}</style>"
        "<p id=u class=u style='position:relative'>U</p>");
    ok = ok && constructed_sheet_step(&navigation,
        "(()=>{const made=new CSSStyleSheet();made.replaceSync('b{top:0}');"
        "const own=document.getElementById('own').sheet,out=[],"
        "left=()=>getComputedStyle(document.getElementById('u')).left;"
        "for(const sheet of [made,own]){"
        "document.adoptedStyleSheets=sheet===made?[made]:[];"
        "for(let i=0;i<60;i++)"
        "sheet.insertRule('.n'+i+'::after{content:\"\u2022\"}',1);"
        "const put=(px,at)=>{sheet.insertRule('.u{left:'+px+'px}',at);"
        "out.push(parseInt(left()))};"
        "put(3,sheet.cssRules.length);put(5,0);put(7,sheet.cssRules.length);"
        "put(9,sheet.cssRules.length-1);"
        "sheet.deleteRule(sheet.cssRules.length-1);out.push(parseInt(left()));"
        "out.push(sheet.cssRules.length,sheet.cssRules[62].cssText.length>0)}"
        "globalThis.pocSummary=out.join()})()",
        "3,3,7,7,9,64,true,3,3,7,7,9,64,true");
    constructed_sheet_close(&navigation);
    return ok && budget->current == baseline;
}

static bool test_cssom_override_refusal(Budget *budget)
{
    size_t baseline = budget->current;
    static const char html[] = "<style id=rules>.target{color:red}</style>";
    static const char initial[] = ".target{color:blue}";
    /* A first constructed edit additionally registers adoption metadata.
       Sweep through every allocation until the first successful commit. */
    bool swept_success = false;
    for (size_t failure = 0; failure < 12 && !swept_success; failure++) {
        PocDocument attempt = {0};
        bool ok = document_parse(&attempt, budget, html, sizeof(html)-1u, 17);
        lxb_dom_node_t *node = ok
            ? find_id(lxb_dom_interface_node(attempt.html), "rules") : NULL;
        if (node != NULL) lxb_dom_node_remove(node);
        size_t before = budget->current;
        bool active = true;
        budget_inject_failure_after(budget, failure);
        bool applied = ok && document_cssom_sheet_set_text(&attempt, node,
            initial, sizeof(initial)-1u, true, &active);
        budget_clear_failure_injection(budget);
        if (!applied) {
            ok = ok && budget->current == before && !active
                && document_cssom_sheet_revision(node) == 0
                && document_cssom_sheet_text(node, NULL) == NULL
                && document_constructed_sheet_count(&attempt) == 0
                && !document_constructed_sheet_known(&attempt, node);
            /* The same document can retry, register and adopt normally. */
            ok = ok && document_cssom_sheet_set_text(&attempt, node,
                initial, sizeof(initial)-1u, true, &active) && !active;
        } else swept_success = true;
        lxb_dom_node_t *sheets[] = {node};
        ok = ok && document_adoption_set(&attempt, NULL, sheets, 1, NULL, NULL)
            && document_constructed_sheet_count(&attempt) == 1
            && document_constructed_sheet_adopted(&attempt, node);
        document_destroy(&attempt);
        if (!ok || budget->current != baseline) {
            fprintf(stderr, "CSSOM first-source refusal sweep failure=%zu applied=%d "
                "ok=%d current=%zu baseline=%zu\n", failure, (int) applied,
                (int) ok, budget->current, baseline);
            return false;
        }
    }
    if (!swept_success) return false;
    PocDocument document = {0};
    bool ok = document_parse(&document, budget, html, sizeof(html)-1u, 17);
    lxb_dom_node_t *node = ok ? find_id(lxb_dom_interface_node(document.html), "rules") : NULL;
    bool active = false;
    size_t unedited = budget->current;
    for (size_t failure = 0; ok && failure < 3; failure++) {
        budget_inject_failure_after(budget, failure);
        bool refused = !document_cssom_sheet_set_text(&document, node,
            initial, sizeof(initial)-1u, false, &active);
        budget_clear_failure_injection(budget);
        ok = refused && budget->current == unedited
            && document_cssom_sheet_text(node, NULL) == NULL
            && document_cssom_sheet_revision(node) == 0;
    }
    ok = ok && document_cssom_sheet_set_text(&document, node, initial,
        sizeof(initial)-1u, false, &active) && active;
    size_t before = budget->current;
    uint32_t revision = document_cssom_sheet_revision(node);
    char large[4096];
    memset(large, ' ', sizeof(large));
    size_t limit = budget->limit;
    budget->limit = budget->current;
    bool refused = !document_cssom_sheet_set_text(&document, node, large,
        sizeof(large), false, &active);
    budget->limit = limit;
    size_t length = 0;
    const char *current = document_cssom_sheet_text(node, &length);
    ok = ok && refused && budget->current == before
        && document_cssom_sheet_revision(node) == revision
        && length == sizeof(initial)-1u && current != NULL
        && memcmp(current, initial, length) == 0;
    ok = ok && document_cssom_sheet_set_text(&document, node, large,
        sizeof(large), false, &active);
    size_t retained = budget->current;
    /* Once capacity is admitted, shorter edits allocate nothing. */
    budget->limit = budget->current;
    ok = ok && document_cssom_sheet_set_text(&document, node, initial,
        sizeof(initial)-1u, false, &active) && budget->current == retained;
    budget->limit = limit;
    document_destroy(&document);
    if (!ok || budget->current != baseline)
        fprintf(stderr, "CSSOM existing-source refusal ok=%d current=%zu baseline=%zu\n",
            (int) ok, budget->current, baseline);
    return ok && budget->current == baseline;
}

/* Past the text bound a sheet applies its complete leading rules, as an
   oversized <link> sheet does, instead of throwing; cssRules lists exactly
   those rules, and insertRule past the bound refuses without changing
   them. */
static bool test_constructed_sheet_text_bound_prefix(Budget *budget)
{
    size_t baseline = budget->current;
    static NavigationSession navigation;
    bool ok = constructed_sheet_open(&navigation, budget,
        "<p class=first>FIRST</p><p class=last>LAST</p>");
    tilefinch_test_faults()->css_statement_max_source_bytes = 0;
    ok = ok && constructed_sheet_step(&navigation,
        "(()=>{const pad='x'.repeat(90);"
        "let css='.first{color:#0000ff}';"
        "for(let i=0;i<12000;i++)css+='.f'+i+'{--pad:'+pad+'}';"
        "css+='.last{color:#0000ff}';"
        "const sheet=new CSSStyleSheet();let threw=false;"
        "try{sheet.replaceSync(css)}catch(error){threw=error.name}"
        "document.adoptedStyleSheets=[sheet];"
        "const rules=sheet.cssRules,count=rules.length,"
        "text=sheet.__rules.join('\\n'),"
        "prefix=!threw&&count>1&&count<12002"
        "&&rules[0].selectorText==='.first'"
        "&&rules[count-1].cssText.endsWith('}')"
        "&&rules[count-1].cssText.startsWith('.f')"
        "&&text.length<=1048576&&css.length>1048576;"
        "let refused=false;"
        "try{sheet.insertRule('.over{--pad:'+pad+pad+pad+'}',count)}"
        "catch(error){refused=error.name==='QuotaExceededError'}"
        "const unchanged=sheet.cssRules.length===count;"
        "sheet.deleteRule(count-1);"
        "const room=sheet.insertRule('.room{color:red}',count-1)===count-1"
        "&&sheet.cssRules.length===count;"
        "globalThis.pocSummary=prefix&&refused&&unchanged&&room"
        "?'BOUND-OK':'BOUND-FAILED:'+JSON.stringify({threw,count,"
        "refused,unchanged,room})})()", "BOUND-OK");
    uint32_t first = late_init_text_color(&navigation.page.layout, "FIRST");
    uint32_t last = late_init_text_color(&navigation.page.layout, "LAST");
    if (ok && (first != 0x0000ff || last != 0x000000)) {
        fprintf(stderr, "constructed text bound colours: first=%06x "
                "last=%06x\n", (unsigned) first, (unsigned) last);
        ok = false;
    }
    constructed_sheet_close(&navigation);
    ok = ok && tilefinch_test_faults()->css_statement_max_source_bytes
        <= 1024u * 1024u + 1u;
    return ok && budget->current == baseline;
}

/* Chunking is a work bound, not a stricter source quota: whitespace and
   discarded imports can span chunks while the joined rule text still fits.
   Only actual EOF may implicitly close an unfinished block. */
static bool test_constructed_sheet_scan_chunks(Budget *budget)
{
    size_t baseline = budget->current;
    static NavigationSession navigation;
    bool ok = constructed_sheet_open(&navigation, budget, "<p>CHUNKS</p>");
    tilefinch_test_faults()->css_statement_max_source_bytes = 0;
    ok = ok && constructed_sheet_step(&navigation,
        "(()=>{const sheet=new CSSStyleSheet(),space=' '.repeat(90000);"
        "sheet.replaceSync('.a{}'+space+'.b{}'+space+'.c{}'+space);"
        "const whitespace=sheet.cssRules.length===3"
        "&&sheet.cssRules[2].selectorText==='.c';"
        "sheet.replaceSync('@import url(a);'.repeat(20000)+'.after{}');"
        "const imports=sheet.cssRules.length===1"
        "&&sheet.cssRules[0].selectorText==='.after';"
        "sheet.replaceSync('.first{}'+'.partial{--pad:'+'x'.repeat(1100000)+'}');"
        "const partial=sheet.cssRules.length===1"
        "&&sheet.cssRules[0].cssText==='.first { }';"
        "sheet.replaceSync('.eof{color:red');"
        "const eof=sheet.cssRules.length===1"
        "&&sheet.cssRules[0].cssText==='.eof { color: red; }';"
        "sheet.replaceSync('a{}'.repeat(12000));"
        "const dense=sheet.__rules.length===12000;"
        "sheet.replaceSync('.unicode{--x:😀é}.last{}');"
        "const unicode=sheet.cssRules.length===2"
        "&&sheet.cssRules[1].cssText==='.last { }';"
        "let authorTails=true;for(const tail of [' '.repeat(512),"
        "'/* ignored */'.repeat(128),'bare-fragment '.repeat(100)]){"
        "const node=document.createElement('style');"
        "node.textContent='.near{--pad:'+'x'.repeat(256*1024-48)+'}'+tail;"
        "document.head.appendChild(node);try{const author=node.sheet;"
        "author.deleteRule(0);author.insertRule('.after{}',0);"
        "authorTails=authorTails&&author.cssRules.length===1}"
        "catch(e){authorTails=false}node.remove()}"
        "let refused=false;try{sheet.insertRule('.big{--x:'+'x'.repeat(1100000)+'}')}"
        "catch(e){refused=e.name==='QuotaExceededError'}"
        "document.adoptedStyleSheets=[sheet];"
        "globalThis.pocSummary=whitespace&&imports&&partial&&eof&&dense&&unicode"
        "&&authorTails&&refused&&sheet.cssRules.length===2?'CHUNKS-OK':"
        "'CHUNKS-FAILED:'+JSON.stringify({whitespace,imports,partial,eof,dense,"
        "unicode,authorTails,refused})})()", "CHUNKS-OK");
    ok = ok && tilefinch_test_faults()->css_statement_max_source_bytes
        <= 1024u * 1024u + 1u;
    constructed_sheet_close(&navigation);
    return ok && budget->current == baseline;
}

static bool constructed_sheet_colours(const LayoutDocument *layout,
                                      const char *prefix, size_t count,
                                      uint32_t expected)
{
    for (size_t i = 0; i < count; i++) {
        char text[32];
        snprintf(text, sizeof(text), "%s%zu", prefix, i);
        uint32_t colour = late_init_text_color(layout, text);
        if (colour != expected) {
            fprintf(stderr, "constructed sheet colour %s=%06x, want %06x\n",
                    text, (unsigned) colour, (unsigned) expected);
            return false;
        }
    }
    return true;
}

/* One sheet adopted by many shadow roots is parsed once: its rules enter
   the page cascade once, more adopters change nothing, and a replaceSync
   reparses it once, not once per adopter. */
static bool test_constructed_sheet_shared_by_roots(Budget *budget)
{
    char body[2048];
    size_t used = 0;
    for (size_t i = 0; i < 30; i++)
        used += (size_t) snprintf(body + used, sizeof(body) - used,
                                  "<x-host id=h%zu></x-host>", i);
    size_t baseline = budget->current;
    static NavigationSession navigation;
    bool ok = constructed_sheet_open(&navigation, budget, body);
    const Stylesheet *page = &navigation.page.stylesheet;
    size_t rules_before = ok ? page->count : 0;
    ok = ok && constructed_sheet_step(&navigation,
        "(()=>{const sheet=new CSSStyleSheet();"
        "globalThis.sharedCss=pad=>{let css='.shared{color:#'+pad+'}';"
        "for(let i=0;i<30;i++)css+='.pad'+i+'{margin-left:'+i+'px}';"
        "return css};"
        "sheet.replaceSync(sharedCss('0000ff'));globalThis.sharedSheet=sheet;"
        "globalThis.adoptRoots=(from,to)=>{for(let i=from;i<to;i++){"
        "const root=document.getElementById('h'+i).attachShadow({mode:'open'});"
        "root.innerHTML='<p class=shared>SHADOW'+i+'</p>';"
        "root.adoptedStyleSheets=[sheet]}};adoptRoots(0,20);"
        "globalThis.pocSummary='SHARED-OK'})()", "SHARED-OK");
    size_t shared_rules = ok ? page->count - rules_before : 0;
    size_t full_before = navigation.performance.full_relayouts;
    if (ok && shared_rules != 31) {
        fprintf(stderr, "20 adopters added %zu rules, want 31\n",
                shared_rules);
        ok = false;
    }
    ok = ok && constructed_sheet_colours(
        &navigation.page.layout, "SHADOW", 20, 0x0000ff);
    /* Ten more adopters: no new rule, no rebuild. */
    ok = ok && constructed_sheet_step(&navigation,
        "adoptRoots(20,30);globalThis.pocSummary='MORE-OK'", "MORE-OK");
    if (ok && (page->count - rules_before != 31
               || navigation.performance.full_relayouts != full_before)) {
        fprintf(stderr, "30 adopters: rules=%zu full=%zu->%zu\n",
                page->count - rules_before, full_before,
                navigation.performance.full_relayouts);
        ok = false;
    }
    ok = ok && constructed_sheet_colours(
        &navigation.page.layout, "SHADOW", 30, 0x0000ff);
    /* Every adopter takes an update; the sheet is still parsed once. */
    ok = ok && constructed_sheet_step(&navigation,
        "sharedSheet.replaceSync(sharedCss('00ff00'));"
        "globalThis.pocSummary='REPLACE-OK'", "REPLACE-OK");
    if (ok && page->count - rules_before != 31) {
        fprintf(stderr, "replaceSync: rules=%zu, want 31\n",
                page->count - rules_before);
        ok = false;
    }
    ok = ok && constructed_sheet_colours(
        &navigation.page.layout, "SHADOW", 30, 0x00ff00);
    ok = ok && constructed_sheet_step(&navigation,
        "sharedSheet.insertRule('.shared{color:#ff00ff}',"
        "sharedSheet.cssRules.length);globalThis.pocSummary='INSERT-OK'",
        "INSERT-OK");
    ok = ok && constructed_sheet_colours(
        &navigation.page.layout, "SHADOW", 30, 0xff00ff);
    ok = ok && constructed_sheet_step(&navigation,
        "sharedSheet.deleteRule(sharedSheet.cssRules.length-1);"
        "globalThis.pocSummary='DELETE-OK'", "DELETE-OK");
    ok = ok && constructed_sheet_colours(
        &navigation.page.layout, "SHADOW", 30, 0x00ff00);
    constructed_sheet_close(&navigation);
    return ok && budget->current == baseline;
}

/* The registry admits DOCUMENT_ADOPTION_ROOT_LIMIT adopting roots, the
   document's included, and the style root table must hold all of them: a
   byte-wide count wrapped a full table to zero, so every shadow-confined
   rule (one Lit class sheet shared by each instance's root) stopped
   applying. */
static bool test_constructed_sheet_full_root_table(Budget *budget)
{
    size_t baseline = budget->current;
    /* The bridge admits roots while memory allows (16 KiB a root beside
       the 3 MiB presentation reserve, js_runtime_internal.h): give it
       room for the whole table. */
    size_t limit = budget->limit;
    size_t admitting = (size_t) DOCUMENT_ADOPTION_ROOT_LIMIT * 64u * 1024u;
    if (budget->limit < admitting) budget->limit = admitting;
    static NavigationSession navigation;
    bool ok = constructed_sheet_open(&navigation, budget,
        "<span class=part>LIGHTPART</span><span class=doc>DOCTEXT</span>");
    char script[1024];
    /* Every root holds a few DOM handles (host, carrier, content), so the
       middle roots carry text only: the whole table fits the strict
       profile's handle table. */
    snprintf(script, sizeof(script),
        "(()=>{const doc=new CSSStyleSheet(),part=new CSSStyleSheet();"
        "doc.replaceSync('.doc{color:#00ff00}');"
        "part.replaceSync(':host{color:#ff0000}.part{color:#0000ff}');"
        "document.adoptedStyleSheets=[doc];const n=%u;"
        "for(let i=0;i<n;i++){const host=document.createElement('x-host');"
        "document.body.appendChild(host);"
        "const root=host.attachShadow({mode:'open'});"
        "root.innerHTML=i<4||i==n-1?'<span>HOST'+i+'</span><span class=part>PART'+i"
        "+'</span>':'H';root.adoptedStyleSheets=[part]}"
        "globalThis.pocSummary='FULL-READY'})()",
        (unsigned) (DOCUMENT_ADOPTION_ROOT_LIMIT - 1u));
    ok = ok && constructed_sheet_step(&navigation, script, "FULL-READY");
    const LayoutDocument *layout = &navigation.page.layout;
    char last[32];
    snprintf(last, sizeof(last), "PART%u",
             (unsigned) (DOCUMENT_ADOPTION_ROOT_LIMIT - 2u));
    ok = ok && constructed_sheet_colours(layout, "HOST", 4, 0xff0000)
        && constructed_sheet_colours(layout, "PART", 4, 0x0000ff)
        && late_init_text_color(layout, last) == 0x0000ff
        && late_init_text_color(layout, "DOCTEXT") == 0x00ff00;
    uint32_t light = late_init_text_color(layout, "LIGHTPART");
    if (ok && (light == 0x0000ff || light == UINT32_MAX)) {
        fprintf(stderr, "confined rule escaped a full root table: %06x\n",
                (unsigned) light);
        ok = false;
    }
    const Stylesheet *sheet = &navigation.page.stylesheet;
    if (ok && sheet->scopes.adopted_scope_root_count != DOCUMENT_ADOPTION_ROOT_LIMIT) {
        fprintf(stderr, "full adopted root table count=%u, want %u\n",
                (unsigned) sheet->scopes.adopted_scope_root_count,
                (unsigned) DOCUMENT_ADOPTION_ROOT_LIMIT);
        ok = false;
    }
    constructed_sheet_close(&navigation);
    budget->limit = limit;
    return ok && budget->current == baseline;
}

/* Shadow-root admission is memory-based (js_dom_register_shadow_root).
   With memory to spare, a component page attaches far more roots than the
   old fixed share of the page limit allowed (one per 80 KiB: 307 at
   24 MiB), and every one of them renders: the Internet Archive's late
   infinite-scroll tiles lost their components to that share. Each
   component root (shared sheet, small subtree) costs less than the
   admission estimate (DOM_BRIDGE_SHADOW_ROOT_COST_BYTES, 16 KiB). Once only
   the presentation reserve (3 MiB) is left, attachShadow refuses with
   QuotaExceededError and leaves the host as it was; with memory back it
   admits again. */
static bool test_shadow_root_memory_admission(Budget *budget)
{
    enum { ROOTS = 600 };
    size_t baseline = budget->current;
    size_t limit = budget->limit;
    budget->limit = 24u * 1024u * 1024u;
    static NavigationSession navigation;
    bool ok = constructed_sheet_open(&navigation, budget, "<div id=list></div>");
    ok = ok && constructed_sheet_step(&navigation,
        "(()=>{const sheet=new CSSStyleSheet();"
        "sheet.replaceSync('.t{color:#0000ff}');globalThis.tileSheet=sheet;"
        "globalThis.addTile=i=>{const host=document.createElement('x-host');"
        "document.getElementById('list').appendChild(host);"
        "const root=host.attachShadow({mode:'open'});"
        "root.adoptedStyleSheets=[sheet];"
        "root.innerHTML='<div><span class=t>R'+i+'</span><b>by</b></div>';"
        "return host};document.getElementById('list').append('LIST');"
        "globalThis.pocSummary='READY'})()", "READY");
    size_t before = budget->current;
    ok = ok && constructed_sheet_step(&navigation,
        "(()=>{let made=0;for(let i=0;i<600;i++){try{addTile(i);made++}"
        "catch(e){globalThis.pocSummary='refused at '+i+': '+e.name;return}}"
        "globalThis.pocSummary='MADE-'+made})()", "MADE-600");
    size_t per_root = ok && budget->current > before
        ? (budget->current - before) / ROOTS : 0;
    if (ok && per_root > 16u * 1024u) {
        fprintf(stderr, "a component root costs %zu bytes, over the "
                "16 KiB admission estimate\n", per_root);
        ok = false;
    }
    if (getenv("TILEFINCH_TEST_VERBOSE") != NULL)
        fprintf(stderr, "shadow root cost: %zu bytes each\n", per_root);
    const LayoutDocument *layout = &navigation.page.layout;
    ok = ok && late_init_text_color(layout, "R0") == 0x0000ff
        && late_init_text_color(layout, "R599") == 0x0000ff;
    /* Inside the reserve: refused cleanly, then admitted again. The
       refusal collects garbage first (js_dom_bridge_reclaim_node_slots), so the
       limit leaves 1 MiB less than the reserve, more than the loop above
       left behind. */
    size_t page_limit = budget->limit;
    budget->limit = budget->current + 2u * 1024u * 1024u;
    ok = ok && constructed_sheet_step(&navigation,
        "(()=>{const host=document.createElement('x-host');"
        "document.body.appendChild(host);let name='admitted';"
        "try{host.attachShadow({mode:'open'})}catch(e){name=e.name}"
        "globalThis.refusedHost=host;globalThis.pocSummary=name+':'"
        "+(host.shadowRoot===null)+':'+host.childNodes.length})()",
        "QuotaExceededError:true:0");
    budget->limit = page_limit;
    ok = ok && constructed_sheet_step(&navigation,
        "(()=>{const root=refusedHost.attachShadow({mode:'open'});"
        "root.adoptedStyleSheets=[tileSheet];"
        "root.innerHTML='<span class=t>AGAIN</span>';"
        "globalThis.pocSummary='OK'})()", "OK");
    ok = ok && late_init_text_color(layout, "AGAIN") == 0x0000ff;
    constructed_sheet_close(&navigation);
    budget->limit = limit;
    return ok && budget->current == baseline;
}

/* ResizeObserver measures a target through the engine's computed values,
   one native read per target per pass (__tilefinchComputedStyleValues),
   not through getComputedStyle: a page that replaces getComputedStyle
   sees none of the observer's reads, and the boxes still follow the
   target's padding, border and box-sizing. On the Internet Archive the
   observer's per-pass declarations were most of the page's style reads. */
static bool test_resize_observer_reads_engine_style(Budget *budget)
{
    size_t baseline = budget->current;
    static NavigationSession navigation;
    bool ok = constructed_sheet_open(&navigation, budget,
        "<div id=box style='width:100px;height:20px;padding:3px;"
        "border:2px solid red;box-sizing:border-box'>BOX</div>"
        "<div id=plain style='width:50px;height:8px;padding:1px'>P</div>"
        "<div id=wrap style='width:200px'><div id=pct style='padding:5% 2em;"
        "border-left:3px solid;--tone:red;color:var(--tone);float:left'>Q"
        "<span id=inl style='padding:4px;margin:2px'>S</span></div>"
        "<div id=gone style='display:none;width:9px'>G</div></div>");
    ok = ok && constructed_sheet_step(&navigation,
        "(()=>{const original=globalThis.getComputedStyle;let calls=0;"
        "globalThis.getComputedStyle=(...args)=>{calls++;return original(...args)};"
        "const seen={},box=document.getElementById('box'),"
        "plain=document.getElementById('plain'),"
        "observer=new ResizeObserver(entries=>{for(const entry of entries){"
        "const border=entry.borderBoxSize[0],content=entry.contentBoxSize[0];"
        "seen[entry.target.id]=[entry.contentRect.width,entry.contentRect.height,"
        "border.inlineSize,border.blockSize,content.inlineSize,content.blockSize]"
        ".join(',')}if(seen.box&&seen.plain){observer.disconnect();"
        "globalThis.getComputedStyle=original;globalThis.pocSummary="
        "calls+'|'+seen.box+'|'+seen.plain}});"
        "observer.observe(box);observer.observe(plain);"
        "document.body.append('MORE');globalThis.pocSummary='PENDING'})()",
        "PENDING");
    for (int i = 0; ok && i < 8
         && strcmp(navigation.page.script_result.summary, "PENDING") == 0; i++) {
        ok = script_runtime_advance(navigation.page.runtime, 16, 8,
                                    &navigation.page.script_result);
        if (ok && script_runtime_consume_relayout(navigation.page.runtime))
            ok = navigation_relayout(&navigation);
    }
    static const char expected[] = "0|90,10,100,20,90,10|50,8,52,10,50,8";
    if (ok && strcmp(navigation.page.script_result.summary, expected) != 0) {
        fprintf(stderr, "resize observer style: %s, want %s\n",
                navigation.page.script_result.summary, expected);
        ok = false;
    }
    /* The batch answers exactly what one read per name answers. */
    ok = ok && constructed_sheet_step(&navigation,
        "(()=>{const names=['display','padding-left','padding-top','width',"
        "'height','border-left-width','box-sizing','color','--tone','float',"
        "'flex-basis','margin-top','transition-duration','transform'],bad=[];"
        "for(const id of ['box','plain','pct','inl','gone']){"
        "const el=document.getElementById(id),"
        "batch=__tilefinchComputedStyleValues(el.__handle,names),"
        "one=names.map(n=>__tilefinchComputedStyleRead(el.__handle,n));"
        "if(!batch||JSON.stringify(batch)!==JSON.stringify(one))"
        "bad.push(id+':'+JSON.stringify(batch)+' vs '+JSON.stringify(one))}"
        "document.body.append('');globalThis.pocSummary=bad.length?bad.join(';'):'SAME'})()",
        "SAME");
    constructed_sheet_close(&navigation);
    return ok && budget->current == baseline;
}

typedef struct {
    const char *text;
    uint32_t color;
} ShadowCascadeExpectation;

static bool shadow_cascade_colors(const LayoutDocument *layout,
                                  const ShadowCascadeExpectation *expected,
                                  size_t count)
{
    bool ok = true;
    for (size_t i = 0; i < count; i++) {
        uint32_t color = late_init_text_color(layout, expected[i].text);
        if (color == expected[i].color) continue;
        fprintf(stderr, "shadow cascade %s: color %06x, want %06x\n",
                expected[i].text, (unsigned) color,
                (unsigned) expected[i].color);
        ok = false;
    }
    return ok;
}

/* Which rule wins must not depend on how many others match. Past 128 matches
   the cascade takes its bounded fallback, which has to keep encapsulation
   context ahead of specificity just as the small path does. */
static bool test_shadow_cascade_dense_matches(Budget *budget)
{
    size_t baseline = budget->current;
    static NavigationSession navigation;
    bool ok = constructed_sheet_open(&navigation, budget,
        "<style>x-outer{color:#0000ff}#strong{color:#0000ff!important}"
        "x-slots p{color:#0000ff}p#light-imp{color:#0000ff!important}"
        ".e{color:#ff0000}.e{color:#00ff00}</style>");
    ok = ok && constructed_sheet_step(&navigation,
        "(()=>{const rep=(n,f)=>{let s='';for(let i=0;i<n;i++)s+=f(i);return s};"
        "const hosts=(n,m)=>rep(n,i=>`:host{margin-left:${i}px${m}}`);"
        "const slots=(n,m)=>rep(n,i=>`::slotted(p){margin-left:${i}px${m}}`);"
        "const root=(tag,css,inner,id)=>{const h=document.createElement(tag);"
        "if(id)h.id=id;"
        "document.body.appendChild(h);h.attachShadow({mode:'open'}).innerHTML="
        "'<style>'+css+'</style>'+inner};"
        "const light=(id,css,text)=>{const h=document.createElement('x-slots');"
        "const p=document.createElement('p');if(id)p.id=id;p.textContent=text;"
        "h.appendChild(p);document.body.appendChild(h);"
        "h.attachShadow({mode:'open'}).innerHTML="
        "'<style>'+css+'</style><slot></slot>'};"
        "const red=':host{color:#ff0000}',strong=':host{color:#ff0000!important}',"
        "slotted='::slotted(p){color:#ff0000}',"
        "slottedStrong='::slotted(p){color:#ff0000!important}';"
        "root('x-outer',red,'<span>NORMAL1</span>');"
        "root('x-outer',hosts(126,'')+red,'<span>NORMAL127</span>');"
        "root('x-outer',hosts(130,'')+red,'<span>NORMAL131</span>');"
        "root('x-outer',red+hosts(130,''),'<span>EARLY131</span>');"
        "const dense=hosts(130,'!important');"
        "root('x-host',strong,'<span>IMP1</span>','strong');"
        "root('x-host',dense+strong,'<span>IMP131</span>','strong');"
        "root('x-host',strong+dense,'<span>IMPEARLY131</span>','strong');"
        "light(null,slotted,'SLOT1');"
        "light(null,slots(135,'')+slotted,'SLOT136');"
        "light('light-imp',slottedStrong,'SLOTIMP1');"
        "light('light-imp',slots(135,'!important')+slottedStrong,'SLOTIMP136');"
        "root('x-host',rep(135,i=>`.d{margin-left:${i}px}`)"
        "+'#i{color:#00ff00}.d{color:#ff0000}',"
        "'<span id=i class=d>INNER136</span>');"
        "const sheet=document.createElement('style');"
        "sheet.textContent=rep(135,i=>`.dz{margin-left:${i}px}`);"
        "document.head.appendChild(sheet);"
        "const d=document.createElement('p');d.className='dz e';"
        "d.textContent='DOC136';document.body.appendChild(d);"
        "globalThis.pocSummary='DENSE-READY'})()", "DENSE-READY");
    static const ShadowCascadeExpectation expected[] = {
        {"NORMAL1", 0x0000ff}, {"NORMAL127", 0x0000ff},
        {"NORMAL131", 0x0000ff}, {"EARLY131", 0x0000ff},
        {"IMP1", 0xff0000}, {"IMP131", 0xff0000}, {"IMPEARLY131", 0xff0000},
        {"SLOT1", 0x0000ff}, {"SLOT136", 0x0000ff},
        {"SLOTIMP1", 0xff0000}, {"SLOTIMP136", 0xff0000},
        {"INNER136", 0x00ff00}, {"DOC136", 0x00ff00}
    };
    ok = ok && shadow_cascade_colors(&navigation.page.layout, expected,
        sizeof(expected) / sizeof(expected[0]));
    constructed_sheet_close(&navigation);
    return ok && budget->current == baseline;
}

/* Slotted boxes move with the boxes of the shadow tree that holds them:
   here two boxes settle once their containing block's height is known. */
static bool test_slotted_boxes_follow_shadow_boxes(Budget *budget)
{
    size_t baseline = budget->current;
    static NavigationSession navigation;
    bool ok = constructed_sheet_open(&navigation, budget,
        "<style>body{margin:0}x-t{display:block;width:100px}"
        "p{margin:0;height:9px}i{display:block;height:100%}</style>"
        "<x-t id=host><i id=image slot=a></i>"
        "<div id=text slot=t><p></p><p></p></div></x-t>");
    ok = ok && constructed_sheet_step(&navigation,
        "(()=>{const host=document.getElementById('host');"
        "host.attachShadow({mode:'open'}).innerHTML="
        "'<style>.o{position:relative;padding-top:140%;overflow:hidden}"
        ".w{position:absolute;top:0;left:0;right:0;bottom:0}"
        ".g{position:absolute;bottom:0;width:100%;height:100%}"
        "::slotted(div){position:absolute;bottom:0;width:100%}</style>"
        "<div class=o><div class=w><slot name=a></slot><div class=g>"
        "<slot name=t></slot></div></div></div>';"
        "globalThis.pocSummary='SLOTTED-READY'})()", "SLOTTED-READY");
    ok = ok && script_runtime_evaluate_diagnostic(navigation.page.runtime,
        "globalThis.pocSummary=['image','text'].map(id=>{"
        "const r=document.getElementById(id).getBoundingClientRect(),"
        "h=document.getElementById('host').getBoundingClientRect();"
        "return (r.top-h.top)+'+'+r.height}).join()",
        "<slotted-boxes>", &navigation.page.script_result)
        && strcmp(navigation.page.script_result.summary, "0+140,122+18") == 0;
    if (!ok) fprintf(stderr, "slotted boxes: %s\n",
                     navigation.page.script_result.summary);
    constructed_sheet_close(&navigation);
    return ok && budget->current == baseline;
}

/* For important declarations the inner context wins, and context comes before
   element-attached styles, so an element's own :host or its parent's
   ::slotted() beats its inline !important. A rule of the element's own tree
   does not: there element-attached styles decide. */
static bool test_shadow_cascade_inline_important(Budget *budget)
{
    size_t baseline = budget->current;
    static NavigationSession navigation;
    bool ok = constructed_sheet_open(&navigation, budget,
        "<style>x-doc{color:#00ff00!important}p.outer{color:#00ff00!important}"
        ".zz{margin-left:1px!important}</style>");
    ok = ok && constructed_sheet_step(&navigation,
        "(()=>{const rep=(n,f)=>{let s='';for(let i=0;i<n;i++)s+=f(i);return s};"
        "const blue='color:#0000ff',strong=blue+'!important';"
        "const root=(tag,css,inner,style)=>{const h=document.createElement(tag);"
        "if(style)h.setAttribute('style',style);document.body.appendChild(h);"
        "h.attachShadow({mode:'open'}).innerHTML='<style>'+css+'</style>'+inner;"
        "return h};"
        "const light=(css,text,style,cls)=>{const h=document.createElement('x-host');"
        "const p=document.createElement('p');p.textContent=text;"
        "p.setAttribute('style',style);if(cls)p.className=cls;h.appendChild(p);"
        "document.body.appendChild(h);h.attachShadow({mode:'open'}).innerHTML="
        "'<style>'+css+'</style><slot></slot>'};"
        "const host=':host{color:#ff0000}',hostStrong=':host{color:#ff0000!important}',"
        "slotted='::slotted(p){color:#ff0000}',"
        "slottedStrong='::slotted(p){color:#ff0000!important}',"
        "inner='.q{color:#ff0000!important}';"
        "root('x-host',hostStrong,'<span>HOST-STRONG</span>',strong);"
        "root('x-host',host,'<span>HOST-NORMAL</span>',strong);"
        "root('x-host',hostStrong,'<span>HOST-OVER-NORMAL</span>',blue);"
        "root('x-host',host,'<span>BOTH-NORMAL</span>',blue);"
        "root('x-doc','','<span>DOC-RULE</span>',strong);"
        "root('x-doc',hostStrong,'<span>DOC-HOST</span>',strong);"
        "root('x-host',inner,'<span class=q style=\"'+strong+'\">INSIDE</span>');"
        "root('x-host',inner,'<span class=q>INSIDE-ALONE</span>');"
        "light(slottedStrong,'SLOT-STRONG',strong);"
        "light(slotted,'SLOT-NORMAL',strong);"
        "light(slotted,'SLOT-BOTH-NORMAL',blue);"
        "light('','SLOT-DOC',strong,'outer');"
        "const nested='x-n{color:#00ff00!important}',n='<x-n style=\"'+strong+'\"></x-n>';"
        "const shadowText=(h,css,text)=>{const m=h.shadowRoot.lastChild;"
        "m.attachShadow({mode:'open'}).innerHTML='<style>'+css+'</style><span>'+text+'</span>'};"
        "shadowText(root('x-host',nested,n),'','NESTED-OUTER');"
        "shadowText(root('x-host',nested,n),hostStrong,'NESTED-OWN');"
        "root('x-host',rep(130,i=>`:host{margin-left:${i}px!important}`)+hostStrong,"
        "'<span>DENSE-HOST</span>',strong);"
        "root('x-host',rep(130,i=>`.q{margin-left:${i}px!important}`)+inner,"
        "'<span class=q style=\"'+strong+'\">DENSE-INSIDE</span>');"
        "const script=root('x-host',hostStrong,'<span>SCRIPTED</span>');"
        "script.style.setProperty('color','#0000ff','important');"
        "const wide=root('x-host',':host{width:11px!important}','<span>W</span>',"
        "'width:22px!important');wide.id='wide';"
        "root('x-host',':host{color:revert-layer!important}',"
        "'<span>REVERT</span>',strong);"
        "root('x-host',':host{all:initial!important}',"
        "'<span>ALL</span>',strong);"
        "globalThis.pocSummary='IMPORTANT-READY'})()", "IMPORTANT-READY");
    static const ShadowCascadeExpectation expected[] = {
        {"HOST-STRONG", 0xff0000}, {"HOST-NORMAL", 0x0000ff},
        {"HOST-OVER-NORMAL", 0xff0000}, {"BOTH-NORMAL", 0x0000ff},
        {"DOC-RULE", 0x0000ff}, {"DOC-HOST", 0xff0000},
        {"INSIDE", 0x0000ff}, {"INSIDE-ALONE", 0xff0000},
        {"SLOT-STRONG", 0xff0000}, {"SLOT-NORMAL", 0x0000ff},
        {"SLOT-BOTH-NORMAL", 0x0000ff}, {"SLOT-DOC", 0x0000ff},
        {"NESTED-OUTER", 0x0000ff}, {"NESTED-OWN", 0xff0000},
        {"DENSE-HOST", 0xff0000}, {"DENSE-INSIDE", 0x0000ff},
        {"SCRIPTED", 0xff0000}, {"REVERT", 0x000000}, {"ALL", 0x000000}
    };
    ok = ok && shadow_cascade_colors(&navigation.page.layout, expected,
        sizeof(expected) / sizeof(expected[0]));
    ok = ok && script_runtime_evaluate_diagnostic(navigation.page.runtime,
        "globalThis.pocSummary=getComputedStyle(document.getElementById('wide'))"
        ".width", "<shadow-cascade>", &navigation.page.script_result)
        && strcmp(navigation.page.script_result.summary, "11px") == 0;
    constructed_sheet_close(&navigation);
    return ok && budget->current == baseline;
}

/* Adopted sheets follow the root's own sheets in array order, leave the
   cascade when dropped or when their shadow root leaves the page, and
   never appear in the document tree. A sheet only shadow roots adopt
   styles only their trees, as encapsulation confines it. */
static bool test_constructed_sheet_order_and_removal(Budget *budget)
{
    size_t baseline = budget->current;
    static NavigationSession navigation;
    bool ok = constructed_sheet_open(&navigation, budget,
        "<style>.own{color:#ff0000}</style><p class=own>OWN</p>"
        "<x-host id=host></x-host><p class=inner>LIGHT</p>");
    ok = ok && constructed_sheet_step(&navigation,
        "(()=>{const sheet=css=>{const s=new CSSStyleSheet();"
        "s.replaceSync(css);return s};globalThis.makeSheet=sheet;"
        "globalThis.green=sheet('.own{color:#00ff00}');"
        "globalThis.blue=sheet('.own{color:#0000ff}');"
        "globalThis.styles=document.querySelectorAll('style').length;"
        "document.adoptedStyleSheets=[green,blue];"
        "const root=document.getElementById('host').attachShadow({mode:'open'});"
        "root.innerHTML='<style>.inner{color:#ff0000}</style>"
        "<p class=inner>INNER</p>';globalThis.shadow=root;"
        "root.adoptedStyleSheets=[sheet('.inner{color:#0000ff}')];"
        "globalThis.pocSummary=document.querySelectorAll('style').length"
        "===styles&&root.childNodes.length===2?'ORDER-OK':'ORDER-DOM:'"
        "+document.querySelectorAll('style').length+'/'+styles+'/'"
        "+root.childNodes.length})()", "ORDER-OK");
    uint32_t own = late_init_text_color(&navigation.page.layout, "OWN");
    uint32_t inner = late_init_text_color(&navigation.page.layout, "INNER");
    uint32_t light = late_init_text_color(&navigation.page.layout, "LIGHT");
    /* LIGHT matches .inner outside the shadow tree: neither the root's
       adopted sheet nor its own <style> reaches it (both are scoped). */
    if (ok && (own != 0x0000ff || inner != 0x0000ff || light != 0x000000)) {
        fprintf(stderr, "adopted order: own=%06x inner=%06x light=%06x\n",
                (unsigned) own, (unsigned) inner, (unsigned) light);
        ok = false;
    }
    ok = ok && constructed_sheet_step(&navigation,
        "document.adoptedStyleSheets=[blue,green];"
        "globalThis.pocSummary='SWAP-OK'", "SWAP-OK");
    own = late_init_text_color(&navigation.page.layout, "OWN");
    if (ok && own != 0x00ff00) {
        fprintf(stderr, "adopted swap: own=%06x\n", (unsigned) own);
        ok = false;
    }
    ok = ok && constructed_sheet_step(&navigation,
        "document.adoptedStyleSheets=[];shadow.adoptedStyleSheets=[];"
        "globalThis.pocSummary='DROP-OK'", "DROP-OK");
    own = late_init_text_color(&navigation.page.layout, "OWN");
    inner = late_init_text_color(&navigation.page.layout, "INNER");
    if (ok && (own != 0xff0000 || inner != 0xff0000)) {
        fprintf(stderr, "adopted drop: own=%06x inner=%06x\n",
                (unsigned) own, (unsigned) inner);
        ok = false;
    }
    /* A shadow root that leaves the page takes its sheets along. */
    ok = ok && constructed_sheet_step(&navigation,
        "shadow.adoptedStyleSheets=[makeSheet('.inner{color:#00ff00}')];"
        "globalThis.pocSummary='READOPT-OK'", "READOPT-OK");
    inner = late_init_text_color(&navigation.page.layout, "INNER");
    size_t with_host = navigation.page.stylesheet.count;
    if (ok && inner != 0x00ff00) {
        fprintf(stderr, "adopted readopt: inner=%06x\n", (unsigned) inner);
        ok = false;
    }
    ok = ok && constructed_sheet_step(&navigation,
        "document.getElementById('host').remove();"
        "globalThis.pocSummary='HOST-GONE'", "HOST-GONE");
    /* Two rules leave: the root's own <style> and its adopted sheet. */
    if (ok && (navigation.page.stylesheet.count + 2 != with_host
               || late_init_text_color(&navigation.page.layout, "INNER")
                      != UINT32_MAX)) {
        fprintf(stderr, "adopted host removal: rules %zu -> %zu\n",
                with_host, navigation.page.stylesheet.count);
        ok = false;
    }
    constructed_sheet_close(&navigation);
    return ok && budget->current == baseline;
}

/* Dense shared sheets exercise the span fallback while root-local order
   and allocation refusal preserve the committed confinement metadata. */
static bool test_constructed_sheet_nested_scope(Budget *budget)
{
    size_t baseline = budget->current;
    static NavigationSession navigation;
    bool ok = constructed_sheet_open(&navigation, budget, "<x-host id=outer></x-host>");
    ok = ok && constructed_sheet_step(&navigation,
        "(()=>{const outer=document.getElementById('outer').attachShadow({mode:'open'});"
        "outer.innerHTML='<p class=part>OUTER</p><x-inner id=inner></x-inner>';"
        "const sheet=new CSSStyleSheet();sheet.replaceSync("
        "'.part{color:#ff0000;display:block}');outer.adoptedStyleSheets=[sheet];"
        "const inner=outer.getElementById('inner').attachShadow({mode:'open'});"
        "inner.innerHTML='<p class=part>INNER</p>';"
        "const local=new CSSStyleSheet();local.replaceSync(':host{display:block}'"
        "+'.part{color:#0000ff}');inner.adoptedStyleSheets=[local];"
        "globalThis.localRoot=inner;globalThis.pocSummary='NESTED-OK'})()", "NESTED-OK");
    ok = ok && late_init_text_color(&navigation.page.layout, "OUTER") == 0xff0000
        && late_init_text_color(&navigation.page.layout, "INNER") == 0x0000ff;
    /* A boundary without its own adopted list must still stop outer rules. */
    ok = ok && constructed_sheet_step(&navigation,
        "localRoot.adoptedStyleSheets=[];"
        "localRoot.innerHTML='<style>.part{color:#00ff00}</style>'"
        "+'<p class=part>INNER</p>';globalThis.pocSummary='LOCAL-OK'", "LOCAL-OK");
    ok = ok && late_init_text_color(&navigation.page.layout, "INNER") == 0x00ff00;
    if (!ok) fprintf(stderr, "nested adopted stylesheet crossed a shadow boundary\n");
    constructed_sheet_close(&navigation);
    return ok && budget->current == baseline;
}

/* The retained-property gate (style_retained_gate_begin) answers exactly
   as the full scan of every rule does, element by element, through keyed,
   escaped, attribute-led and keyless rules, shadow-confined adopted sheets,
   class and attribute changes, a sheet appended after the gate was built,
   and the focus probes' marker, which no DOM attribute carries. */
static const char *const retained_gate_properties[] = {
    "user-select", "touch-action", "isolation", "resize", "hyphens",
    "text-wrap", "text-size-adjust", "backdrop-filter"
};

static bool retained_gate_lookup(const Stylesheet *sheet,
                                 lxb_dom_node_t *node, const char *name,
                                 bool gated, char *value, size_t capacity)
{
    StyleRetainedGate saved = {0};
    if (gated) saved = style_retained_gate_begin(sheet, node);
    bool found = style_retained_property_value(sheet, node, name,
                                               strlen(name), value, capacity);
    if (gated) style_retained_gate_end(sheet, saved);
    if (!found) value[0] = '\0';
    return found;
}

/* Every element under `node` (shadow carriers are DOM children of their
   hosts), every property: the gated answer is the ungated one. */
static bool retained_gate_agrees(const Stylesheet *sheet, lxb_dom_node_t *node,
                                 size_t *elements)
{
    for (; node != NULL; node = node->next) {
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT) {
            (*elements)++;
            for (size_t i = 0; i < sizeof(retained_gate_properties)
                                   / sizeof(retained_gate_properties[0]);
                 i++) {
                char full[STYLE_RETAINED_VALUE_CAPACITY];
                char gated[STYLE_RETAINED_VALUE_CAPACITY];
                bool found_full = retained_gate_lookup(
                    sheet, node, retained_gate_properties[i], false, full,
                    sizeof(full));
                bool found_gated = retained_gate_lookup(
                    sheet, node, retained_gate_properties[i], true, gated,
                    sizeof(gated));
                if (found_full != found_gated || strcmp(full, gated) != 0) {
                    size_t length = 0;
                    const lxb_char_t *tag = lxb_dom_element_local_name(
                        lxb_dom_interface_element(node), &length);
                    fprintf(stderr, "retained gate: <%.*s> %s full=%d:%s "
                            "gated=%d:%s\n", (int) length, (const char *) tag,
                            retained_gate_properties[i], (int) found_full,
                            full, (int) found_gated, gated);
                    return false;
                }
            }
        }
        if (!retained_gate_agrees(sheet, node->first_child, elements))
            return false;
    }
    return true;
}

static bool retained_gate_value_is(NavigationSession *navigation,
                                   const char *id, const char *name,
                                   const char *expected)
{
    lxb_dom_node_t *root = lxb_dom_interface_node(
        navigation->page.document.html);
    lxb_dom_node_t *node = root == NULL ? NULL : find_id(root, id);
    char value[STYLE_RETAINED_VALUE_CAPACITY];
    bool found = node != NULL && retained_gate_lookup(
        &navigation->page.stylesheet, node, name, true, value,
        sizeof(value));
    bool ok = expected == NULL ? node != NULL && !found
                               : found && strcmp(value, expected) == 0;
    if (!ok)
        fprintf(stderr, "retained gate: #%s %s=%s, expected %s\n", id, name,
                found ? value : "(none)", expected == NULL ? "(none)"
                                                           : expected);
    return ok;
}

static bool retained_gate_document_agrees(NavigationSession *navigation,
                                          size_t *skips)
{
    const Stylesheet *sheet = &navigation->page.stylesheet;
    uint64_t before = sheet->retained_gate_skips;
    size_t elements = 0;
    bool ok = retained_gate_agrees(
        sheet, lxb_dom_interface_node(navigation->page.document.html),
        &elements);
    *skips = (size_t) (sheet->retained_gate_skips - before);
    return ok && elements > 40 && sheet->retained_gate != NULL;
}

static bool test_retained_gate_matches_full_scan(Budget *budget)
{
    size_t baseline = budget->current;
    static NavigationSession navigation;
    static const char body[] =
        "<style>.a{user-select:none}#iso{isolation:isolate}"
        "SeCtIoN{resize:both}.rounded-\\[6px\\]{touch-action:pan-x}"
        "[data-r]{resize:vertical}[DATA-Q=\"1\"]{hyphens:none}"
        ":not(.k){text-wrap:balance}.p>*{touch-action:none}"
        ".x .y{user-select:all}[data-tilefinch-focus]{isolation:auto}"
        "svg|rect{resize:none}"
        "</style>"
        "<div id=light class='a b' data-r=1>"
        "<span id=escaped class='rounded-[6px]'>S</span></div>"
        "<section id=iso>SEC</section><p id=keyed class=k>K</p>"
        "<div class=p><i id=child>C</i></div>"
        "<div class=x><b id=nested class=y>Y</b></div>"
        "<x-host id=host></x-host>"
        "<svg><rect id=shape class=a width=1 height=1 /></svg>";
    bool ok = constructed_sheet_open(&navigation, budget, body);
    ok = ok && constructed_sheet_step(&navigation,
        "(()=>{const r=document.getElementById('host')"
        ".attachShadow({mode:'open'});"
        "r.innerHTML='<p id=part class=part>PART</p><b id=q data-q=1>Q</b>';"
        "const s=new CSSStyleSheet();s.replaceSync('.part{user-select:text}"
        ":host{touch-action:pinch-zoom}[data-q]{resize:horizontal}');"
        "r.adoptedStyleSheets=[s];globalThis.pocSummary='GATE-SHADOW'})()",
        "GATE-SHADOW");
    size_t skips = 0;
    ok = ok && retained_gate_document_agrees(&navigation, &skips)
        && skips != 0;
    if (!ok) fprintf(stderr, "retained gate: first pass skips=%zu\n", skips);
    ok = ok && retained_gate_value_is(&navigation, "light", "user-select",
                                      "none")
        && retained_gate_value_is(&navigation, "light", "resize", "vertical")
        && retained_gate_value_is(&navigation, "escaped", "touch-action",
                                  "pan-x")
        && retained_gate_value_is(&navigation, "iso", "isolation", "isolate")
        && retained_gate_value_is(&navigation, "iso", "resize", "both")
        && retained_gate_value_is(&navigation, "keyed", "text-wrap", NULL)
        && retained_gate_value_is(&navigation, "iso", "text-wrap", "balance")
        && retained_gate_value_is(&navigation, "child", "touch-action", "none")
        && retained_gate_value_is(&navigation, "nested", "user-select", "all")
        && retained_gate_value_is(&navigation, "part", "user-select",
                                  "text")
        && retained_gate_value_is(&navigation, "host", "touch-action",
                                  "pinch-zoom")
        && retained_gate_value_is(&navigation, "q", "resize", "horizontal")
        && retained_gate_value_is(&navigation, "light", "isolation", NULL);
    /* Keys an element gains after the gate was built, and a sheet appended
       after it (the rule index, and the gate with it, is rebuilt). */
    ok = ok && constructed_sheet_step(&navigation,
        "(()=>{document.getElementById('keyed').className='a late';"
        "document.getElementById('iso').setAttribute('data-r','');"
        "document.getElementById('host').shadowRoot.getElementById('part')"
        ".setAttribute('data-q','2');"
        "const st=document.createElement('style');"
        "st.textContent='.late{touch-action:manipulation}"
        "[data-late]{backdrop-filter:blur(1px)}';document.head.append(st);"
        "document.getElementById('child').setAttribute('data-late','');"
        "globalThis.pocSummary='GATE-LATE'})()", "GATE-LATE");
    ok = ok && retained_gate_document_agrees(&navigation, &skips)
        && skips != 0;
    ok = ok && retained_gate_value_is(&navigation, "keyed", "user-select",
                                      "none")
        && retained_gate_value_is(&navigation, "keyed", "touch-action",
                                  "manipulation")
        && retained_gate_value_is(&navigation, "keyed", "text-wrap",
                                  "balance")
        && retained_gate_value_is(&navigation, "iso", "resize", "vertical")
        && retained_gate_value_is(&navigation, "part", "resize", "horizontal")
        && retained_gate_value_is(&navigation, "child", "backdrop-filter",
                                  "blur(1px)");
    /* The focus probes give an element the marker attribute without the
       DOM carrying it. */
    lxb_dom_node_t *keyed = ok ? find_id(lxb_dom_interface_node(
        navigation.page.document.html), "nested") : NULL;
    if (keyed != NULL) {
        StyleFocusOverride previous = style_focus_override_swap(
            (StyleFocusOverride) {.node = keyed, .focused = true});
        size_t elements = 0;
        ok = ok && retained_gate_agrees(&navigation.page.stylesheet, keyed,
                                        &elements)
            && retained_gate_value_is(&navigation, "nested", "isolation",
                                      "auto");
        style_focus_override_swap(previous);
        ok = ok && retained_gate_value_is(&navigation, "nested", "isolation",
                                          NULL);
    } else {
        ok = false;
    }
    if (!ok) fprintf(stderr, "retained gate disagreed with the full scan\n");
    constructed_sheet_close(&navigation);
    return ok && budget->current == baseline;
}

/* The retained-property gate over the compiled-sheet reuse paths: a head
   cut (stylesheet_truncate_to_head) drops the custom rule index the gate
   is built from, the next page's body source appends in place, and an
   adopted sheet is inserted and retired in place. After each step the root's
   color-scheme, read as browser_engine_page_declares_dark reads it, is the
   step's own and the gated answer is the full scan's. */
static bool retained_root_scheme_is(const Stylesheet *sheet,
                                    lxb_dom_node_t *root, const char *step,
                                    const char *expected)
{
    char full[STYLE_RETAINED_VALUE_CAPACITY];
    char gated[STYLE_RETAINED_VALUE_CAPACITY];
    bool found_full = root != NULL && retained_gate_lookup(
        sheet, root, "color-scheme", false, full, sizeof(full));
    bool found_gated = root != NULL && retained_gate_lookup(
        sheet, root, "color-scheme", true, gated, sizeof(gated));
    if (root == NULL) full[0] = gated[0] = '\0';
    bool ok = found_full && found_gated && strcmp(full, expected) == 0
        && strcmp(gated, expected) == 0;
    if (!ok)
        fprintf(stderr, "retained gate (%s): color-scheme full=%d:%s "
                "gated=%d:%s, expected %s\n", step, (int) found_full, full,
                (int) found_gated, gated, expected);
    return ok;
}

static lxb_dom_node_t *retained_document_root(const PocDocument *document)
{
    return lxb_dom_interface_node(
        lxb_dom_document_element(&document->html->dom_document));
}

static bool test_retained_gate_follows_head_cut_and_adoption(Budget *budget)
{
    size_t baseline = budget->current;
    /* Two articles sharing a <head>, as the head take hands A's sheet to
       B. */
    static const char head[] =
        "<!doctype html><html><head><style>:root{color-scheme:light}"
        ".a{user-select:none}</style></head><body>";
    static const char body_a[] =
        "<style>:root{color-scheme:dark}</style><p class=a>A</p></body>";
    static const char body_b[] =
        "<style>:root{color-scheme:light dark}.a{resize:both}</style>"
        "<p class=a>B</p></body>";
    char html_a[512], html_b[512];
    int length_a = snprintf(html_a, sizeof(html_a), "%s%s", head, body_a);
    int length_b = snprintf(html_b, sizeof(html_b), "%s%s", head, body_b);
    PocDocument document_a = {0}, document_b = {0};
    Stylesheet sheet = {0};
    bool ok = length_a > 0 && length_b > 0
        && document_parse(&document_a, budget, html_a, (size_t) length_a, 17)
        && document_parse(&document_b, budget, html_b, (size_t) length_b, 17)
        && stylesheet_build(&sheet, budget, &document_a, 480);
    lxb_dom_node_t *root_a = ok ? retained_document_root(&document_a) : NULL;
    lxb_dom_node_t *root_b = ok ? retained_document_root(&document_b) : NULL;
    /* The first lookup builds the index and its gate. */
    ok = ok && retained_root_scheme_is(&sheet, root_a, "head+body", "dark")
        && sheet.retained_gate != NULL;
    stylesheet_prepare_for_document_reuse(&sheet);
    ok = ok && stylesheet_truncate_to_head(&sheet, true)
        && retained_root_scheme_is(&sheet, root_a, "head cut", "light");
    lxb_dom_node_t *style_b = NULL;
    lxb_dom_node_t *body = ok ? lxb_dom_interface_node(
        lxb_html_document_body_element(document_b.html)) : NULL;
    for (lxb_dom_node_t *node = body == NULL ? NULL : body->first_child;
         node != NULL && style_b == NULL; node = node->next)
        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT
            && node->local_name == LXB_TAG_STYLE) style_b = node;
    if (ok) stylesheet_set_head_mark(&sheet);
    size_t elements = 0;
    ok = ok && style_b != NULL
        && stylesheet_append_style_elements(&sheet, &style_b, 1, NULL)
        && retained_root_scheme_is(&sheet, root_b, "appended body",
                                   "light dark")
        && retained_gate_agrees(&sheet, root_b, &elements) && elements >= 4;
    stylesheet_destroy(&sheet);
    document_destroy(&document_b);
    document_destroy(&document_a);
    if (!ok) fprintf(stderr, "retained gate: head cut and append failed\n");

    /* A page's adopted sheet inserted, a <style> appended under it, and
       the adopted sheet retired again, each in place. The rules select
       html: an adopted sheet with :root rules is not retired in place, and
       the adopted rule must not lose to a :root rule's specificity. */
    static NavigationSession navigation;
    bool live = constructed_sheet_open(&navigation, budget,
        "<style>html{color-scheme:light}</style><p class=a>LIVE</p>");
    bool adopted = live;
    lxb_dom_node_t *root = adopted
        ? retained_document_root(&navigation.page.document) : NULL;
    size_t appends = navigation.performance.mutation_style_appends;
    size_t fallbacks = navigation.performance.mutation_style_append_fallbacks;
    adopted = adopted
        && retained_root_scheme_is(&navigation.page.stylesheet, root,
                                   "document", "light")
        && constructed_sheet_step(&navigation,
            "(()=>{globalThis.night=new CSSStyleSheet();"
            "night.replaceSync('html{color-scheme:dark}');"
            "document.adoptedStyleSheets=[night];"
            "globalThis.pocSummary='ADOPT'})()", "ADOPT")
        && retained_root_scheme_is(&navigation.page.stylesheet, root,
                                   "adopted", "dark")
        && constructed_sheet_step(&navigation,
            "(()=>{const s=document.createElement('style');"
            "s.textContent='html{color-scheme:only light}';"
            "document.body.append(s);globalThis.pocSummary='APPEND'})()",
            "APPEND")
        && retained_root_scheme_is(&navigation.page.stylesheet, root,
                                   "appended under adopted", "dark")
        && constructed_sheet_step(&navigation,
            "(()=>{document.adoptedStyleSheets=[];"
            "globalThis.pocSummary='RETIRE'})()", "RETIRE")
        && retained_root_scheme_is(&navigation.page.stylesheet, root,
                                   "adopted retired", "only light");
    /* Each change was applied to the sheet in place. */
    size_t in_place = navigation.performance.mutation_style_appends - appends;
    bool kept = navigation.performance.mutation_style_append_fallbacks
        == fallbacks;
    if (adopted && (in_place != 3 || !kept)) {
        fprintf(stderr, "retained gate: %zu in-place style changes, "
                "fallbacks %zu -> %zu\n", in_place, fallbacks,
                navigation.performance.mutation_style_append_fallbacks);
        adopted = false;
    }
    if (!adopted) fprintf(stderr, "retained gate: adopted steps failed\n");
    if (live) constructed_sheet_close(&navigation);
    return ok && adopted && budget->current == baseline;
}

static bool test_constructed_sheet_root_order_and_refusal(Budget *budget)
{
    size_t baseline = budget->current;
    static NavigationSession navigation;
    bool ok = constructed_sheet_open(&navigation, budget,
        "<x-host id=a></x-host><x-host id=b></x-host><p class=part>LIGHT</p>");
    ok = ok && constructed_sheet_step(&navigation,
        "(()=>{globalThis.red=new CSSStyleSheet();red.replaceSync("
        "'.part{color:#ff0000}'.repeat(140)+"
        "'.custom{--ink:#ff0000;color:var(--ink)}');"
        "globalThis.blue=new CSSStyleSheet();blue.replaceSync("
        "'.part{color:#0000ff}'.repeat(140)+"
        "'.custom{--ink:#0000ff;color:var(--ink)}');"
        "for(const id of ['a','b']){const r=document.getElementById(id)"
        ".attachShadow({mode:'open'});r.innerHTML='<p class=part>PART'"
        "+id.toUpperCase()+'</p><p class=custom>CUSTOM'+id.toUpperCase()"
        "+'</p>';globalThis[id]=r}"
        "a.adoptedStyleSheets=[red,blue];b.adoptedStyleSheets=[blue,red];"
        "globalThis.pocSummary='ROOT-ORDER'})()", "ROOT-ORDER");
    ok = ok && late_init_text_color(&navigation.page.layout, "PARTA") == 0x0000ff
        && late_init_text_color(&navigation.page.layout, "PARTB") == 0xff0000;
    ok = ok && late_init_text_color(&navigation.page.layout, "CUSTOMA") == 0x0000ff
        && late_init_text_color(&navigation.page.layout, "CUSTOMB") == 0xff0000;
    if (!ok) fprintf(stderr, "opposite adopted root order failed\n");
    ok = ok && data_attribute_step_matches_full(&navigation,
        "b.adoptedStyleSheets=[red,blue]", NULL);
    ok = ok && late_init_text_color(&navigation.page.layout, "PARTB") == 0x0000ff;
    /* Native presentation CSS is appended after constructed sheets. It
       must not inherit the confinement of the last shadow-only source. */
    static const char user_css[] =
        "body>p{--reader-ink:#123456;color:var(--reader-ink)!important}";
    NavigationUserCssTransaction *override = navigation_apply_user_css_begin(
        &navigation, user_css, sizeof(user_css) - 1u);
    ok = ok && override != NULL;
    if (override != NULL)
        navigation_apply_user_css_commit(&navigation, override);
    ok = ok && late_init_text_color(&navigation.page.layout, "LIGHT") == 0x123456
        && late_init_text_color(&navigation.page.layout, "PARTA") == 0x0000ff
        && late_init_text_color(&navigation.page.layout, "PARTB") == 0x0000ff;
    if (!ok) fprintf(stderr, "native CSS inherited adopted confinement\n");
    Stylesheet *sheet = &navigation.page.stylesheet;
    const lxb_dom_node_t *root = NULL;
    lxb_dom_node_t *list[DOCUMENT_ADOPTED_SHEETS_PER_ROOT] = {0};
    size_t length = 0;
    bool active = false;
    /* Drop one root without rebuilding. Refusing the replacement metadata
       must leave the old confinement intact, not publish global rules. */
    ok = ok && document_adoption_list_at(&navigation.page.document, 1,
        &root, list, &length, &active) && root != NULL;
    ok = ok && document_adoption_set(&navigation.page.document,
        (lxb_dom_node_t *) root, NULL, 0, NULL, NULL);
    const void *old_roots = sheet->scopes.adopted_scope_roots;
    uint64_t old_mask = sheet->scopes.adopted_shadow_only_mask;
    size_t old_count = sheet->scopes.adopted_scope_root_count;
    size_t limit = budget->limit;
    budget->limit = budget->current;
    bool updated = stylesheet_set_adopted_scopes(sheet,
        &navigation.page.document, NULL, 0, NULL, NULL);
    budget->limit = limit;
    ok = ok && !updated && sheet->scopes.adopted_scope_roots == old_roots
        && sheet->scopes.adopted_shadow_only_mask == old_mask
        && sheet->scopes.adopted_scope_root_count == old_count;
    if (!ok) fprintf(stderr, "adopted scope/order refusal failed\n");
    constructed_sheet_close(&navigation);
    return ok && budget->current == baseline;
}

static bool test_constructed_sheet_scope_refusal_keeps_document(Budget *budget)
{
    size_t baseline = budget->current;
    static NavigationSession navigation;
    bool ok = constructed_sheet_open(&navigation, budget,
        "<style>.base{color:#123456}</style><x-host id=a></x-host>"
        "<p id=base class=base>BASE</p><p id=public class=public>PUBLIC</p>"
        "<p id=private class=private>PRIVATE</p>");
    ok = ok && constructed_sheet_step(&navigation,
        "(()=>{const shared=new CSSStyleSheet(),confined=new CSSStyleSheet();"
        "shared.replaceSync('.public{--paint:#0000ff;color:var(--paint)}');"
        "confined.replaceSync('.private{color:#ff0000}');"
        "document.adoptedStyleSheets=[shared];"
        "const root=document.getElementById('a').attachShadow({mode:'open'});"
        "root.innerHTML='<p id=shadow class=private>SHADOW</p>';"
        "root.adoptedStyleSheets=[confined];"
        "globalThis.pocSummary='SCOPE-READY'})()", "SCOPE-READY");
    Stylesheet candidate = {0};
    tilefinch_test_faults()->refuse_next_adopted_scope_table = true;
    bool built = ok && stylesheet_build(&candidate, budget,
        &navigation.page.document, 480);
    tilefinch_test_faults()->refuse_next_adopted_scope_table = false;
    lxb_dom_node_t *root = lxb_dom_interface_node(navigation.page.document.html);
    ok = ok && built && candidate.scopes.adopted_scopes_failed;
    if (ok) {
        ComputedStyle base = style_for_node(&candidate, find_id(root, "base"), NULL);
        ComputedStyle public = style_for_node(&candidate, find_id(root, "public"), NULL);
        ComputedStyle private = style_for_node(&candidate, find_id(root, "private"), NULL);
        ok = base.color == 0x123456 && public.color == 0x0000ff
            && private.color != 0xff0000;
        if (!ok) fprintf(stderr, "refused scope colors=%06x/%06x/%06x mask=%llu\n",
            base.color, public.color, private.color,
            (unsigned long long) candidate.scopes.adopted_document_mask);
        ok = ok && stylesheet_set_adopted_scopes(&candidate,
            &navigation.page.document, NULL, 0, NULL, NULL)
            && !candidate.scopes.adopted_scopes_failed;
        lxb_dom_node_t *carrier = document_shadow_carrier_of_host(find_id(root, "a"));
        ComputedStyle shadow = style_for_node(&candidate,
            find_id(carrier, "shadow"), NULL);
        private = style_for_node(&candidate, find_id(root, "private"), NULL);
        ok = ok && shadow.color == 0xff0000 && private.color != 0xff0000;
        if (!ok) fprintf(stderr, "recovered scope colors=%06x/%06x carrier=%d\n",
            shadow.color, private.color, carrier != NULL);
        /* A formerly confined sheet gaining document scope must not be
           hidden by the old index partition during another refusal. */
        const lxb_dom_node_t *adopter = NULL;
        lxb_dom_node_t *list[DOCUMENT_ADOPTED_SHEETS_PER_ROOT] = {0};
        size_t count = 0;
        bool active = false;
        lxb_dom_node_t *global_sheets[2] = {0};
        ok = ok && document_adoption_list_at(&navigation.page.document, 0,
            &adopter, list, &count, &active) && adopter == NULL && count == 1;
        if (ok) global_sheets[0] = list[0];
        ok = ok && document_adoption_list_at(&navigation.page.document, 1,
            &adopter, list, &count, &active) && adopter == carrier && count == 1;
        if (ok) global_sheets[1] = list[0];
        ok = ok && document_adoption_set(&navigation.page.document, NULL,
            global_sheets, 2, NULL, NULL)
            && document_adoption_set(&navigation.page.document, carrier,
                NULL, 0, NULL, NULL);
        size_t limit = budget->limit;
        budget->limit = budget->current;
        bool updated = ok && stylesheet_set_adopted_scopes(&candidate,
            &navigation.page.document, NULL, 0, NULL, NULL);
        budget->limit = limit;
        private = style_for_node(&candidate, find_id(root, "private"), NULL);
        ok = ok && !updated && private.color == 0xff0000;
    }
    if (!ok) fprintf(stderr, "scope refusal lost document styles: built=%d\n", built);
    stylesheet_destroy(&candidate);
    constructed_sheet_close(&navigation);
    return ok && budget->current == baseline;
}

static bool test_constructed_sheet_source_bound_keeps_confinement(Budget *budget)
{
    size_t baseline = budget->current;
    static NavigationSession navigation;
    bool ok = true;
    for (size_t sources = STYLE_SOURCE_NODE_LIMIT - 2u;
         ok && sources <= STYLE_SOURCE_NODE_LIMIT + 1u; sources++) {
        char body[12288];
        size_t used = 0;
        for (size_t i = 0; i < sources; i++)
            used += (size_t) snprintf(body + used, sizeof(body) - used,
                "<style>.base{color:#123456}</style>");
        (void) snprintf(body + used, sizeof(body) - used,
            "<x-host id=a></x-host><p id=base class=base>BASE</p>"
            "<p id=private class=private>PRIVATE</p>"
            "<p id=second class=second>SECOND</p>");
        ok = constructed_sheet_open(&navigation, budget, body)
            && constructed_sheet_step(&navigation,
                "(()=>{const first=new CSSStyleSheet(),second=new CSSStyleSheet();"
                "first.replaceSync('.private{color:#ff0000}');"
                "second.replaceSync('.second{color:#0000ff}');"
                "const root=document.getElementById('a').attachShadow({mode:'open'});"
                "root.innerHTML='<p id=shadow class=private>SHADOW</p>';"
                "root.adoptedStyleSheets=[first,second];"
                "globalThis.pocSummary='BOUND-READY'})()", "BOUND-READY");
        Stylesheet candidate = {0};
        ok = ok && stylesheet_build(&candidate, budget,
            &navigation.page.document, 480);
        if (ok) {
            lxb_dom_node_t *root = lxb_dom_interface_node(navigation.page.document.html);
            ComputedStyle base = style_for_node(&candidate, find_id(root, "base"), NULL);
            ComputedStyle private = style_for_node(&candidate, find_id(root, "private"), NULL);
            ComputedStyle second = style_for_node(&candidate, find_id(root, "second"), NULL);
            ok = base.color == 0x123456 && private.color != 0xff0000
                && second.color != 0x0000ff;
            if (ok && candidate.scopes.adopted_source_count != 0) {
                lxb_dom_node_t *carrier = document_shadow_carrier_of_host(find_id(root, "a"));
                ComputedStyle shadow = style_for_node(&candidate,
                    find_id(carrier, "shadow"), NULL);
                ok = shadow.color == 0xff0000;
            }
            if (!ok) fprintf(stderr,
                "source-bound confinement failed at %zu sources: colors=%06x/%06x/%06x tracked=%u adopted=%u bounded=%d mask=%llu\n",
                sources, base.color, private.color, second.color,
                candidate.style_source_count, candidate.scopes.adopted_source_count,
                candidate.style_sources_bounded_out,
                (unsigned long long) candidate.scopes.adopted_shadow_only_mask);
        }
        stylesheet_destroy(&candidate);
        constructed_sheet_close(&navigation);
        ok = ok && budget->current == baseline;
    }
    return ok;
}

static bool test_constructed_sheet_scope_moves(Budget *budget)
{
    char body[2048];
    size_t used = (size_t) snprintf(body, sizeof(body),
        "<x-host id=a></x-host><x-host id=b></x-host>");
    /* The layout reuse owner retains styles only on pages of >=256 nodes. */
    for (size_t i = 0; i < 230; i++)
        used += (size_t) snprintf(body + used, sizeof(body) - used, "<i></i>");
    size_t baseline = budget->current;
    static NavigationSession navigation;
    bool ok = constructed_sheet_open(&navigation, budget, body);
    ok = ok && constructed_sheet_step(&navigation,
        "(()=>{const s=new CSSStyleSheet();s.replaceSync("
        "'.part{color:#0000ff}');globalThis.scoped=s;"
        "for(const id of ['a','b']){const root=document.getElementById(id)"
        ".attachShadow({mode:'open'});root.innerHTML="
        "'<p class=part>PART'+id.toUpperCase()+'</p>';globalThis[id]=root}"
        "a.adoptedStyleSheets=[s];globalThis.pocSummary='SCOPE-A'})()",
        "SCOPE-A");
    uint32_t a = late_init_text_color(&navigation.page.layout, "PARTA");
    uint32_t b = late_init_text_color(&navigation.page.layout, "PARTB");
    size_t rules = navigation.page.stylesheet.count;
    size_t full = navigation.performance.full_relayouts;
    if (ok && (a != 0x0000ff || b != 0x000000)) {
        fprintf(stderr, "scope a: a=%06x b=%06x\n", (unsigned) a,
                (unsigned) b);
        ok = false;
    }
    ok = ok && data_attribute_step_matches_full(&navigation,
        "b.adoptedStyleSheets=[scoped]", NULL);
    a = late_init_text_color(&navigation.page.layout, "PARTA");
    b = late_init_text_color(&navigation.page.layout, "PARTB");
    if (ok && (a != 0x0000ff || b != 0x0000ff
               || navigation.page.stylesheet.count != rules)) {
        fprintf(stderr, "scope a+b: a=%06x b=%06x rules=%zu/%zu\n",
                (unsigned) a, (unsigned) b,
                navigation.page.stylesheet.count, rules);
        ok = false;
    }
    ok = ok && data_attribute_step_matches_full(&navigation,
        "a.adoptedStyleSheets=[]", NULL);
    a = late_init_text_color(&navigation.page.layout, "PARTA");
    b = late_init_text_color(&navigation.page.layout, "PARTB");
    if (ok && (a != 0x000000 || b != 0x0000ff)) {
        fprintf(stderr, "scope b: a=%06x b=%06x\n", (unsigned) a,
                (unsigned) b);
        ok = false;
    }
    /* Adopted by the document too, it still does not reach into a tree
       that has not adopted it. */
    ok = ok && data_attribute_step_matches_full(&navigation,
        "document.adoptedStyleSheets=[scoped]", NULL);
    a = late_init_text_color(&navigation.page.layout, "PARTA");
    b = late_init_text_color(&navigation.page.layout, "PARTB");
    if (ok && (a != 0x000000 || b != 0x0000ff)) {
        fprintf(stderr, "scope document: a=%06x b=%06x\n", (unsigned) a,
                (unsigned) b);
        ok = false;
    }
    /* None of it reparsed the sheet. The data_attribute steps run a
       second, unretained relayout each, which is not a sheet rebuild. */
    if (ok && navigation.page.stylesheet.count != rules) {
        fprintf(stderr, "scope moves: rules %zu -> %zu, full %zu -> %zu\n",
                rules, navigation.page.stylesheet.count, full,
                navigation.performance.full_relayouts);
        ok = false;
    }
    constructed_sheet_close(&navigation);
    return ok && budget->current == baseline;
}

/* The page's rules stop at a shadow tree, and slot[name]::slotted() reaches
   the children of that slot only. */
static bool test_shadow_tree_isolation(Budget *budget)
{
    size_t baseline = budget->current;
    static NavigationSession navigation;
    bool ok = constructed_sheet_open(&navigation, budget,
        "<style>.part,i{color:#ff0000}*{--tone:#ff0000}</style>"
        "<i>PAGE</i><x-host id=a><i slot=one>ONE</i><u slot=two>TWO</u>"
        "<u>REST</u></x-host><x-host id=b></x-host>");
    ok = ok && constructed_sheet_step(&navigation,
        "(()=>{const r=document.getElementById('a')"
        ".attachShadow({mode:'open'});r.innerHTML='<style>"
        "slot[name=\"two\"]::slotted(*){color:#00ff00}"
        "slot:not([name])::slotted(*){color:#0000ff}</style>"
        "<slot name=one></slot><slot name=two></slot><slot></slot>"
        "<p class=part>IN<i>NER</i></p>"
        "<p style=\"color:var(--tone,#112233)\">TONE</p>"
        "<x-in id=n></x-in>';"
        /* An inner component's own sheet still reaches its host. */
        "const s=new CSSStyleSheet();s.replaceSync(':host{color:#445566}');"
        "const n=r.getElementById('n').attachShadow({mode:'open'});"
        "n.innerHTML='<b>NEST</b>';n.adoptedStyleSheets=[s];"
        "document.getElementById('b').attachShadow({mode:'open'}).innerHTML="
        "'<i class=part>PLAIN</i>';globalThis.pocSummary='ISOLATED'})()",
        "ISOLATED");
    static const struct { const char *text; uint32_t color; } expected[] = {
        {"PAGE", 0xff0000}, {"ONE", 0xff0000}, {"TWO", 0x00ff00},
        {"REST", 0x0000ff}, {"IN", 0x000000}, {"NER", 0x000000},
        {"TONE", 0xff0000}, {"NEST", 0x445566}, {"PLAIN", 0x000000}
    };
    for (size_t i = 0; ok && i < sizeof(expected) / sizeof(expected[0]); i++) {
        uint32_t color = late_init_text_color(&navigation.page.layout,
                                              expected[i].text);
        if (color != expected[i].color) {
            fprintf(stderr, "shadow isolation: %s=%06x\n", expected[i].text,
                    (unsigned) color);
            ok = false;
        }
    }
    constructed_sheet_close(&navigation);
    return ok && budget->current == baseline;
}

/* A full stylesheet rebuild replays an adopted sheet's cached parsed form
   instead of reparsing its text (container scopes included); the form is
   kept from the second parse on, a text change drops it, and teardown
   returns it. */
static bool test_constructed_sheet_parse_cache(Budget *budget)
{
    size_t baseline = budget->current;
    static NavigationSession navigation;
    bool ok = constructed_sheet_open(&navigation, budget,
        "<style id=own>@layer a{b{top:0}}.own{color:#ff0000}</style>"
        "<p class=own>OWN</p>"
        "<p class=cached>CACHED</p><p class=after>AFTER</p>");
    ok = ok && constructed_sheet_step(&navigation,
        "(()=>{let css='.cached{color:#0000ff}';"
        "for(let i=0;i<200;i++)css+='.pad'+i+'{margin-left:'+i+'px}';"
        "css+='@container (min-width:10px){.inside{display:none}}"
        "@media (min-width:1px){.after{color:#00ff00}}';"
        "globalThis.cachedCss=css;const s=new CSSStyleSheet();"
        "s.replaceSync(css);globalThis.cachedSheet=s;"
        "document.adoptedStyleSheets=[s];"
        "globalThis.pocSummary='CACHE-ADOPT'})()", "CACHE-ADOPT");
    size_t rules = navigation.page.stylesheet.count;
    /* Replacing identical text needs no reparse or second cached form. */
    size_t full_before_noop = navigation.performance.full_relayouts;
    ok = ok && constructed_sheet_step(&navigation,
        "document.getElementById('own').textContent="
        "'@layer a{b{top:0}}.own{color:#ff0000}';globalThis.pocSummary='NOOP'", "NOOP");
    ok = ok && navigation.performance.full_relayouts == full_before_noop;
    /* Parsed once, nothing is cached; a layered document <style> change
       rebuilds the whole sheet, the second parse, which keeps the form. */
    bool uncached = document_constructed_sheet_cache_bytes(
        &navigation.page.document) == 0;
    ok = ok && constructed_sheet_step(&navigation,
        "document.getElementById('own').textContent="
        "'@layer a{b{top:0}}.own{color:#fe0000}';globalThis.pocSummary='FIRST'", "FIRST");
    size_t cached_bytes = document_constructed_sheet_cache_bytes(
        &navigation.page.document);
    if (ok && (!uncached || cached_bytes == 0
               || cached_bytes > DOCUMENT_CONSTRUCTED_CACHE_LIMIT)) {
        fprintf(stderr, "parse cache: uncached=%d then %zu bytes\n",
                (int) uncached, cached_bytes);
        ok = false;
    }
    /* The next rebuild replays it. */
    size_t full = navigation.performance.full_relayouts;
    uint64_t css_before = tilefinch_work_tally.css_bytes;
    ok = ok && constructed_sheet_step(&navigation,
        "document.getElementById('own').textContent="
        "'@layer a{b{top:0}}.own{color:#ff00ff}';globalThis.pocSummary='REBUILD'", "REBUILD");
    uint64_t rebuilt = tilefinch_work_tally.css_bytes - css_before;
    if (ok && (navigation.performance.full_relayouts == full
               || rebuilt >= 1000u
               || navigation.page.stylesheet.count != rules
               || late_init_text_color(&navigation.page.layout, "CACHED")
                      != 0x0000ff
               || late_init_text_color(&navigation.page.layout, "AFTER")
                      != 0x00ff00
               || late_init_text_color(&navigation.page.layout, "OWN")
                      != 0xff00ff)) {
        fprintf(stderr, "parse cache rebuild: full %zu->%zu css=%llu "
                "rules %zu->%zu\n", full,
                navigation.performance.full_relayouts,
                (unsigned long long) rebuilt, rules,
                navigation.page.stylesheet.count);
        ok = false;
    }
    /* New text: the stale form is dropped and the sheet parsed again. */
    ok = ok && constructed_sheet_step(&navigation,
        "cachedSheet.replaceSync(cachedCss.replace('#0000ff','#00ffff'));"
        "document.getElementById('own').textContent='@layer a{b{top:0}}.own{color:#ff0000}';"
        "globalThis.pocSummary='REPARSE'", "REPARSE");
    if (ok && late_init_text_color(&navigation.page.layout, "CACHED")
                  != 0x00ffff) {
        fprintf(stderr, "parse cache: stale form replayed\n");
        ok = false;
    }
    constructed_sheet_close(&navigation);
    return ok && budget->current == baseline;
}

/* Elements outside every adopting shadow root never see a shadow-scoped
   adopted rule as a rule-index candidate: a component sheet costs the
   light DOM nothing, however many of its classes the page also uses. */
static bool test_constructed_sheet_index_scoping(Budget *budget)
{
    char body[4096];
    size_t used = (size_t) snprintf(body, sizeof(body),
        "<x-host id=host></x-host>");
    for (size_t i = 0; i < 100; i++)
        used += (size_t) snprintf(body + used, sizeof(body) - used,
                                  "<p class=lit>LIGHT%zu</p>", i);
    size_t baseline = budget->current;
    static NavigationSession navigation;
    bool ok = constructed_sheet_open(&navigation, budget, body);
    ok = ok && constructed_sheet_step(&navigation,
        "(()=>{globalThis.root=document.getElementById('host')"
        ".attachShadow({mode:'open'});"
        "root.innerHTML='<p class=lit>INNER</p>';"
        "globalThis.pocSummary='SHADOW'})()", "SHADOW");
    /* Candidates of one full restyle, retained styles discarded. */
    uint64_t before = tilefinch_work_tally.style_rule_candidates;
    layout_reuse_cache_reset(navigation.page.layout_reuse);
    ok = ok && navigation_relayout(&navigation);
    uint64_t plain = tilefinch_work_tally.style_rule_candidates - before;
    ok = ok && constructed_sheet_step(&navigation,
        "(()=>{let css='';for(let i=0;i<200;i++)"
        "css+='.lit{margin-left:'+(i%3)+'px}';"
        "css+='.lit{color:#0000ff}';const s=new CSSStyleSheet();"
        "s.replaceSync(css);root.adoptedStyleSheets=[s];"
        "globalThis.pocSummary='SCOPED'})()", "SCOPED");
    before = tilefinch_work_tally.style_rule_candidates;
    layout_reuse_cache_reset(navigation.page.layout_reuse);
    ok = ok && navigation_relayout(&navigation);
    uint64_t scoped = tilefinch_work_tally.style_rule_candidates - before;
    uint32_t inner = late_init_text_color(&navigation.page.layout, "INNER");
    uint32_t light = late_init_text_color(&navigation.page.layout, "LIGHT7");
    /* INNER and its ancestors may consider the 201 rules; 100 light
       paragraphs would add 20,100. */
    if (ok && (scoped > plain + 2000u || inner != 0x0000ff
               || light != 0x000000)) {
        fprintf(stderr, "index scoping: candidates %llu -> %llu "
                "inner=%06x light=%06x\n", (unsigned long long) plain,
                (unsigned long long) scoped, (unsigned) inner,
                (unsigned) light);
        ok = false;
    }
    constructed_sheet_close(&navigation);
    return ok && budget->current == baseline;
}

/* A var() lookup for an element outside every adopting shadow root never
   scans the custom-property rules of a shadow-only adopted sheet. */
static bool test_constructed_sheet_custom_index_scoping(Budget *budget)
{
    char body[4096];
    size_t used = (size_t) snprintf(body, sizeof(body),
        "<style>:root{--tone:#000000}.lit{color:var(--tone)}</style>"
        "<x-host id=host></x-host>");
    for (size_t i = 0; i < 100; i++)
        used += (size_t) snprintf(body + used, sizeof(body) - used,
                                  "<p class=lit>LIGHT%zu</p>", i);
    size_t baseline = budget->current;
    static NavigationSession navigation;
    bool ok = constructed_sheet_open(&navigation, budget, body);
    ok = ok && constructed_sheet_step(&navigation,
        "(()=>{globalThis.root=document.getElementById('host')"
        ".attachShadow({mode:'open'});"
        "root.innerHTML='<p class=lit>INNER</p>';"
        "let css='';for(let i=0;i<200;i++)css+='.lit{--tone:#00ff00}';"
        "css+='.lit{--tone:#0000ff;color:var(--tone)}';"
        "const s=new CSSStyleSheet();"
        "s.replaceSync(css);root.adoptedStyleSheets=[s];"
        "globalThis.pocSummary='CUSTOM'})()", "CUSTOM");
    size_t before = navigation.page.stylesheet.variable_rule_candidates;
    layout_reuse_cache_reset(navigation.page.layout_reuse);
    ok = ok && navigation_relayout(&navigation);
    size_t scanned = navigation.page.stylesheet.variable_rule_candidates
        - before;
    uint32_t inner = late_init_text_color(&navigation.page.layout, "INNER");
    uint32_t light = late_init_text_color(&navigation.page.layout, "LIGHT7");
    /* 101 paragraphs read --tone; scanning the 201 scoped declarations
       for the 100 light ones would add 20,100. */
    if (ok && (scanned > 3000u || inner != 0x0000ff || light != 0x000000)) {
        fprintf(stderr, "custom index scoping: scanned %zu inner=%06x "
                "light=%06x\n", scanned, (unsigned) inner, (unsigned) light);
        ok = false;
    }
    constructed_sheet_close(&navigation);
    return ok && budget->current == baseline;
}

/* A sheet no list adopts and no script references is collected, native
   element and registration included; teardown returns every byte. */
static bool test_constructed_sheet_lifetime(Budget *budget)
{
    size_t baseline = budget->current;
    static NavigationSession navigation;
    bool ok = constructed_sheet_open(&navigation, budget,
        "<p class=kept>KEPT</p>");
    ok = ok && constructed_sheet_step(&navigation,
        "(()=>{for(let i=0;i<3;i++){const s=new CSSStyleSheet();"
        "s.replaceSync('.gone'+i+'{color:red}');"
        "document.adoptedStyleSheets=[s]}"
        "const kept=new CSSStyleSheet();kept.replaceSync("
        "'.kept{color:#0000ff}');document.adoptedStyleSheets=[kept];"
        "globalThis.pocSummary='LIFETIME-OK'})()", "LIFETIME-OK");
    size_t registered = document_constructed_sheet_count(
        &navigation.page.document);
    for (int round = 0; ok && round < 3; round++) {
        (void) script_runtime_collect_and_trim(navigation.page.runtime);
        /* Wrapper finalization runs as a job between tasks. */
        ok = script_runtime_evaluate_diagnostic(
                 navigation.page.runtime, "void 0", "<collect>",
                 &navigation.page.script_result)
            && script_runtime_advance(navigation.page.runtime, 16, 32,
                                      &navigation.page.script_result);
        if (script_runtime_consume_relayout(navigation.page.runtime))
            ok = ok && navigation_relayout(&navigation);
    }
    size_t collected = document_constructed_sheet_count(
        &navigation.page.document);
    uint32_t kept = late_init_text_color(&navigation.page.layout, "KEPT");
    if (ok && (registered != 4 || collected != 1 || kept != 0x0000ff)) {
        fprintf(stderr, "constructed lifetime: registered=%zu "
                "collected=%zu kept=%06x\n", registered, collected,
                (unsigned) kept);
        ok = false;
    }
    constructed_sheet_close(&navigation);
    if (ok && budget->current != baseline)
        fprintf(stderr, "constructed lifetime: %zu bytes after teardown\n",
                budget->current - baseline);
    return ok && budget->current == baseline;
}

typedef struct {
    unsigned boundaries;
    bool queued;
    bool borrowed;
} IdleInputProbe;

static bool test_idle_input_cooperate(void *context, const char *phase,
                                      size_t units, unsigned boundary)
{
    IdleInputProbe *probe = context;
    (void) phase; (void) units;
    if (boundary & TILEFINCH_COOPERATE_RENDER_INPUT) {
        probe->boundaries++;
        probe->borrowed |= (boundary & TILEFINCH_COOPERATE_RENDER_SHELL_BORROWED) != 0;
        bool proceed = !probe->queued;
        /* Model a press just after the first poll. The admitted tile may
           finish, but the next safe boundary must leave its cursor alone. */
        probe->queued = true;
        return proceed;
    }
    return true;
}

static bool test_layout_cooperate(void *context, const char *phase,
                                  size_t completed_work_units)
{
    LayoutCooperateProbe *probe = context;
    /* layout_cooperate_timed yields here only after eight milliseconds of
       preparation, so whether it happens at all depends on machine load.
       Let it continue without counting it, or a loaded run would cancel a
       relayout the test expects to finish (and shift every count below). */
    if (strcmp(phase, "layout-prepare") == 0) return true;
    bool index_phase = strcmp(phase, "layout-index") == 0;
    bool resource_phase = strcmp(phase, "resource") == 0;
    bool script_phase = strcmp(phase, "script") == 0;
    bool style_phase = strcmp(phase, "layout-style") == 0;
    if ((!index_phase && !resource_phase && !script_phase
         && !style_phase && strcmp(phase, "layout") != 0)
        || completed_work_units == 0) {
        return false;
    }
    probe->calls++;
    if (index_phase) probe->index_calls++;
    if (resource_phase) probe->resource_calls++;
    if (script_phase) probe->script_calls++;
    if (style_phase) probe->style_calls++;
    if (probe->cancel_at != 0 && probe->calls >= probe->cancel_at) {
        return false;
    }
    if (probe->cancel_index_at != 0 && index_phase
        && probe->index_calls >= probe->cancel_index_at) return false;
    if (probe->cancel_resource_at != 0 && resource_phase
        && probe->resource_calls >= probe->cancel_resource_at) return false;
    if (probe->cancel_style_at != 0 && style_phase
        && probe->style_calls >= probe->cancel_style_at) return false;
    return probe->cancel_script_at == 0 || !script_phase
           || probe->script_calls < probe->cancel_script_at;
}


/* A stand-in for an optional cache: the heap-growth test's reclaim hook
   releases it when the page needs the room. */
static void *grow_test_cache;
static Budget *grow_test_budget;
static size_t grow_test_reclaim(void *opaque, size_t needed)
{
    (void) opaque;
    (void) needed;
    if (grow_test_cache == NULL || grow_test_budget == NULL) return 0;
    size_t before = budget_remaining(grow_test_budget);
    budget_free(grow_test_budget, grow_test_cache);
    grow_test_cache = NULL;
    return budget_remaining(grow_test_budget) - before;
}

/* Suite bodies stay in one translation unit so allocator and callback
   fixtures preserve their established process-local semantics. */
#include "suites/foundation_platform.inc"
#include "suites/foundation_document.inc"
/* Paint-ahead: with spare tile slots, idle work rasterizes the rows below
   the presented screen, so one Page Down (238 px) is served from the cache
   with no raster on the input path. */
static int test_tile_paint_ahead(void)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    enum { STRIPES = 40 };
    DrawCommand commands[STRIPES];
    for (int i = 0; i < STRIPES; i++) {
        commands[i] = (DrawCommand) {
            .x = 0, .y = i * 100, .width = 480, .height = 100,
            .color = (uint32_t) (0x102030u * (unsigned) (i + 1)) & 0xffffffu,
            .opacity_scale = 256, .type = DRAW_FILL_RECT
        };
    }
    LayoutDocument layout = {
        .budget = &budget, .commands = commands, .count = STRIPES,
        .width = 480, .scroll_width = 480, .height = STRIPES * 100,
        .page_background = 0xffffff
    };
    TileCache cache;
    uint16_t *frame = budget_malloc(&budget, 480u * 272u * sizeof(*frame));
    CHECK(frame != NULL && tile_cache_init(&cache, &budget, &layout, 24)
          && tile_cache_set_frame(&cache, frame, 480u * 272u)
          && tile_cache_render_frame(&cache, 395, 480, 272, NULL));
    /* The engine schedules the row just below the screen after a frame. */
    tile_cache_schedule_prefetch_row(&cache, 395 + 272 + 127, 480);
    for (int pumps = 0; pumps < 64 && tile_cache_idle_work_pending(&cache);
         pumps++) {
        (void) tile_cache_run_idle_work(&cache, 1000000u, 64u);
    }
    /* Three visible rows (twelve tiles) plus two rows ahead. */
    CHECK(tile_cache_prefetch_satisfied(&cache)
          && cache.tiles_allocated == 20);
    size_t misses = cache.misses, rasterized = cache.rasterized;
    CHECK(tile_cache_render_frame(&cache, 395 + 238, 480, 272, NULL));
    if (cache.misses != misses || cache.rasterized != rasterized) {
        fprintf(stderr, "paint-ahead misses=%zu rasterized=%zu tiles=%zu\n",
                cache.misses - misses, cache.rasterized - rasterized,
                cache.tiles_allocated);
    }
    CHECK(cache.misses == misses && cache.rasterized == rasterized
          && !tile_cache_prefetch_satisfied(&cache));
    tile_cache_destroy(&cache);
    /* A paint-ahead tile outlasts the PSP's idle budget, so that budget
       alone would stop each turn after one tile; a press right after a page
       settled (a list restored from history) then found the next screen
       half drawn. Tiles keep a turn for up to one frame period instead. */
    CHECK(tile_cache_init(&cache, &budget, &layout, 24)
          && tile_cache_set_frame(&cache, frame, 480u * 272u)
          && tile_cache_render_frame(&cache, 395, 480, 272, NULL));
    tile_cache_schedule_prefetch_row(&cache, 395 + 272 + 127, 480);
    size_t turn_rasterized = cache.rasterized;
    (void) tile_cache_run_idle_work(&cache, 1u, 64u);
    if (cache.rasterized - turn_rasterized < 2u) {
        fprintf(stderr, "paint-ahead turn rasterized=%zu units=%zu\n",
                cache.rasterized - turn_rasterized, cache.idle_units);
    }
    CHECK(cache.idle_slices == 1u
          && cache.rasterized - turn_rasterized >= 2u);
    tile_cache_destroy(&cache);
    budget_free(&budget, frame);
    CHECK(budget.current == 0);
    return 0;
}

/* Separate fixed elements stack by z-index, not by the order their ranges
   were registered: Wikipedia's z-index:2 menu drawer precedes its
   z-index:1 page scrim in the document and must paint above it, on both the
   retained fixed-layer path and the direct overlay path. */
static int test_fixed_overlays_follow_z_index(Budget *budget)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0}"
        "#drawer{position:fixed;top:0;left:0;bottom:0;width:200px;"
        "z-index:2;background:#00ff00}"
        "#mask{position:fixed;top:0;left:0;right:0;bottom:0;z-index:1;"
        "background:#ff0000}</style><body><p>page</p>"
        "<div id=drawer></div><div id=mask></div></body>";
    for (int direct = 0; direct < 2; direct++) {
        PocDocument document = {0};
        Stylesheet stylesheet = {0};
        LayoutDocument layout = {0};
        CHECK(document_parse(&document, budget, html, sizeof(html) - 1, 17)
              && stylesheet_build(&stylesheet, budget, &document, 480)
              && layout_build(&layout, budget, &document, &stylesheet,
                              NULL, NULL, 480));
        TileCache cache;
        uint16_t *frame = budget_malloc(budget, 480u * 272u * sizeof(*frame));
        CHECK(frame != NULL && tile_cache_init(&cache, budget, &layout, 24)
              && tile_cache_set_frame(&cache, frame, 480u * 272u));
        if (direct) {
            /* An interleaved bounded range forces the direct path; model
               that by refusing the retained layer. */
            cache.fixed_ready = false;
            setenv("TILEFINCH_DISABLE_FIXED_CACHE", "1", 1);
        }
        CHECK(tile_cache_render_frame(&cache, 0, 480, 272, NULL));
        if (direct) unsetenv("TILEFINCH_DISABLE_FIXED_CACHE");
        CHECK(frame[100u * 480u + 50u] == 0x07e0u
              && frame[100u * 480u + 400u] == 0xf800u);
        tile_cache_destroy(&cache);
        budget_free(budget, frame);
        layout_destroy(&layout);
        stylesheet_destroy(&stylesheet);
        document_destroy(&document);
    }
    return 0;
}

/* `html, body { overflow-x: hidden }` flags every command of a long page
   as overflow content. The accelerator kept one geometry entry per flagged
   command and refused itself past 256 KiB (about 5,400 commands), so all
   clipped content was painted again on every frame. Runs of commands that
   the same clip boxes apply to share one entry, and the allowance grows
   with the page; the frames match the uncached fallback. */
static int test_overflow_cache_long_clipped_page(Budget *budget)
{
    enum { PARAGRAPHS = 4000 };
    static char html[PARAGRAPHS * 64 + 256];
    size_t used = (size_t) snprintf(html, sizeof(html),
        "<!doctype html><style>html,body{overflow-x:hidden;margin:0}"
        "p{margin:0}.c{color:#aa0000}</style><body>");
    for (int i = 0; i < PARAGRAPHS; i++)
        used += (size_t) snprintf(html + used, sizeof(html) - used,
            "<p>row %d <span class=c>red</span> words</p>", i);
    snprintf(html + used, sizeof(html) - used, "</body>");
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, html, strlen(html), 17)
          && stylesheet_build(&stylesheet, budget, &document, 480)
          && layout_build(&layout, budget, &document, &stylesheet,
                          NULL, NULL, 480));
    size_t flagged = 0;
    for (size_t i = 0; layout.command_flags != NULL && i < layout.count; i++)
        if (layout.command_flags[i] & LAYOUT_COMMAND_OVERFLOW) flagged++;
    /* Past the old cap: one 48-byte entry per flagged command. */
    CHECK(flagged * 48u > TILEFINCH_OVERFLOW_CACHE_BYTES);
    TileCache cache, uncached;
    uint16_t *frame = budget_malloc(budget, 480u * 272u * sizeof(*frame));
    uint16_t *expected = budget_malloc(budget, 480u * 272u * sizeof(*frame));
    CHECK(frame != NULL && expected != NULL
          && tile_cache_init(&cache, budget, &layout, 24)
          && tile_cache_set_frame(&cache, frame, 480u * 272u)
          && tile_cache_init(&uncached, budget, &layout, 24)
          && tile_cache_set_frame(&uncached, expected, 480u * 272u));
    uncached.overflow_cache_disabled = true;
    const int offsets[] = {0, 272, layout.height / 2, layout.height - 272};
    for (size_t i = 0; i < sizeof(offsets) / sizeof(offsets[0]); i++) {
        CHECK(tile_cache_render_frame(&cache, offsets[i], 480, 272, NULL)
              && tile_cache_render_frame(&uncached, offsets[i], 480, 272,
                                         NULL)
              && memcmp(frame, expected, 480u * 272u * sizeof(*frame)) == 0);
    }
    /* A repeated frame copies tiles: no clipped command is painted into
       the frame again. */
    size_t direct = cache.overflow_direct_commands;
    CHECK(tile_cache_render_frame(&cache, offsets[3], 480, 272, NULL));
    if (cache.overflow_cache_builds != 1 || cache.overflow_cache_fallbacks != 0
        || cache.overflow_direct_commands != direct
        || cache.overflow_tile_commands == 0
        || cache.overflow_cache_bytes > TILEFINCH_OVERFLOW_CACHE_BYTES) {
        fprintf(stderr, "long clipped page: flagged %zu builds %zu "
                "fallbacks %zu direct %zu->%zu tile %zu bytes %zu\n",
                flagged, (size_t) cache.overflow_cache_builds,
                (size_t) cache.overflow_cache_fallbacks, direct,
                (size_t) cache.overflow_direct_commands,
                (size_t) cache.overflow_tile_commands,
                (size_t) cache.overflow_cache_bytes);
        CHECK(false);
    }
    tile_cache_destroy(&uncached);
    tile_cache_destroy(&cache);
    budget_free(budget, expected);
    budget_free(budget, frame);
    layout_destroy(&layout);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    return 0;
}

/* The fixed and sticky passes ran once per composed frame over the whole
   display list, each command checked against every fixed range, even with
   the fixed layer cached: a fixed header over 8,000 paragraphs cost twice
   what it cost over 1,000. They now visit only the fixed and sticky
   commands, so a frame's work there does not depend on the page's length.
   Pixels are covered by the lab frame hashes. */
static int test_overlay_passes_skip_unrelated_commands(Budget *budget)
{
    uint64_t per_frame[2] = {0, 0};
    for (int size = 0; size < 2; size++) {
        int paragraphs = size == 0 ? 300 : 3000;
        static char html[3000 * 48 + 1024];
        size_t used = (size_t) snprintf(html, sizeof(html),
            "<!doctype html><style>body{margin:0}"
            "#h{position:fixed;top:0;left:0;width:480px;height:20px;"
            "background:#123;color:#fff;z-index:4}"
            "h2{position:sticky;top:20px;margin:0;background:#ddd}"
            ".z{position:relative;z-index:2}</style><body>"
            "<div id=h>Head <b>x</b></div><h2>Sticky</h2>");
        for (int i = 0; i < paragraphs; i++)
            used += (size_t) snprintf(html + used, sizeof(html) - used,
                "<p%s>row %d</p>", i % 50 == 0 ? " class=z" : "", i);
        CHECK(used < sizeof(html));
        PocDocument document = {0};
        Stylesheet stylesheet = {0};
        LayoutDocument layout = {0};
        CHECK(document_parse(&document, budget, html, used, 23)
              && stylesheet_build(&stylesheet, budget, &document, 480)
              && layout_build(&layout, budget, &document, &stylesheet,
                              NULL, NULL, 480));
        CHECK(layout.fixed_count != 0 && layout.sticky_count != 0
              && layout.paint_order_count == layout.count);
        TileCache cache;
        uint16_t *frame = budget_malloc(budget, 480u * 272u * sizeof(*frame));
        CHECK(frame != NULL && tile_cache_init(&cache, budget, &layout, 24)
              && tile_cache_set_frame(&cache, frame, 480u * 272u)
              && tile_cache_render_frame(&cache, 0, 480, 272, NULL));
        uint64_t visited = cache.overlay_commands_visited;
        enum { FRAMES = 8 };
        for (int f = 1; f <= FRAMES; f++)
            CHECK(tile_cache_render_frame(&cache, f * 40, 480, 272, NULL));
        per_frame[size] = (cache.overlay_commands_visited - visited) / FRAMES;
        bool once = cache.overlay_index_builds == 1;
        if (!once || per_frame[size] > 64u)
            fprintf(stderr, "overlay passes: %d paragraphs, %zu commands, "
                    "%llu visits per frame, %zu index builds\n", paragraphs,
                    layout.count, (unsigned long long) per_frame[size],
                    cache.overlay_index_builds);
        CHECK(once && per_frame[size] <= 64u);
        tile_cache_destroy(&cache);
        budget_free(budget, frame);
        layout_destroy(&layout);
        stylesheet_destroy(&stylesheet);
        document_destroy(&document);
    }
    CHECK(per_frame[0] == per_frame[1]);
    return 0;
}

/* A header above its menu's fixed backdrop is painted over it in every
   frame. A closed menu leaves the backdrop there, faded to nothing: it is
   under nobody. */
static int test_faded_layer_raises_nothing(Budget *budget)
{
    for (int faded = 0; faded < 2; faded++) {
        char html[1024];
        int used = snprintf(html, sizeof(html),
            "<!doctype html><style>body{margin:0}"
            "#h{position:sticky;top:0;height:40px;z-index:4;background:#fff;"
            "box-shadow:0 1px 9px #000}"
            "#b{position:fixed;inset:0;background:#0008;opacity:%d}"
            "p{height:3000px}</style><body><div id=h>Head<div id=b></div>"
            "<div style='position:relative;z-index:2'>Menu</div></div>"
            "<p>text</p>", !faded);
        CHECK(used > 0 && (size_t) used < sizeof(html));
        PocDocument document = {0};
        Stylesheet stylesheet = {0};
        LayoutDocument layout = {0};
        CHECK(document_parse(&document, budget, html, (size_t) used, 23)
              && stylesheet_build(&stylesheet, budget, &document, 480)
              && layout_build(&layout, budget, &document, &stylesheet,
                              NULL, NULL, 480));
        CHECK(layout.fixed_count == 1 && layout.command_flags != NULL);
        size_t raised = 0;
        for (size_t i = 0; i < layout.count; i++)
            raised += (layout.command_flags[i] & LAYOUT_COMMAND_RAISED) != 0;
        CHECK((raised == 0) == (faded != 0));
        layout_destroy(&layout);
        stylesheet_destroy(&stylesheet);
        document_destroy(&document);
    }
    return 0;
}

/* A stuck sticky header whose child clips its overflow dropped the cached
   overflow geometry: each of its clipped commands walked every node box
   (twice, for its clips and their origins), so a frame cost 174 us over
   1,000 rows and 1.26 ms over 8,000 on the host. The cached clip boxes are
   now moved instead, so the boxes examined per frame do not depend on the
   page's length, and the frames match the uncached walk. The third page
   has more clipped boxes in the header than the per-frame list holds. A
   blended box keeps the header from being drawn once and copied. */
static int test_stuck_sticky_overflow_uses_cache(Budget *budget)
{
    uint64_t per_frame[3] = {0, 0, 0};
    for (int size = 0; size < 3; size++) {
        int rows = size == 1 ? 4000 : 500;
        int titles = size == 2 ? 30 : 1;
        static char html[4000 * 32 + 4096];
        size_t used = (size_t) snprintf(html, sizeof(html),
            "<!doctype html><style>html,body{overflow-x:hidden;margin:0}"
            "header{position:sticky;top:0;height:44px;background:#00f}"
            ".in{overflow:hidden;height:40px;border-radius:12px;"
            "background:#f00}"
            ".in div{float:left;width:8px;height:60px;background:#0f0;"
            "margin:1px}"
            ".t{overflow:hidden;white-space:nowrap;width:60px;color:#fff}"
            ".b{height:1px;background:#ff0;mix-blend-mode:multiply}"
            ".r{height:10px;background:#eee;margin:2px}</style><body>"
            "<div class=r></div><header><div class=in>");
        for (int i = 0; i < 40; i++)
            used += (size_t) snprintf(html + used, sizeof(html) - used,
                                      "<div></div>");
        used += (size_t) snprintf(html + used, sizeof(html) - used, "</div>");
        for (int i = 0; i < titles; i++)
            used += (size_t) snprintf(html + used, sizeof(html) - used,
                "<div class=t>a long clipped header title %d</div>", i);
        used += (size_t) snprintf(html + used, sizeof(html) - used,
                                  "<div class=b></div></header>");
        for (int i = 0; i < rows; i++)
            used += (size_t) snprintf(html + used, sizeof(html) - used,
                                      "<div class=r></div>");
        CHECK(used < sizeof(html));
        PocDocument document = {0};
        Stylesheet stylesheet = {0};
        LayoutDocument layout = {0};
        CHECK(document_parse(&document, budget, html, used, 29)
              && stylesheet_build(&stylesheet, budget, &document, 480)
              && layout_build(&layout, budget, &document, &stylesheet,
                              NULL, NULL, 480));
        CHECK(layout.sticky_count != 0 && layout.command_flags != NULL);
        TileCache cache, uncached;
        uint16_t *frame = budget_malloc(budget, 480u * 272u * sizeof(*frame));
        uint16_t *expected =
            budget_malloc(budget, 480u * 272u * sizeof(*frame));
        CHECK(frame != NULL && expected != NULL
              && tile_cache_init(&cache, budget, &layout, 24)
              && tile_cache_set_frame(&cache, frame, 480u * 272u)
              && tile_cache_init(&uncached, budget, &layout, 24)
              && tile_cache_set_frame(&uncached, expected, 480u * 272u));
        uncached.overflow_cache_disabled = true;
        const int offsets[] = {0, 7, 300, 2000, 3000};
        for (size_t i = 0; i < sizeof(offsets) / sizeof(offsets[0]); i++) {
            CHECK(tile_cache_render_frame(&cache, offsets[i], 480, 272, NULL)
                  && tile_cache_render_frame(&uncached, offsets[i], 480, 272,
                                             NULL));
            if (memcmp(frame, expected, 480u * 272u * sizeof(*frame)) != 0) {
                size_t at = 0;
                while (frame[at] == expected[at]) at++;
                fprintf(stderr, "stuck sticky overflow: scroll %d differs "
                        "at %zu,%zu: %04x vs %04x\n", offsets[i], at % 480u,
                        at / 480u, frame[at], expected[at]);
                CHECK(false);
            }
        }
        /* Stuck: the green floats paint at the top inside the rounded
           clip, which cuts the corner. */
        CHECK(frame[10u * 480u + 5u] == 0x07e0u && frame[0] != 0x07e0u);
        CHECK(uncached.sticky_overflow_box_visits >= layout.node_box_count);
        enum { FRAMES = 4 };
        uint64_t visits = cache.sticky_overflow_box_visits;
        for (int f = 1; f <= FRAMES; f++)
            CHECK(tile_cache_render_frame(&cache, 3000 + f * 9, 480, 272,
                                          NULL));
        per_frame[size] = (cache.sticky_overflow_box_visits - visits) / FRAMES;
        uint64_t limit = size == 2 ? 4096u : 64u;
        if (per_frame[size] == 0 || per_frame[size] > limit
            || cache.overflow_cache_fallbacks != 0)
            fprintf(stderr, "stuck sticky overflow: %d rows, %zu boxes, "
                    "%llu box visits per frame, %zu cache fallbacks\n", rows,
                    layout.node_box_count,
                    (unsigned long long) per_frame[size],
                    cache.overflow_cache_fallbacks);
        CHECK(per_frame[size] != 0 && per_frame[size] <= limit
              && cache.overflow_cache_fallbacks == 0);
        tile_cache_destroy(&uncached);
        tile_cache_destroy(&cache);
        budget_free(budget, expected);
        budget_free(budget, frame);
        layout_destroy(&layout);
        stylesheet_destroy(&stylesheet);
        document_destroy(&document);
    }
    CHECK(per_frame[0] == per_frame[1]);
    return 0;
}

/* A text run was walked glyph by glyph to its end for every tile it
   crossed, so one unbroken 50,000-character line cost 31 ms per host frame
   (and 1.5 to 3 s on the PSP). A left-to-right run now stops two ems past
   the tile, so a frame's glyph work follows the screen's width, not the
   line's length. Negative letter spacing can move the pen left, so such a
   run is still walked to its end. */
static int test_long_text_run_stops_past_target(Budget *budget)
{
    uint64_t steps[3] = {0, 0, 0};
    FontSet fonts;
    CHECK(font_set_load(&fonts, budget, TILEFINCH_TEST_SANS_FONT, NULL, NULL,
                        NULL, NULL, NULL, NULL, 2u * 1024u * 1024u));
    for (int variant = 0; variant < 3; variant++) {
        int characters = variant == 0 ? 4000 : 16000;
        static char html[16000 + 512];
        size_t used = (size_t) snprintf(html, sizeof(html),
            "<!doctype html><body style='margin:0'>"
            "<div style='white-space:nowrap%s'>",
            variant == 2 ? ";letter-spacing:-1px" : "");
        for (int i = 0; i < characters; i++) html[used++] = "AVxo"[i % 4];
        used += (size_t) snprintf(html + used, sizeof(html) - used,
                                  "</div></body>");
        CHECK(used < sizeof(html));
        PocDocument document = {0};
        Stylesheet stylesheet = {0};
        LayoutDocument layout = {0};
        CHECK(document_parse(&document, budget, html, used, 24)
              && stylesheet_build(&stylesheet, budget, &document, 480)
              && layout_build(&layout, budget, &document, &stylesheet,
                              &fonts, NULL, 480));
        TileCache cache;
        uint16_t *frame = budget_malloc(budget, 480u * 272u * sizeof(*frame));
        CHECK(frame != NULL && tile_cache_init(&cache, budget, &layout, 24)
              && tile_cache_set_frame(&cache, frame, 480u * 272u)
              && tile_cache_render_frame(&cache, 0, 480, 272, NULL));
        steps[variant] = cache.text_glyph_steps;
        tile_cache_destroy(&cache);
        budget_free(budget, frame);
        layout_destroy(&layout);
        stylesheet_destroy(&stylesheet);
        document_destroy(&document);
    }
    font_set_destroy(&fonts);
    /* Two tile columns of about 30 glyphs each, a few times over. */
    bool bounded = steps[0] == steps[1] && steps[1] <= 1000u
        && steps[2] >= 16000u;
    if (!bounded)
        fprintf(stderr, "long text run: glyph steps 4000 chars %llu, "
                "16000 chars %llu, negative spacing %llu\n",
                (unsigned long long) steps[0], (unsigned long long) steps[1],
                (unsigned long long) steps[2]);
    CHECK(bounded);
    return 0;
}

/* A fixed, sticky or shadow pass paints a moved copy of a text command,
   and its visual-order glyphs were found by scanning every bidi command
   for the copy's text, per copy and per frame. The pass now names the
   source command and the glyphs come from one binary search. Pixels are
   covered by the lab frame hashes. */
static int test_bidi_copies_find_their_source(Budget *budget)
{
    FontSet fonts;
    CHECK(font_set_load(&fonts, budget, TILEFINCH_TEST_SANS_FONT, NULL, NULL,
                        NULL, NULL, NULL, NULL, 2u * 1024u * 1024u));
    static char html[400 * 96 + 1024];
    size_t used = (size_t) snprintf(html, sizeof(html),
        "<!doctype html><style>body{margin:0}"
        "#h{position:fixed;top:0;left:0;width:480px;height:24px;"
        "direction:rtl;background:#fff;text-shadow:1px 1px 2px #f00}"
        "h3{position:sticky;top:24px;margin:0;direction:rtl;"
        "background:#eee}</style><body>"
        "<h3>\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d sticky</h3>");
    for (int i = 0; i < 400; i++)
        used += (size_t) snprintf(html + used, sizeof(html) - used,
            "<p dir=rtl>\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d %d "
            "\xd7\xa2\xd7\x95\xd7\x9c\xd7\x9d</p>", i);
    /* A fixed bar written last, as cookie bars are: its source is the
       last bidi command. */
    used += (size_t) snprintf(html + used, sizeof(html) - used,
        "<div id=h>\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d head</div>");
    CHECK(used < sizeof(html));
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, html, used, 25)
          && stylesheet_build(&stylesheet, budget, &document, 480)
          && layout_build(&layout, budget, &document, &stylesheet,
                          &fonts, NULL, 480));
    TileCache cache;
    uint16_t *frame = budget_malloc(budget, 480u * 272u * sizeof(*frame));
    CHECK(frame != NULL && tile_cache_init(&cache, budget, &layout, 24)
          && tile_cache_set_frame(&cache, frame, 480u * 272u));
    for (int f = 0; f < 6; f++)
        CHECK(tile_cache_render_frame(&cache, f * 60, 480, 272, NULL));
    bool found = layout.bidi_command_count >= 400u
        && cache.bidi_copy_scans == 0;
    if (!found)
        fprintf(stderr, "bidi copies: %zu bidi commands, %llu scanned\n",
                layout.bidi_command_count,
                (unsigned long long) cache.bidi_copy_scans);
    CHECK(found);
    tile_cache_destroy(&cache);
    budget_free(budget, frame);
    layout_destroy(&layout);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    font_set_destroy(&fonts);
    return 0;
}

/* Transparent stroke interiors must not consume per-pixel coverage work. */
static int test_stroke_interior_work(void)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    uint64_t fingerprint = UINT64_C(1469598103934665603);
    int radii[] = {0, 1, 9, 999,
        style_border_radius_pack(1, 11, 23, 5)};
    for (size_t radius = 0; radius < 5; radius++) {
        for (int pattern = 0; pattern < 3; pattern++) {
            for (int thick = 0; thick < 3; thick++) {
                DrawCommand command = {
                    .x = thick == 1 ? 9 : -1,
                    .y = thick == 1 ? 7 : -1,
                    .width = thick == 1 ? 77 : 130,
                    .height = thick == 1 ? 69 : 98,
                    .color = 0xb32165u, .opacity_scale = thick == 0 ? 26 : 256,
                    .type = DRAW_STROKE_RECT,
                    .scale = thick == 0 ? 1 : thick == 1 ? 4 : 60,
                    .radius = radii[radius],
                    .image_fit = pattern == 0 ? 0
                        : pattern == 1 ? LAYOUT_STROKE_DASHED : LAYOUT_STROKE_DOTTED
                };
                LayoutDocument layout = {
                    .budget = &budget, .commands = &command, .count = 1,
                    .width = 128, .scroll_width = 128, .height = 96,
                    .page_background = 0x294566u
                };
                TileCache cache;
                uint16_t frame[128u * 96u];
                CHECK(tile_cache_init(&cache, &budget, &layout, 2)
                    && tile_cache_set_frame(&cache, frame, 128u * 96u)
                    && tile_cache_render_frame(&cache, 0, 128, 96, NULL));
                for (size_t i = 0; i < 128u * 96u; i++) {
                    fingerprint ^= frame[i];
                    fingerprint *= UINT64_C(1099511628211);
                }
                tile_cache_destroy(&cache);
            }
        }
    }
    /* Oracle captured from the original per-pixel implementation, covering
       clipped boxes, per-corner radii, dashes, dots and a filled thick border;
       recaptured when solid colors began rounding to the nearest code and
       when dashes and dots took other browsers' lengths, gaps and shape. */
    if (fingerprint != UINT64_C(6307438862710192931))
        fprintf(stderr, "stroke fingerprint %llu\n",
                (unsigned long long) fingerprint);
    CHECK(fingerprint == UINT64_C(6307438862710192931));
    DrawCommand command = {
        .x = -1, .y = -1, .width = 482, .height = 274,
        .color = 0xb32165u, .opacity_scale = 26,
        .type = DRAW_STROKE_RECT, .scale = 1, .radius = 1
    };
    LayoutDocument layout = {
        .budget = &budget, .commands = &command, .count = 1,
        .width = 480, .scroll_width = 480, .height = 272,
        .page_background = 0x294566u
    };
    TileCache cache;
    uint16_t *frame = budget_malloc(&budget, 480u * 272u * sizeof(*frame));
    CHECK(frame != NULL && tile_cache_init(&cache, &budget, &layout, 12)
        && tile_cache_set_frame(&cache, frame, 480u * 272u)
        && tile_cache_render_frame(&cache, 0, 480, 272, NULL));
    CHECK(cache.stroke_pixel_tests < 10000);
    tile_cache_destroy(&cache);
    budget_free(&budget, frame);
    CHECK(budget.current == 0);
    return 0;
}

static int test_stroke_rounded_clip(Budget *budget)
{
    static const char html[] =
        "<!doctype html><style>body{margin:0;background:#294566}"
        "#clip{width:100px;height:80px;overflow:hidden;border-radius:20px;"
        "margin:12px 8px}#box{position:relative;left:-9px;top:-7px;"
        "width:130px;height:90px;border:4px dashed rgba(179,33,101,.4);"
        "border-radius:30px}</style><body><div id=clip><div id=box>"
        "</div></div>";
    PocDocument document = {0};
    Stylesheet stylesheet = {0};
    LayoutDocument layout = {0};
    CHECK(document_parse(&document, budget, html, sizeof(html) - 1, 17)
          && stylesheet_build(&stylesheet, budget, &document, 480)
          && layout_build(&layout, budget, &document, &stylesheet,
                          NULL, NULL, 480)
          && layout.overflow_order_count == 1);
    TileCache cache;
    uint16_t *frame = budget_malloc(budget, 480u * 272u * sizeof(*frame));
    CHECK(frame != NULL && tile_cache_init(&cache, budget, &layout, 24)
          && tile_cache_set_frame(&cache, frame, 480u * 272u)
          && tile_cache_render_frame(&cache, 0, 480, 272, NULL));
    uint64_t fingerprint = UINT64_C(1469598103934665603);
    for (size_t i = 0; i < 480u * 272u; i++) {
        fingerprint ^= frame[i];
        fingerprint *= UINT64_C(1099511628211);
    }
    /* Original renderer oracle: a translucent dashed rounded border clipped
       by a different rounded ancestor must preserve both AA boundaries. */
    CHECK(fingerprint == UINT64_C(12001725545551004547));
    tile_cache_destroy(&cache);
    budget_free(budget, frame);
    layout_destroy(&layout);
    stylesheet_destroy(&stylesheet);
    document_destroy(&document);
    return 0;
}

/* Placeholder composition: a scrolled frame is composed from resident
   tiles with a checkerboard for the rest, without rasterizing or disturbing
   the pending bounded frame job that will fill them in. */
static int test_tile_placeholder_frame(void)
{
    Budget budget;
    budget_init(&budget, 16 * MIB);
    DrawCommand command = {
        .x = 0, .y = 0, .width = 480, .height = 4000, .color = 0x204080u,
        .opacity_scale = 256, .type = DRAW_FILL_RECT
    };
    LayoutDocument layout = {
        .budget = &budget, .commands = &command, .count = 1,
        .width = 480, .scroll_width = 480, .height = 4000,
        .page_background = 0xffffff
    };
    TileCache cache;
    uint16_t *frame = budget_malloc(&budget, 480u * 272u * sizeof(*frame));
    CHECK(frame != NULL && tile_cache_init(&cache, &budget, &layout, 24)
          && tile_cache_set_frame(&cache, frame, 480u * 272u)
          && tile_cache_render_frame(&cache, 0, 480, 272, NULL));
    uint16_t content = frame[0];
    /* Scroll far enough that no tile is resident, start the bounded job,
       then compose the placeholder frame. */
    CHECK(tile_cache_prepare_frame_bounded(&cache, 2000, 480, 272, 1, 1)
              == RENDER_FRAME_WORK_PENDING);
    size_t rasterized = cache.rasterized;
    cache.placeholder_missing = true;
    CHECK(tile_cache_render_frame(&cache, 2000, 480, 272, NULL));
    cache.placeholder_missing = false;
    /* One tile was rasterized by the job slice; the rest are checkered. */
    CHECK(cache.rasterized == rasterized && cache.placeholder_tiles != 0
          && cache.placeholder_tiles < 12 && cache.frame_work.pending);
    bool checkered = false;
    for (size_t at = 0; at < 480u * 272u && !checkered; at++)
        checkered = frame[at] == 0xef7du;
    CHECK(checkered);
    /* The job finishes and the complete frame has no checkerboard. */
    for (int slices = 0; slices < 64 && tile_cache_frame_work_pending(&cache);
         slices++) {
        (void) tile_cache_prepare_frame_bounded(&cache, 2000, 480, 272,
                                                1000000u, 4u);
    }
    CHECK(tile_cache_render_frame(&cache, 2000, 480, 272, NULL)
          && cache.placeholder_tiles == 0 && frame[0] == content
          && frame[480u * 271u + 479u] == content);
    tile_cache_destroy(&cache);
    budget_free(&budget, frame);
    CHECK(budget.current == 0);
    return 0;
}

static int test_tiny_budget_rejection(void)
{
    Budget tiny;
    puts("test: tiny-budget rejection");
    /* Below what the document needs; a small page's parse fits in 1 MiB
       since the parser's token pools start small. */
    budget_init(&tiny, 256u * 1024u);
    budget_install_lexbor(&tiny);
    PocDocument rejected;
    CHECK(!document_parse(&rejected, &tiny, page, strlen(page), 17));
    document_destroy(&rejected);
    CHECK(tiny.failure_count > 0 && tiny.current == 0);
    return 0;
}

#include "suites/web_runtime_hidden_mutations.inc"
#include "suites/web_runtime_frame_media.inc"
#include "suites/web_runtime_relayout_reuse.inc"
#include "suites/web_runtime_geometry_journal.inc"
#include "suites/web_runtime_bounded_focus.inc"
#include "suites/opfs_sync.inc"
#include "suites/image_rebuild_pressure.inc"
#include "suites/web_runtime_render.inc"
#include "suites/web_runtime_navigation.inc"
#include "suites/web_runtime_forms.inc"
#include "suites/web_runtime_scroller_focus.inc"

typedef int (*TilefinchTestSuiteFunction)(void);

typedef struct {
    const char *name;
    const char *description;
    TilefinchTestSuiteFunction run;
} TilefinchTestSuite;

static const TilefinchTestSuite tilefinch_test_suites[] = {
    {
        "image-rebuild-pressure",
        "bounded cascade and image recovery with retained focus and scroll",
        test_image_rebuild_pressure
    },
    {
        "opfs-sync",
        "bounded worker synchronous file I/O and realm adaptation",
        test_opfs_sync_access
    },
    {
        "foundation",
        "allocator, parser, fetch, platform, navigation, and basic rendering",
        test_foundation
    },
    {
        "web-runtime",
        "images, DOM, JavaScript, controls, events, frames, and resources",
        test_web_runtime
    },
    {
        "scroller-focus",
        "focus geometry, reveal and hit testing inside scroll containers",
        test_scroller_focus
    }
};

static void tilefinch_test_usage(const char *program)
{
    fprintf(stderr,
            "usage: %s [--list] [--filter SUITE]\n"
            "       %s [SUITE]\n",
            program, program);
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);

    if (argc == 2
        && strcmp(argv[1], "--stylesheet-overflow-preload-only") == 0) {
        Budget budget;
        budget_init(&budget, 32u * 1024u * 1024u);
        if (!budget_install_lexbor(&budget)) return 1;
        bool ok = test_stylesheet_failure_past_full_ledger_is_suppressed(
            &budget);
        return !ok || !budget_uninstall_lexbor(&budget);
    }

    const char *filter = NULL;
    bool list = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--list") == 0) {
            list = true;
        } else if (strcmp(argv[i], "--filter") == 0) {
            if (++i >= argc || filter != NULL) {
                tilefinch_test_usage(argv[0]);
                return 2;
            }
            filter = argv[i];
        } else if (argv[i][0] != '-' && filter == NULL) {
            filter = argv[i];
        } else {
            tilefinch_test_usage(argv[0]);
            return 2;
        }
    }

    if (list) {
        puts("core\tfoundation and web-runtime aggregate");
        for (size_t i = 0;
             i < sizeof(tilefinch_test_suites) / sizeof(tilefinch_test_suites[0]);
             i++) {
            printf("%s\t%s\n", tilefinch_test_suites[i].name,
                   tilefinch_test_suites[i].description);
        }
        return 0;
    }

    size_t selected = 0;
    for (size_t i = 0;
         i < sizeof(tilefinch_test_suites) / sizeof(tilefinch_test_suites[0]);
         i++) {
        const TilefinchTestSuite *suite = &tilefinch_test_suites[i];
        bool core_alias = filter != NULL && strcmp(filter, "core") == 0;
        if (filter != NULL && strcmp(filter, suite->name) != 0
            && !core_alias) {
            continue;
        }
        selected++;
        printf("suite: %s\n", suite->name);
        int result = suite->run();
        if (result != 0) return result;
    }
    if (selected == 0) {
        fprintf(stderr, "unknown test suite: %s\n", filter);
        tilefinch_test_usage(argv[0]);
        return 2;
    }

    puts("tilefinch-tests: all checks passed");
    return 0;
}

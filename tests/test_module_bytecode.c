/* Page ES-module compilation: source retention and the in-memory module
   bytecode cache. Each test drives the real ScriptRuntime module pipeline
   (root evaluation, the QuickJS loader callback, import resolution) with a
   small in-test module map in place of the network loader. */
#include "tilefinch/document.h"
#include "tilefinch/js_runtime.h"
#include "tilefinch/session.h"
#include "tilefinch/session_persistence.h"
#include "tilefinch/sha256.h"
#include "tilefinch/viewport.h"
#include "../src/js_runtime_internal.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <utime.h>

#include <lexbor/dom/interfaces/node.h>
#include <quickjs.h>

#include "script_test_support.h"

#define MIB (1024u * 1024u)

#define CHECK(condition) do {                                                \
    if (!(condition)) {                                                      \
        fprintf(stderr, "check failed at %s:%d: %s\n",                     \
                __FILE__, __LINE__, #condition);                             \
        return 1;                                                            \
    }                                                                        \
} while (0)

#define MODULE_MAP_LIMIT 8u

/* request URL -> (response URL, source). Sources are owned by the test. */
typedef struct {
    const char *request_url[MODULE_MAP_LIMIT];
    const char *response_url[MODULE_MAP_LIMIT];
    char *source[MODULE_MAP_LIMIT];
    bool available[MODULE_MAP_LIMIT];
    /* The response carried Cache-Control: no-store. */
    bool no_store[MODULE_MAP_LIMIT];
    size_t loads[MODULE_MAP_LIMIT];
    /* Simulated source-load latency (the synchronous loader's own time). */
    unsigned delay_ms[MODULE_MAP_LIMIT];
    size_t count;
    char referrer[MODULE_MAP_LIMIT][128];
} ModuleMap;

static char *copy_text(const char *text, size_t length)
{
    char *copy = malloc(length + 1u);
    if (copy != NULL) {
        memcpy(copy, text, length);
        copy[length] = '\0';
    }
    return copy;
}

/* A module whose text is `body` followed by a comment that pads it to at
   least `minimum` bytes, so it lands on a chosen side of a size policy
   without moving the body's line numbers. */
static char *padded_source(const char *body, size_t minimum)
{
    size_t body_length = strlen(body);
    size_t length = body_length + 6u < minimum ? minimum : body_length + 6u;
    char *source = malloc(length + 1u);
    if (source == NULL) return NULL;
    memcpy(source, body, body_length);
    source[body_length] = '\n';
    source[body_length + 1u] = '/';
    source[body_length + 2u] = '*';
    memset(source + body_length + 3u, 'x', length - body_length - 5u);
    source[length - 2u] = '*';
    source[length - 1u] = '/';
    source[length] = '\0';
    return source;
}

static bool module_map_add(ModuleMap *map, const char *request_url,
                           const char *response_url, char *source)
{
    if (map->count >= MODULE_MAP_LIMIT || source == NULL) {
        free(source);
        return false;
    }
    map->request_url[map->count] = request_url;
    map->response_url[map->count] = response_url;
    map->source[map->count] = source;
    map->available[map->count] = true;
    map->count++;
    return true;
}

static void module_map_free(ModuleMap *map)
{
    for (size_t i = 0; i < map->count; i++) free(map->source[i]);
    memset(map, 0, sizeof(*map));
}

static bool module_map_load(void *opaque,
                            const ScriptModuleLoadRequest *request,
                            ScriptModuleLoadResult *result)
{
    ModuleMap *map = opaque;
    for (size_t i = 0; i < map->count; i++) {
        if (strcmp(request->request_url, map->request_url[i]) != 0) continue;
        if (!map->available[i]) return false;
        map->loads[i]++;
        if (map->delay_ms[i] != 0) {
            struct timespec wait = {
                .tv_sec = map->delay_ms[i] / 1000u,
                .tv_nsec = (long) (map->delay_ms[i] % 1000u) * 1000000L
            };
            while (nanosleep(&wait, &wait) != 0) {
            }
        }
        snprintf(map->referrer[i], sizeof(map->referrer[i]), "%s",
                 request->referrer_url == NULL ? "" : request->referrer_url);
        size_t length = strlen(map->source[i]);
        result->source = copy_text(map->source[i], length);
        result->source_length = length;
        result->response_url = copy_text(
            map->response_url[i], strlen(map->response_url[i]));
        result->response_no_store = map->no_store[i];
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

static void module_map_release(void *opaque, ScriptModuleLoadResult *result)
{
    (void) opaque;
    free(result->source);
    free(result->response_url);
    memset(result, 0, sizeof(*result));
}

typedef ScriptPageFixture ModuleFixture;

static bool fixture_open(ModuleFixture *fixture)
{
    return script_page_fixture_open(
        fixture, "<script type=module src=/root.js></script>", 0);
}

static bool fixture_close(ModuleFixture *fixture)
{
    return script_page_fixture_close(fixture);
}

/* Evaluate `root_source` as the external module root https://mod.test/root.js
   in a fresh realm and settle its jobs. The realm is left in *out_runtime. */
static bool run_root(ModuleFixture *fixture, ModuleMap *map,
                     const char *root_source, ScriptRuntime **out_runtime,
                     ScriptResult *result)
{
    memset(result, 0, sizeof(*result));
    ScriptRuntime *runtime = script_runtime_create_configured(
        &fixture->document, &fixture->budget, 8u * MIB, 8000,
        "https://mod.test/", &fixture->options, result);
    *out_runtime = runtime;
    if (runtime == NULL) return false;
    script_runtime_set_module_loader(
        runtime, module_map_load, module_map_release, map);
    (void) script_runtime_evaluate_external_module_context(
        runtime, fixture->script, root_source, strlen(root_source),
        "https://mod.test/root.js", "https://mod.test/root.js", "",
        TILEFINCH_CREDENTIALS_SAME_ORIGIN, result);
    for (size_t turn = 0; turn < 8; turn++) {
        if (!script_runtime_advance(runtime, 0, 32, result)) return false;
    }
    while (script_runtime_store_pending_bytecode(runtime, result)) {}
    return true;
}

static int test_module_allocation_refusal_recovery(void)
{
    static const char root[] =
        "import {value} from './dep.js';globalThis.pocSummary='MODULE:'+value";
    size_t attempts = 0;
    for (size_t point = 0;; point++) {
        ModuleFixture fixture;
        CHECK(fixture_open(&fixture));
        ModuleMap map = {0};
        CHECK(module_map_add(&map, "https://mod.test/dep.js",
            "https://mod.test/dep.js", copy_text("export const value=7", 20)));
        ScriptResult result = {0};
        ScriptRuntime *runtime = script_runtime_create_configured(
            &fixture.document, &fixture.budget, 8u * MIB, 8000,
            "https://mod.test/", &fixture.options, &result);
        CHECK(runtime != NULL);
        script_runtime_set_module_loader(
            runtime, module_map_load, module_map_release, &map);
        budget_inject_failure_after(&fixture.budget,
                                    point == 0 ? SIZE_MAX : point - 1u);
        (void) script_runtime_evaluate_external_module_context(
            runtime, fixture.script, root, sizeof(root) - 1u,
            "https://mod.test/root.js", "https://mod.test/root.js", "",
            TILEFINCH_CREDENTIALS_SAME_ORIGIN, &result);
        for (size_t turn = 0; turn < 8; turn++) {
            if (!script_runtime_advance(runtime, 0, 32, &result)) break;
        }
        if (point == 0) {
            CHECK(strcmp(result.summary, "MODULE:7") == 0);
            attempts = SIZE_MAX - fixture.budget.failure_injection_countdown;
            CHECK(attempts > 0 && attempts < 512);
        } else {
            CHECK(fixture.budget.injected_failure_count != 0);
        }
        budget_clear_failure_injection(&fixture.budget);
        script_runtime_destroy(runtime);
        if (point != 0) {
            ScriptRuntime *retry = NULL;
            CHECK(run_root(&fixture, &map, root, &retry, &result)
                  && retry != NULL
                  && strcmp(result.summary, "MODULE:7") == 0);
            script_runtime_destroy(retry);
        }
        module_map_free(&map);
        CHECK(fixture_close(&fixture));
        if (point == attempts) break;
    }
    return 0;
}

static int test_import_map_resolution(void)
{
    static const struct {
        const char *html;
        const char *specifier;
        const char *expected_url;
    } cases[] = {
        {"<script type=IMPORTMAP>{\"imports\":{\"alias\":\"./a.js\"}}</script>", "alias", "https://mod.test/a.js"},
        {"<script type=importmap>{\"imports\":{\"pkg/\":\"./lib/\"}}</script>", "pkg/a.js", "https://mod.test/lib/a.js"},
        {"<script type=importmap>{\"imports\":{\"alias\":\"./a.js\"},\"scopes\":{\"./\":{\"alias\":\"./b.js\"}}}</script>", "alias", "https://mod.test/b.js"},
        {"<script type=importmap>{\"imports\":{\"__proto__\":\"./a.js\"}}</script>", "__proto__", "https://mod.test/a.js"},
        {"<script type=importmap>{\"imports\":{\"alias\":null}}</script>", "alias", NULL},
        {"<script type=importmap>{\"imports\":{\"pkg/\":\"./lib/a.js\"}}</script>", "pkg/a.js", NULL},
        {"<script type=importmap>{\"imports\":{\"pkg/\":\"./lib/\"}}</script>", "pkg/../escape.js", NULL},
        {"<script type=importmap>{\"imports\":{\"alias\\u0000bad\":\"./a.js\"}}</script>", "alias", NULL},
        {"<script type=importmap src=ignored>{\"imports\":{\"alias\":\"./a.js\"}}</script>", "alias", NULL},
        {"<script type=importmap>{bad json</script>", "alias", NULL},
        {"<meta http-equiv=Content-Security-Policy content=\"script-src 'none'\"><script type=importmap>{\"imports\":{\"alias\":\"./a.js\"}}</script>", "alias", NULL},
        {"<svg><script type=importmap>{\"imports\":{\"alias\":\"./a.js\"}}</script></svg>", "alias", NULL},
        {"<script type=importmap>{\"scopes\":{\"./\\u0000bad\":{\"alias\":\"./a.js\"}}}</script>", "alias", NULL},
        {"<script type=importmap>{\"imports\":{\"alias\":\"./a.js\"}}</script><script type=importmap>{\"imports\":{\"alias\":\"./b.js\"}}</script>", "alias", "https://mod.test/a.js"},
    };
    for (size_t i = 0; i < sizeof(cases)/sizeof(cases[0]); i++) {
        ModuleFixture fixture;
        CHECK(script_page_fixture_open(&fixture, cases[i].html, 0));
        if (strstr(cases[i].html, "http-equiv=Content-Security-Policy") != NULL) {
            static const char policy[] = "content-security-policy: script-src 'none'\n";
            CHECK(tilefinch_csp_parse_response_headers(
                &fixture.document.content_security_policy, "https://mod.test/",
                policy, sizeof(policy) - 1, false));
        }
        ModuleMap map = {0};
        CHECK(module_map_add(&map, cases[i].expected_url == NULL
              ? "https://mod.test/a.js" : cases[i].expected_url,
              "https://mod.test/delivered.js", copy_text("export const value=7", 20)));
        char source[160];
        snprintf(source, sizeof(source), "import {value} from '%s';globalThis.pocSummary='MAP:'+value", cases[i].specifier);
        ScriptResult result;
        ScriptRuntime *runtime = NULL;
        CHECK(run_root(&fixture, &map, source, &runtime, &result));
        CHECK(runtime != NULL);
        if (cases[i].expected_url != NULL) {
            CHECK(strcmp(result.summary, "MAP:7") == 0 && map.loads[0] == 1);
            CHECK(strcmp(map.referrer[0], "https://mod.test/root.js") == 0);
            if (i == 0) {
                JSContext *child = JS_NewContext(JS_GetRuntime(runtime->context));
                CHECK(child != NULL);
                static const char child_source[] = "import 'alias';";
                JSValue evaluated = JS_Eval(child, child_source,
                    sizeof(child_source) - 1, "https://other.test/frame.js",
                    JS_EVAL_TYPE_MODULE);
                CHECK(JS_IsException(evaluated) && map.loads[0] == 1);
                JSValue exception = JS_GetException(child);
                const char *detail = JS_ToCString(child, exception);
                CHECK(detail != NULL && strstr(detail, "TypeError") != NULL);
                JS_FreeCString(child, detail);
                JS_FreeValue(child, exception);
                JS_FreeContext(child);
            }
        } else {
            CHECK(map.loads[0] == 0);
            CHECK(strstr(result.error, "TypeError") != NULL);
        }
        script_runtime_destroy(runtime);
        module_map_free(&map);
        CHECK(fixture_close(&fixture));
    }
    return 0;
}

/* Import attributes: `type: "json"` reads a data: URL as JSON, and anything
   else fails rather than run the file as a script. The JSON counts against
   the page's script limit like any source. */
static int test_import_attributes(void)
{
    static const struct { const char *url, *with, *want; } cases[] = {
        {"data:application/json,{\"a\":5}", "type:'json'", "{\"a\":5}"},
        {"data:application/json,\"'+'a'.repeat(900)+'\"", "type:'json'",
         "RangeError"},
        {"data:text/javascript,export default 7", "", "7"},
        {"data:text/javascript,export default 7", "type:'json'", "TypeError"},
        {"data:text/javascript,export default 7", "type:'css'", "TypeError"},
        {"data:text/javascript,export default 7", "other:'json'", "TypeError"},
        {"https://mod.test/a.js", "type:'json'", "TypeError"},
        {"https://mod.test/a.js", "type:'css'", "TypeError"},
        {"https://mod.test/a.js", "", "7"},
    };
    size_t failures = 0;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        ModuleFixture fixture;
        CHECK(script_page_fixture_open(&fixture, "<script></script>", 0));
        fixture.options.maximum_scripts = 8;
        fixture.options.maximum_script_bytes = 1536;
        fixture.options.maximum_script_file_bytes = 1024;
        ModuleMap map = {0};
        CHECK(module_map_add(&map, "https://mod.test/a.js",
                  "https://mod.test/a.js", copy_text("export default 7", 16)));
        char root[512];
        snprintf(root, sizeof(root), "import('data:application/json,\"'"
                 "+'b'.repeat(700)+'\"',{with:{type:'json'}}).then(()=>"
                 "import('%s',{with:{%s}})).then("
                 "m=>{globalThis.pocSummary=JSON.stringify(m.default)},"
                 "e=>{globalThis.pocSummary=e.name})", cases[i].url,
                 cases[i].with);
        ScriptResult result;
        ScriptRuntime *runtime = NULL;
        CHECK(run_root(&fixture, &map, root, &runtime, &result));
        CHECK(runtime != NULL);
        if (strcmp(result.summary, cases[i].want) != 0) {
            fprintf(stderr, "import attributes %zu: %s, want %s\n", i,
                    result.summary, cases[i].want);
            failures++;
        }
        script_runtime_destroy(runtime);
        module_map_free(&map);
        CHECK(fixture_close(&fixture));
    }
    CHECK(failures == 0);
    return 0;
}

/* An import map key may be an absolute URL of a scheme the fetcher does not
   know (chatgpt.com starts its client with import("web-mobile:entry")). It
   maps like any other key, from a static import and from import(); an
   unmapped specifier of that scheme still rejects with a TypeError and never
   reaches the module loader. */
static int test_import_map_custom_scheme_key(void)
{
    static const char html[] =
        "<script type=importmap>{\"imports\":{"
        "\"web-mobile:entry\":\"/a.js\",\"web-mobile:lib/\":\"./lib/\"}}"
        "</script>";
    static const char *const roots[] = {
        "import {value} from 'web-mobile:entry';"
        "globalThis.pocSummary='MAP:'+value",
        "Promise.all([import('web-mobile:entry'),import('web-mobile:lib/b.js')])"
        ".then(([a,b])=>import('web-mobile:missing').then("
        "()=>{globalThis.pocSummary='LEAK'},"
        "e=>{globalThis.pocSummary='MAP:'+(a.value+b.value)+':'+e.name}),"
        "e=>{globalThis.pocSummary='ERR:'+e.name+':'+e.message})",
        "import 'web-mobile:missing';globalThis.pocSummary='LEAK'",
    };
    static const char *const expected[] = {"MAP:7", "MAP:18:TypeError", ""};
    for (size_t i = 0; i < sizeof(roots) / sizeof(roots[0]); i++) {
        ModuleFixture fixture;
        CHECK(script_page_fixture_open(&fixture, html, 0));
        ModuleMap map = {0};
        CHECK(module_map_add(&map, "https://mod.test/a.js",
                  "https://mod.test/a.js", copy_text("export const value=7", 20))
              && module_map_add(&map, "https://mod.test/lib/b.js",
                  "https://mod.test/lib/b.js", copy_text("export const value=11", 21))
              && module_map_add(&map, "web-mobile:missing",
                  "https://mod.test/missing.js", copy_text("export default 1", 16)));
        ScriptResult result;
        ScriptRuntime *runtime = NULL;
        CHECK(run_root(&fixture, &map, roots[i], &runtime, &result));
        CHECK(runtime != NULL);
        if (strcmp(result.summary, expected[i]) != 0)
            fprintf(stderr, "custom-scheme import map %zu: summary=%s "
                    "loads=%zu/%zu/%zu error=%s\n", i, result.summary,
                    map.loads[0], map.loads[1], map.loads[2], result.error);
        CHECK(strcmp(result.summary, expected[i]) == 0);
        CHECK(map.loads[0] == (i < 2 ? 1u : 0u)
              && map.loads[1] == (i == 1 ? 1u : 0u) && map.loads[2] == 0);
        if (i == 0)
            CHECK(strcmp(map.referrer[0], "https://mod.test/root.js") == 0);
        if (i == 2) CHECK(strstr(result.error, "TypeError") != NULL);
        script_runtime_destroy(runtime);
        module_map_free(&map);
        CHECK(fixture_close(&fixture));
    }
    return 0;
}

/* Fragment-parsed import maps (innerHTML or insertAdjacentHTML) are "already
   started" in browsers and never register, so markup injection that cannot
   run script cannot redirect a later import() either (JR-29). Programmatic
   script-created import maps (document.createElement('script')) do register
   when connected before module resolution, including blob: URL targets. */
static int test_import_map_parser_inserted_only(void)
{
    static const char map_markup[] =
        "<script type=importmap>{\"imports\":{\"alias\":\"./a.js\"}}</script>";
    static const char *const injections[] = {
        "document.body.insertAdjacentHTML('beforeend',MAP);",
        "const d=document.createElement('div');document.body.appendChild(d);"
        "d.innerHTML=MAP;",
        "for(let i=0;i<300;i++)document.createElement('script');"
        "const d=document.createElement('div');document.body.appendChild(d);"
        "d.innerHTML=MAP;",
    };
    for (size_t i = 0; i < sizeof(injections) / sizeof(injections[0]); i++) {
        ModuleFixture fixture;
        CHECK(script_page_fixture_open(&fixture, "<script></script>", 0));
        ModuleMap map = {0};
        CHECK(module_map_add(&map, "https://mod.test/a.js",
              "https://mod.test/a.js", copy_text("export const value=7", 20)));
        char source[640];
        snprintf(source, sizeof(source),
            "const MAP=%s;%s"
            "import('alias').then(m=>{globalThis.pocSummary='MAP:'+m.value},"
            "e=>{globalThis.pocSummary='ERR:'+e.name});",
            "'<script type=importmap>{\"imports\":{\"alias\":\"./a.js\"}}"
            "<\\/script>'", injections[i]);
        ScriptResult result;
        ScriptRuntime *runtime = NULL;
        CHECK(run_root(&fixture, &map, source, &runtime, &result));
        if (strcmp(result.summary, "ERR:TypeError") != 0 || map.loads[0] != 0)
            fprintf(stderr, "import map injection %zu: summary=%s loads=%u "
                    "error=%s\n", i, result.summary, (unsigned) map.loads[0],
                    result.error);
        CHECK(strcmp(result.summary, "ERR:TypeError") == 0
              && map.loads[0] == 0);
        script_runtime_destroy(runtime);
        module_map_free(&map);
        CHECK(fixture_close(&fixture));
    }
    /* A script-created import map connected before module resolution registers
       and resolves both HTTP and blob: module targets, including array
       destructuring exports (`export const [a, b] = ...`). */
    {
        ModuleFixture fixture;
        CHECK(script_page_fixture_open(&fixture, "<script></script>", 0));
        ModuleMap map = {0};
        CHECK(module_map_add(&map, "https://mod.test/a.js",
              "https://mod.test/a.js",
              copy_text("export const [first, second] = [7, 11];", 39)));
        ScriptResult result;
        ScriptRuntime *runtime = NULL;
        CHECK(run_root(&fixture, &map,
            "const blobUrl = URL.createObjectURL("
            "  new Blob(['export default 24;'], {type:'text/javascript'}));"
            "const s = document.createElement('script');"
            "s.type = 'importmap';"
            "s.textContent = JSON.stringify({imports:{alias:'./a.js', shim:blobUrl}});"
            "document.head.appendChild(s);"
            "Promise.all([import('alias'), import('shim')]).then("
            "  ([a, b]) => { globalThis.pocSummary = 'OK:' + (a.first + a.second + b.default); },"
            "  (e) => { globalThis.pocSummary = 'ERR:' + e.name + ':' + e.message; });",
            &runtime, &result));
        if (strcmp(result.summary, "OK:42") != 0 || map.loads[0] != 1)
            fprintf(stderr, "programmatic import map: summary=%s loads=%u error=%s\n",
                    result.summary, (unsigned) map.loads[0], result.error);
        CHECK(strcmp(result.summary, "OK:42") == 0 && map.loads[0] == 1);
        script_runtime_destroy(runtime);
        module_map_free(&map);
        CHECK(fixture_close(&fixture));
    }
    /* The parser's own map still resolves a dynamic import. */
    ModuleFixture fixture;
    CHECK(script_page_fixture_open(&fixture, map_markup, 0));
    ModuleMap map = {0};
    CHECK(module_map_add(&map, "https://mod.test/a.js",
          "https://mod.test/a.js", copy_text("export const value=7", 20)));
    ScriptResult result;
    ScriptRuntime *runtime = NULL;
    CHECK(run_root(&fixture, &map,
        "import('alias').then(m=>{globalThis.pocSummary='MAP:'+m.value},"
        "e=>{globalThis.pocSummary='ERR:'+e.name});", &runtime, &result));
    CHECK(strcmp(result.summary, "MAP:7") == 0 && map.loads[0] == 1);
    script_runtime_destroy(runtime);
    module_map_free(&map);
    CHECK(fixture_close(&fixture));
    return 0;
}

static int test_import_map_cache_rebinding(void)
{
    ModuleFixture fixture;
    CHECK(script_page_fixture_open(&fixture,
        "<script type=importmap>{\"imports\":{\"alias\":\"./a.js\"}}</script>", 0));
    BrowserSession session;
    CHECK(browser_session_init(&session, &fixture.budget, 512u * 1024u));
    browser_session_module_bytecode_set_limit(&session, 512u * 1024u);
    fixture.options.session = &session;
    ModuleMap map = {0};
    CHECK(module_map_add(&map, "https://mod.test/a.js", "https://mod.test/a.js",
              padded_source("export const value=1;", 9u * 1024u))
          && module_map_add(&map, "https://mod.test/b.js", "https://mod.test/b.js",
              padded_source("export const value=2;", 9u * 1024u)));
    char *source = padded_source(
        "import {value} from 'alias';globalThis.pocSummary='MAP:'+value;", 9u * 1024u);
    CHECK(source != NULL);
    ScriptRuntime *runtime = NULL;
    ScriptResult result;
    CHECK(run_root(&fixture, &map, source, &runtime, &result));
    CHECK(strcmp(result.summary, "MAP:1") == 0
          && result.module_bytecode_cache_stores == 2);
    CHECK(script_runtime_evaluate_diagnostic(runtime,
        "document.querySelector('script').textContent="
        "'{\"imports\":{\"alias\":\"./b.js\"}}'", "<map-rebind>", &result));
    script_runtime_destroy(runtime);
    CHECK(run_root(&fixture, &map, source, &runtime, &result));
    CHECK(strcmp(result.summary, "MAP:2") == 0
          && result.module_bytecode_cache_hits == 1
          && map.loads[0] == 1 && map.loads[1] == 1);
    script_runtime_destroy(runtime);
    free(source);
    module_map_free(&map);
    browser_session_destroy(&session);
    CHECK(fixture_close(&fixture));
    return 0;
}

/* A module of 8 KiB or more keeps its text in the function-source store,
   not the heap: toString() of its functions returns the text, a smaller
   module's keeps it in the heap, and stacks keep file:line:col. */
static int test_large_module_source_is_in_store(void)
{
    ModuleFixture fixture;
    CHECK(fixture_open(&fixture));
    ModuleMap map = {0};
    /* thrower() is on line 2 of large.js; its padding follows it. */
    CHECK(module_map_add(&map, "https://mod.test/large.js",
              "https://mod.test/large.js",
              padded_source(
                  "export function big(){return 1}\n"
                  "export function thrower(){return new Error('probe').stack}\n"
                  "export class Box{get(){return (0,eval)("
                  "'(function evaluated(){return 4})').toString()+'|'+"
                  "Function('return 5').toString()}}",
                  24u * 1024u))
          && module_map_add(&map, "https://mod.test/small.js",
              "https://mod.test/small.js",
              copy_text("export function small(){return 2}", 34)));
    char *root = padded_source(
        "import {big,thrower,Box} from './large.js';"
        "import {small} from './small.js';"
        "function rootFn(){return 3}"
        "const stack=thrower();"
        "globalThis.pocSummary=JSON.stringify({big:big.toString(),"
        "small:small.toString(),root:rootFn.toString(),"
        "line:stack.includes('https://mod.test/large.js:2:'),"
        "dynamic:new Box().get()});",
        12u * 1024u);
    CHECK(root != NULL);
    ScriptRuntime *runtime = NULL;
    ScriptResult result;
    bool ran = run_root(&fixture, &map, root, &runtime, &result);
    static const char expected[] =
        "{\"big\":\"function big(){return 1}\","
        "\"small\":\"function small(){return 2}\","
        "\"root\":\"function rootFn(){return 3}\","
        "\"line\":true,"
        "\"dynamic\":\"function evaluated(){return 4}|"
        "function anonymous(\\n) {\\nreturn 5\\n}\"}";
    if (!ran || strcmp(result.summary, expected) != 0) {
        fprintf(stderr, "strip: ran=%d summary=%s error=%s\n", ran,
                result.summary, result.error);
    }
    CHECK(ran && strcmp(result.summary, expected) == 0);
    script_runtime_destroy(runtime);
    free(root);
    module_map_free(&map);
    CHECK(fixture_close(&fixture));
    return 0;
}

/* The point of the policy: a large module's text does not stay in the page
   heap. 64 KiB inside one function body was retained whole before. */
static int test_large_module_heap_excludes_source(void)
{
    ModuleFixture fixture;
    CHECK(fixture_open(&fixture));
    ModuleMap map = {0};
    size_t body = 64u * 1024u;
    char *source = malloc(body + 128u);
    CHECK(source != NULL);
    int prefix = snprintf(source, 64u, "export function held(){/*");
    memset(source + prefix, 'y', body);
    snprintf(source + prefix + body, 64u, "*/return 6}");
    CHECK(module_map_add(&map, "https://mod.test/held.js",
                         "https://mod.test/held.js", source));
    ScriptResult result;
    memset(&result, 0, sizeof(result));
    ScriptRuntime *runtime = script_runtime_create_configured(
        &fixture.document, &fixture.budget, 8u * MIB, 8000,
        "https://mod.test/", &fixture.options, &result);
    CHECK(runtime != NULL);
    script_runtime_set_module_loader(
        runtime, module_map_load, module_map_release, &map);
    (void) script_runtime_collect_and_trim(runtime);
    size_t before = script_runtime_heap_used(runtime);
    static const char root[] =
        "import {held} from './held.js';"
        "globalThis.pocSummary='HELD:'+held()";
    (void) script_runtime_evaluate_external_module_context(
        runtime, fixture.script, root, sizeof(root) - 1u,
        "https://mod.test/root.js", "https://mod.test/root.js", "",
        TILEFINCH_CREDENTIALS_SAME_ORIGIN, &result);
    (void) script_runtime_collect_and_trim(runtime);
    size_t after = script_runtime_heap_used(runtime);
    size_t growth = after > before ? after - before : 0;
    if (getenv("TILEFINCH_TEST_VERBOSE") != NULL
        || strcmp(result.summary, "HELD:6") != 0 || growth >= body / 2u) {
        fprintf(stderr, "held: summary=%s growth=%zu\n", result.summary,
                growth);
    }
    CHECK(strcmp(result.summary, "HELD:6") == 0 && growth < body / 2u);
    script_runtime_destroy(runtime);
    module_map_free(&map);
    CHECK(fixture_close(&fixture));
    return 0;
}

/* Page scripts compile functions lazily (only on their first call). In a
   large module a deferred function reads its body from the function-source
   store when it compiles; one whose text is mostly comment stays eager, so
   the heap still holds none of its text when it is never called. */
static int test_uncalled_commented_function_keeps_no_text(void)
{
    ModuleFixture fixture;
    CHECK(fixture_open(&fixture));
    ModuleMap map = {0};
    size_t body = 64u * 1024u;
    char *source = malloc(body + 128u);
    CHECK(source != NULL);
    int prefix = snprintf(source, 64u, "export function held(){/*");
    memset(source + prefix, 'y', body);
    snprintf(source + prefix + body, 64u, "*/return 6}");
    CHECK(module_map_add(&map, "https://mod.test/held.js",
                         "https://mod.test/held.js", source));
    ScriptResult result;
    memset(&result, 0, sizeof(result));
    ScriptRuntime *runtime = script_runtime_create_configured(
        &fixture.document, &fixture.budget, 8u * MIB, 8000,
        "https://mod.test/", &fixture.options, &result);
    CHECK(runtime != NULL);
    script_runtime_set_module_loader(
        runtime, module_map_load, module_map_release, &map);
    (void) script_runtime_collect_and_trim(runtime);
    size_t before = script_runtime_heap_used(runtime);
    static const char root[] =
        "import {held} from './held.js';"
        "globalThis.pocSummary='HELD:'+typeof held";
    (void) script_runtime_evaluate_external_module_context(
        runtime, fixture.script, root, sizeof(root) - 1u,
        "https://mod.test/root.js", "https://mod.test/root.js", "",
        TILEFINCH_CREDENTIALS_SAME_ORIGIN, &result);
    (void) script_runtime_collect_and_trim(runtime);
    size_t after = script_runtime_heap_used(runtime);
    size_t growth = after > before ? after - before : 0;
    if (strcmp(result.summary, "HELD:function") != 0 || growth >= body / 2u) {
        fprintf(stderr, "uncalled held: summary=%s growth=%zu\n",
                result.summary, growth);
    }
    CHECK(strcmp(result.summary, "HELD:function") == 0 && growth < body / 2u);
    script_runtime_destroy(runtime);
    module_map_free(&map);
    CHECK(fixture_close(&fixture));
    return 0;
}

static int test_page_functions_compile_on_first_call(void)
{
    static const char small_source[] =
        "export function small(c){return ['small',c,'text','kept','for',"
        "'toString','of','this','function'].join('-')}";
    ModuleFixture fixture;
    CHECK(fixture_open(&fixture));
    ModuleMap map = {0};
    /* thrower() is on line 3 of lazy.js; its text is in the store */
    CHECK(module_map_add(&map, "https://mod.test/lazy.js",
              "https://mod.test/lazy.js",
              padded_source(
                  "export function used(a){const parts=[a,'-used'];for(let i=0;i<3;i++)parts.push(i*a);return parts.join('')+['one','two','three','four'].map(w=>w.length).join('')}\n"
                  "export function unused(b){const t=[b,b*2,b*3].map(x=>x+1);return t.join(',')+['five','six','seven','eight'].map(w=>w.toUpperCase()).join('')}\n"
                  "export function thrower(){const e=new Error('probe');return e.stack.split('\\n')[1]+'|'+['padding','to','pass','the','threshold'].join('')}\n",
                  24u * 1024u))
          && module_map_add(&map, "https://mod.test/small.js",
              "https://mod.test/small.js",
              copy_text(small_source, sizeof(small_source) - 1u)));
    char *root = padded_source(
        "import {used,unused,thrower} from './lazy.js';"
        "import {small} from './small.js';"
        "const evaluated=(0,eval)('(function evaluated(){var x=1;'+'x+=1;'.repeat(40)+'return x})');"
        "globalThis.pocSummary=JSON.stringify({used:used(2),"
        "text:String(used),frame:thrower().split('|')[0].trim(),"
        "small:String(small),eval:evaluated(),kinds:typeof unused});",
        12u * 1024u);
    CHECK(root != NULL);
    ScriptRuntime *runtime = NULL;
    ScriptResult result;
    bool ran = run_root(&fixture, &map, root, &runtime, &result);
    static const char expected[] =
        "{\"used\":\"2-used0243354\","
        "\"text\":\"function used(a){const parts=[a,'-used'];for(let i=0;i<3;i++)parts.push(i*a);return parts.join('')+['one','two','three','four'].map(w=>w.length).join('')}\","
        "\"frame\":\"at thrower (https://mod.test/lazy.js:3:44)\","
        "\"small\":\"function small(c){return ['small',c,'text','kept','for','toString','of','this','function'].join('-')}\","
        "\"eval\":41,\"kinds\":\"function\"}";
    size_t deferred = 0, compiled = 0;
    script_runtime_lazy_function_counts(runtime, &deferred, &compiled);
    /* used, unused and thrower; small() is under the size threshold and the
       eval'd function is always eager */
    if (!ran || strcmp(result.summary, expected) != 0
        || deferred != 3 || compiled != 2) {
        fprintf(stderr, "lazy page: ran=%d summary=%s error=%s deferred=%zu "
                        "compiled=%zu\n", ran, result.summary, result.error,
                deferred, compiled);
    }
    CHECK(ran && strcmp(result.summary, expected) == 0);
    CHECK(deferred == 3 && compiled == 2);
    script_runtime_destroy(runtime);
    free(root);
    module_map_free(&map);
    CHECK(fixture_close(&fixture));
    return 0;
}

static size_t reclaim_module_bytecode(void *opaque, size_t needed)
{
    return browser_session_script_bytecode_reclaim(opaque, needed);
}

/* ---- module bytecode cache ---- */

/* A graph with every module above the strip threshold except `small.js`,
   a response URL that differs from the request URL (import.meta.url and
   relative imports must use the response), and a dynamic import. */
static bool cache_map_init(ModuleMap *map, const char *dep_value)
{
    char dep[512];
    snprintf(dep, sizeof(dep),
             "import {leaf} from './leaf.js';"
             "export const dep=%s;"
             "export const depMeta=import.meta.url;"
             "export function depLeaf(){return leaf()}", dep_value);
    return module_map_add(map, "https://mod.test/dep.js",
                          "https://cdn.test/final/dep.js",
                          padded_source(dep, 12u * 1024u))
        && module_map_add(map, "https://cdn.test/final/leaf.js",
                          "https://cdn.test/final/leaf.js",
                          padded_source("export function leaf(){"
                                        "return import.meta.url}",
                                        10u * 1024u))
        && module_map_add(map, "https://mod.test/small.js",
                          "https://mod.test/small.js",
                          copy_text("export const small=2;", 21))
        && module_map_add(map, "https://mod.test/lazy.js",
                          "https://mod.test/lazy.js",
                          padded_source("export const lazy='lazy';",
                                        9u * 1024u));
}

static const char cache_root[] =
    "import {dep,depMeta,depLeaf} from './dep.js';"
    "import {small} from './small.js';"
    "import('./lazy.js').then(m=>{globalThis.pocSummary=[dep,small,m.lazy,"
    "depMeta,depLeaf(),import.meta.url].join('|')},"
    "e=>{globalThis.pocSummary='LAZY-FAILED:'+e})";

static size_t cache_map_loads(const ModuleMap *map)
{
    size_t total = 0;
    for (size_t i = 0; i < map->count; i++) total += map->loads[i];
    return total;
}

static int test_second_load_restores_modules(void)
{
    ModuleFixture fixture;
    CHECK(fixture_open(&fixture));
    BrowserSession session;
    CHECK(browser_session_init(&session, &fixture.budget, 512u * 1024u));
    browser_session_module_bytecode_set_limit(&session, 1024u * 1024u);
    fixture.options.session = &session;
    size_t baseline = fixture.budget.current;
    ModuleMap map = {0};
    CHECK(cache_map_init(&map, "'one'"));
    static const char expected_one[] =
        "one|2|lazy|https://cdn.test/final/dep.js|"
        "https://cdn.test/final/leaf.js|https://mod.test/root.js";

    /* First load: every module compiles; all but the tiny ones below the
       admission floor are stored. */
    ScriptRuntime *runtime = NULL;
    ScriptResult first;
    CHECK(run_root(&fixture, &map, cache_root, &runtime, &first));
    if (strcmp(first.summary, expected_one) != 0) {
        fprintf(stderr, "first: %s error=%s\n", first.summary, first.error);
    }
    CHECK(strcmp(first.summary, expected_one) == 0
          && first.module_bytecode_cache_hits == 0
          && first.module_bytecode_cache_misses == 5
          && first.module_bytecode_cache_stores == 5
          && first.module_bytecode_cache_stored_bytes != 0
          && browser_session_module_bytecode_entries(&session) == 5
          && browser_session_module_bytecode_bytes(&session)
                 <= 1024u * 1024u);
    size_t first_compiles = first.host_compile_attempts;
    size_t first_loads = cache_map_loads(&map);
    script_runtime_destroy(runtime);

    /* Second load of the same bytes in a new realm: every module restores,
       nothing compiles, and the graph behaves identically. The loader still
       fetches each module (the cache sits after every fetch check). */
    ScriptResult second;
    CHECK(run_root(&fixture, &map, cache_root, &runtime, &second));
    if (strcmp(second.summary, expected_one) != 0) {
        fprintf(stderr, "second: %s error=%s\n", second.summary,
                second.error);
    }
    CHECK(strcmp(second.summary, expected_one) == 0
          && second.module_bytecode_cache_hits == 5
          && second.module_bytecode_cache_misses == 0
          && second.module_bytecode_cache_restore_failures == 0
          && second.module_bytecode_cache_bytes
                 == first.module_bytecode_cache_stored_bytes
          && second.module_compile_count == 0
          && second.host_compile_attempts + 5 == first_compiles
          && cache_map_loads(&map) == 2u * first_loads);
    script_runtime_destroy(runtime);

    /* Changed bytes at the same URL miss, compile, and replace the entry. */
    module_map_free(&map);
    CHECK(cache_map_init(&map, "'two'"));
    ScriptResult third;
    CHECK(run_root(&fixture, &map, cache_root, &runtime, &third));
    CHECK(strncmp(third.summary, "two|", 4) == 0
          && third.module_bytecode_cache_hits == 4
          && third.module_bytecode_cache_misses == 1
          && third.module_bytecode_cache_stores == 1
          && browser_session_module_bytecode_entries(&session) == 5);
    script_runtime_destroy(runtime);

    /* Another top-level site is another partition: nothing is shared. */
    ScriptRuntimeOptions other_site = fixture.options;
    other_site.top_level_url = "https://other.test/";
    ScriptRuntimeOptions saved = fixture.options;
    fixture.options = other_site;
    ScriptResult fourth;
    CHECK(run_root(&fixture, &map, cache_root, &runtime, &fourth));
    CHECK(strncmp(fourth.summary, "two|", 4) == 0
          && fourth.module_bytecode_cache_hits == 0
          && fourth.module_bytecode_cache_misses == 5);
    script_runtime_destroy(runtime);
    fixture.options = saved;

    browser_session_cache_clear(&session);
    CHECK(browser_session_module_bytecode_entries(&session) == 0
          && fixture.budget.current == baseline);
    browser_session_destroy(&session);
    module_map_free(&map);
    CHECK(fixture_close(&fixture));
    return 0;
}

/* A no-store module response runs but keeps no bytecode, like a classic
   script's: an import (the loader reports it) and a root (its caller does).
   The rest of the graph is stored and restored as usual. */
static int test_no_store_modules_are_not_kept(void)
{
    ModuleFixture fixture;
    CHECK(fixture_open(&fixture));
    BrowserSession session;
    CHECK(browser_session_init(&session, &fixture.budget, 512u * 1024u));
    browser_session_module_bytecode_set_limit(&session, 1024u * 1024u);
    fixture.options.session = &session;
    ModuleMap map = {0};
    CHECK(cache_map_init(&map, "'one'"));
    /* dep.js is the no-store import; the root and the other imports are
       ordinary responses. */
    map.no_store[0] = true;
    static const char expected_one[] =
        "one|2|lazy|https://cdn.test/final/dep.js|"
        "https://cdn.test/final/leaf.js|https://mod.test/root.js";
    for (int visit = 0; visit < 2; visit++) {
        ScriptRuntime *runtime = NULL;
        ScriptResult result;
        CHECK(run_root(&fixture, &map, cache_root, &runtime, &result));
        if (strcmp(result.summary, expected_one) != 0
            || result.module_bytecode_cache_no_store_skips != 1) {
            fprintf(stderr, "no-store visit %d: %s hits=%zu misses=%zu "
                    "stores=%zu no-store=%zu\n", visit, result.summary,
                    result.module_bytecode_cache_hits,
                    result.module_bytecode_cache_misses,
                    result.module_bytecode_cache_stores,
                    result.module_bytecode_cache_no_store_skips);
        }
        /* Both visits compile dep.js; the second restores the other four. */
        CHECK(strcmp(result.summary, expected_one) == 0
              && result.module_bytecode_cache_no_store_skips == 1
              && result.module_bytecode_cache_hits == (visit == 0 ? 0u : 4u)
              && result.module_bytecode_cache_stores
                     == (visit == 0 ? 4u : 0u)
              && browser_session_module_bytecode_entries(&session) == 4);
        script_runtime_destroy(runtime);
    }

    /* A no-store root: it runs, its two imports are kept, it is not. */
    browser_session_cache_clear(&session);
    map.no_store[0] = false;
    static const char root[] =
        "import {small} from './small.js';"
        "import {leaf} from 'https://cdn.test/final/leaf.js';"
        "globalThis.pocSummary='ROOT:'+small+':'+typeof leaf";
    char *padded = padded_source(root, 12u * 1024u);
    CHECK(padded != NULL);
    for (int visit = 0; visit < 2; visit++) {
        ScriptResult result;
        memset(&result, 0, sizeof(result));
        ScriptRuntime *runtime = script_runtime_create_configured(
            &fixture.document, &fixture.budget, 8u * MIB, 8000,
            "https://mod.test/", &fixture.options, &result);
        CHECK(runtime != NULL);
        script_runtime_set_module_loader(
            runtime, module_map_load, module_map_release, &map);
        (void) script_runtime_evaluate_external_module_response(
            runtime, fixture.script, padded, strlen(padded),
            "https://mod.test/nostore-root.js",
            "https://mod.test/nostore-root.js", "",
            TILEFINCH_CREDENTIALS_SAME_ORIGIN, true, &result);
        for (size_t turn = 0; turn < 8; turn++)
            CHECK(script_runtime_advance(runtime, 0, 32, &result));
        while (script_runtime_store_pending_bytecode(runtime, &result)) {}
        if (strcmp(result.summary, "ROOT:2:function") != 0
            || result.module_bytecode_cache_no_store_skips != 1)
            fprintf(stderr, "no-store root visit %d: %s error=%s hits=%zu "
                    "stores=%zu no-store=%zu entries=%zu\n", visit,
                    result.summary, result.error,
                    result.module_bytecode_cache_hits,
                    result.module_bytecode_cache_stores,
                    result.module_bytecode_cache_no_store_skips,
                    browser_session_module_bytecode_entries(&session));
        CHECK(strcmp(result.summary, "ROOT:2:function") == 0
              && result.module_bytecode_cache_no_store_skips == 1
              && result.module_bytecode_cache_hits == (visit == 0 ? 0u : 2u)
              && browser_session_module_bytecode_entries(&session) == 2);
        script_runtime_destroy(runtime);
    }
    free(padded);
    browser_session_destroy(&session);
    module_map_free(&map);
    CHECK(fixture_close(&fixture));
    return 0;
}

/* ---- the pending store queue ---- */

/* https://mod.test/gN.js: a module of about 1 KiB whose gN(a) is a + N. */
static bool generated_load(void *opaque,
                           const ScriptModuleLoadRequest *request,
                           ScriptModuleLoadResult *result)
{
    size_t *loads = opaque;
    unsigned n = 0;
    char tail[8] = {0};
    if (sscanf(request->request_url, "https://mod.test/g%u%7s", &n, tail) != 2
        || strcmp(tail, ".js") != 0) return false;
    char body[96];
    snprintf(body, sizeof(body), "export function g%u(a){return a+%u}", n, n);
    result->source = padded_source(body, 1024u);
    result->response_url = copy_text(request->request_url,
                                     strlen(request->request_url));
    if (result->source == NULL || result->response_url == NULL) {
        free(result->source);
        free(result->response_url);
        memset(result, 0, sizeof(*result));
        return false;
    }
    result->source_length = strlen(result->source);
    (*loads)++;
    return true;
}

/* What one visit to a root importing g0..g(count-1) did. */
typedef struct {
    bool ran;
    size_t compiled;
    /* Before any idle turn: what the load itself stored, skipped, queued. */
    size_t load_stores, load_skips, load_queued;
    /* After the idle turns. */
    size_t stores, restored;
} QueueVisit;

static bool queue_visit(ModuleFixture *fixture, size_t count,
                        QueueVisit *visit)
{
    memset(visit, 0, sizeof(*visit));
    size_t capacity = count * 48u + 64u;
    char *root = malloc(capacity);
    if (root == NULL) return false;
    size_t used = 0;
    unsigned long long sum = 0;
    for (size_t i = 0; i < count; i++) {
        used += (size_t) snprintf(root + used, capacity - used,
                                  "import {g%zu} from './g%zu.js';", i, i);
        sum += i;
    }
    used += (size_t) snprintf(root + used, capacity - used,
                              "globalThis.pocSummary=String(0");
    for (size_t i = 0; i < count; i++)
        used += (size_t) snprintf(root + used, capacity - used, "+g%zu(0)", i);
    snprintf(root + used, capacity - used, ")");
    char expected[32];
    snprintf(expected, sizeof(expected), "%llu", sum);
    ScriptResult result;
    memset(&result, 0, sizeof(result));
    size_t loads = 0;
    ScriptRuntime *runtime = script_runtime_create_configured(
        &fixture->document, &fixture->budget, 8u * MIB, 8000,
        "https://mod.test/", &fixture->options, &result);
    bool ok = runtime != NULL;
    if (ok) {
        script_runtime_set_module_loader(runtime, generated_load,
                                         module_map_release, &loads);
        (void) script_runtime_evaluate_external_module_context(
            runtime, fixture->script, root, strlen(root),
            "https://mod.test/root.js", "https://mod.test/root.js", "",
            TILEFINCH_CREDENTIALS_SAME_ORIGIN, &result);
        for (size_t turn = 0; ok && turn < 8; turn++)
            ok = script_runtime_advance(runtime, 0, 32, &result);
        visit->load_stores = result.module_bytecode_cache_stores;
        visit->load_skips = result.module_bytecode_cache_admission_skips;
        visit->load_queued = script_runtime_pending_bytecode_count(runtime);
        for (size_t turn = 0; turn < 1000u
             && script_runtime_store_pending_bytecode(runtime, &result);
             turn++) {}
        visit->ran = strcmp(result.summary, expected) == 0;
        if (!visit->ran)
            fprintf(stderr, "queue visit: %s error=%s\n", result.summary,
                    result.error);
        visit->compiled = result.module_compile_count;
        visit->stores = result.module_bytecode_cache_stores;
        visit->restored = result.module_bytecode_cache_hits;
        script_runtime_destroy(runtime);
    }
    free(root);
    return ok;
}

static void queue_report(const char *label, const QueueVisit *visit)
{
    fprintf(stderr, "%s: ran=%d compiled=%zu load-stores=%zu "
            "load-skips=%zu load-queued=%zu stores=%zu restored=%zu\n",
            label, (int) visit->ran, visit->compiled, visit->load_stores,
            visit->load_skips, visit->load_queued, visit->stores,
            visit->restored);
}

/* A graph of more modules than the store queue holds: each compile that
   finds the queue full stores the oldest queued module on the spot (a
   module serialized while its graph loads is smaller, so the table's bytes
   keep more of the graph), the idle turns store the rest the table has
   room for, and a revisit in the same session restores them. */
static int test_full_queue_stores_oldest_during_load(void)
{
    ModuleFixture fixture;
    CHECK(fixture_open(&fixture));
    BrowserSession session;
    CHECK(browser_session_init(&session, &fixture.budget, 512u * 1024u));
    browser_session_module_bytecode_set_limit(&session, 4u * MIB);
    fixture.options.session = &session;
    /* The root and its imports: more compiles than the queue holds. The
       imports compile inside the root's compile, so the root's store is
       the last one offered; module_compile_count counts the imports. The
       table's entry count (the queue's limit too) binds here, not its
       bytes. */
    const size_t imports = BROWSER_SCRIPT_BYTECODE_ENTRIES + 8u;
    const size_t compiles = imports + 1u;
    const size_t overflow = compiles - BROWSER_SCRIPT_BYTECODE_ENTRIES;
    QueueVisit first, again;
    CHECK(queue_visit(&fixture, imports, &first));
    if (!first.ran || first.load_stores != overflow || first.load_skips != 0
        || first.stores != BROWSER_SCRIPT_BYTECODE_ENTRIES)
        queue_report("first visit", &first);
    CHECK(first.ran && first.compiled == imports);
    CHECK(first.load_stores == overflow && first.load_skips == 0
          && first.load_queued == BROWSER_SCRIPT_BYTECODE_ENTRIES);
    CHECK(first.stores == BROWSER_SCRIPT_BYTECODE_ENTRIES
          && browser_session_module_bytecode_entries(&session)
                 == BROWSER_SCRIPT_BYTECODE_ENTRIES);
    CHECK(queue_visit(&fixture, imports, &again));
    if (!again.ran || again.restored != BROWSER_SCRIPT_BYTECODE_ENTRIES
        || again.compiled != imports - BROWSER_SCRIPT_BYTECODE_ENTRIES)
        queue_report("revisit", &again);
    CHECK(again.ran
          && again.restored == BROWSER_SCRIPT_BYTECODE_ENTRIES
          && again.compiled == imports - BROWSER_SCRIPT_BYTECODE_ENTRIES);
    browser_session_destroy(&session);
    CHECK(fixture_close(&fixture));
    return 0;
}

/* A graph the queue holds whole: the load stores nothing and skips
   nothing, the idle turns store every module and a revisit restores them
   all. */
static int test_graph_within_queue_restores_whole(void)
{
    ModuleFixture fixture;
    CHECK(fixture_open(&fixture));
    BrowserSession session;
    CHECK(browser_session_init(&session, &fixture.budget, 512u * 1024u));
    browser_session_module_bytecode_set_limit(&session, 4u * MIB);
    fixture.options.session = &session;
    const size_t imports = 40u;
    QueueVisit first, again;
    CHECK(queue_visit(&fixture, imports, &first));
    CHECK(queue_visit(&fixture, imports, &again));
    if (!first.ran || !again.ran || again.restored != imports + 1u) {
        queue_report("first visit", &first);
        queue_report("revisit", &again);
    }
    CHECK(first.ran && first.load_stores == 0 && first.load_skips == 0
          && first.stores == imports + 1u);
    CHECK(again.ran && again.restored == imports + 1u
          && again.compiled == 0);
    browser_session_destroy(&session);
    CHECK(fixture_close(&fixture));
    return 0;
}

/* A record that no longer restores is dropped and the source compiled: the
   page cannot tell. */
static int test_unrestorable_entry_falls_back_to_source(void)
{
    ModuleFixture fixture;
    CHECK(fixture_open(&fixture));
    BrowserSession session;
    CHECK(browser_session_init(&session, &fixture.budget, 512u * 1024u));
    browser_session_module_bytecode_set_limit(&session, 1024u * 1024u);
    fixture.options.session = &session;
    ModuleMap map = {0};
    CHECK(cache_map_init(&map, "'one'"));
    ScriptRuntime *runtime = NULL;
    ScriptResult result;
    CHECK(run_root(&fixture, &map, cache_root, &runtime, &result));
    script_runtime_destroy(runtime);
    CHECK(session.module_bytecode != NULL);
    size_t damaged = 0;
    for (size_t i = 0; i < BROWSER_SCRIPT_BYTECODE_ENTRIES; i++) {
        BrowserScriptBytecodeEntry *entry =
            &session.module_bytecode->entries[i];
        if (entry->bytecode == NULL
            || strcmp(entry->module_name, "https://mod.test/dep.js") != 0)
            continue;
        entry->bytecode->length = 3;
        damaged++;
    }
    CHECK(damaged == 1);
    CHECK(run_root(&fixture, &map, cache_root, &runtime, &result));
    if (strncmp(result.summary, "one|2|lazy|", 11) != 0) {
        fprintf(stderr, "fallback: %s error=%s\n", result.summary,
                result.error);
    }
    CHECK(strncmp(result.summary, "one|2|lazy|", 11) == 0
          && result.module_bytecode_cache_restore_failures == 1
          && result.module_bytecode_cache_hits == 4
          && result.module_bytecode_cache_misses == 1
          && result.module_bytecode_cache_stores == 1);
    script_runtime_destroy(runtime);
    CHECK(run_root(&fixture, &map, cache_root, &runtime, &result));
    CHECK(result.module_bytecode_cache_hits == 5
          && result.module_bytecode_cache_restore_failures == 0);
    script_runtime_destroy(runtime);
    browser_session_destroy(&session);
    module_map_free(&map);
    CHECK(fixture_close(&fixture));
    return 0;
}

/* When a restored module's import cannot load, the page sees what it sees
   after a compile whose import fails - and a later import retries it. */
static int test_restored_module_import_failure_matches_compile(void)
{
    ModuleFixture fixture;
    CHECK(fixture_open(&fixture));
    BrowserSession session;
    CHECK(browser_session_init(&session, &fixture.budget, 512u * 1024u));
    browser_session_module_bytecode_set_limit(&session, 1024u * 1024u);
    fixture.options.session = &session;
    ModuleMap map = {0};
    CHECK(cache_map_init(&map, "'one'"));
    ScriptRuntime *runtime = NULL;
    ScriptResult result;
    CHECK(run_root(&fixture, &map, cache_root, &runtime, &result));
    script_runtime_destroy(runtime);
    static const char retry[] =
        "globalThis.pocSummary='PENDING';"
        "import('https://mod.test/dep.js').then("
        "m=>{globalThis.pocSummary='RETRY:'+m.dep+'|'+m.depLeaf()},"
        "e=>{globalThis.pocSummary='RETRY-FAILED:'+e})";
    const char *outcomes[2][2] = {{0}};
    /* Restored graph first (root and dep come from the cache), then the
       same failure with nothing cached. */
    for (int restore = 1; restore >= 0; restore--) {
        if (!restore) browser_session_cache_clear(&session);
        map.available[1] = false;  /* leaf.js */
        CHECK(run_root(&fixture, &map, cache_root, &runtime, &result));
        ScriptModuleMapStatus root = script_runtime_module_map_status(
            runtime, "https://mod.test/root.js");
        outcomes[restore][0] = root == SCRIPT_MODULE_MAP_FAILED
            && result.external_scripts_failed == 1 ? "failed" : "other";
        size_t hits = result.module_bytecode_cache_hits;
        map.available[1] = true;
        CHECK(script_runtime_evaluate_diagnostic(runtime, retry, "<retry>",
                                                 &result));
        for (size_t turn = 0; turn < 8; turn++) {
            CHECK(script_runtime_advance(runtime, 0, 32, &result));
        }
        outcomes[restore][1] = strcmp(
            result.summary, "RETRY:one|https://cdn.test/final/leaf.js") == 0
            ? "retried" : result.summary;
        if (restore) CHECK(hits >= 2);
        else CHECK(hits == 0);
        script_runtime_destroy(runtime);
    }
    if (strcmp(outcomes[1][0], outcomes[0][0]) != 0
        || strcmp(outcomes[1][1], outcomes[0][1]) != 0
        || strcmp(outcomes[0][0], "failed") != 0
        || strcmp(outcomes[0][1], "retried") != 0) {
        fprintf(stderr, "compile: %s/%s restore: %s/%s\n", outcomes[0][0],
                outcomes[0][1], outcomes[1][0], outcomes[1][1]);
    }
    CHECK(strcmp(outcomes[1][0], outcomes[0][0]) == 0
          && strcmp(outcomes[1][1], outcomes[0][1]) == 0
          && strcmp(outcomes[0][0], "failed") == 0
          && strcmp(outcomes[0][1], "retried") == 0);
    browser_session_destroy(&session);
    module_map_free(&map);
    CHECK(fixture_close(&fixture));
    return 0;
}

/* Session-level bounds: ceiling, per-realm protection, compile-flag and
   source identity, captive portal, reclaim, and exact Budget return. */
static int test_session_module_bytecode_bounds(void)
{
    Budget budget;
    budget_init(&budget, 8u * MIB);
    BrowserSession session;
    CHECK(browser_session_init(&session, &budget, 256u * 1024u));
    size_t baseline = budget.current;
    static unsigned char bytecode[40u * 1024u];
    memset(bytecode, 0x5a, sizeof(bytecode));
    static const char source_a[] = "export const a=1;";
    static const char source_b[] = "export const b=2;";
    BrowserScriptBytecodeKey key_a = {
        .module_name = "https://s.test/a.js",
        .response_url = "https://s.test/a.js",
        .partition_key = "https://s.test",
        .source = (const unsigned char *) source_a,
        .source_length = sizeof(source_a) - 1u
    };
    /* Disabled until a limit is set. */
    CHECK(!browser_session_module_bytecode_put(
        &session, &key_a, 1, bytecode, sizeof(bytecode)));
    browser_session_module_bytecode_set_limit(&session, 100u * 1024u);
    uint32_t first = browser_session_module_bytecode_generation(&session);
    uint32_t second = browser_session_module_bytecode_generation(&session);
    CHECK(first != 0 && second != 0 && first != second);
    CHECK(browser_session_module_bytecode_put(
        &session, &key_a, first, bytecode, sizeof(bytecode)));
    /* Same record, different bytes or compile flags: miss. */
    BrowserScriptBytecodeKey changed = key_a;
    changed.source = (const unsigned char *) source_b;
    changed.digest_ready = false;
    BrowserScriptBytecodeKey flagged = key_a;
    flagged.compile_flags = 1;
    flagged.digest_ready = false;
    CHECK(browser_session_script_bytecode_acquire(
              &session, BROWSER_SCRIPT_BYTECODE_MODULE, &changed, first)
              == NULL
          && browser_session_script_bytecode_acquire(
              &session, BROWSER_SCRIPT_BYTECODE_MODULE, &flagged, first)
              == NULL);
    BrowserSharedBody *hit = browser_session_script_bytecode_acquire(
        &session, BROWSER_SCRIPT_BYTECODE_MODULE, &key_a, first);
    CHECK(hit != NULL && hit->length == sizeof(bytecode));
    browser_shared_body_release(hit);
    /* Two 40 KiB records fill a 100 KiB ceiling; a third from the same
       realm is refused rather than evicting one that realm used... */
    char names[3][64];
    BrowserScriptBytecodeKey keys[3];
    for (int i = 0; i < 3; i++) {
        snprintf(names[i], sizeof(names[i]), "https://s.test/m%d.js", i);
        keys[i] = key_a;
        keys[i].module_name = names[i];
        keys[i].response_url = names[i];
        keys[i].digest_ready = false;
    }
    CHECK(browser_session_module_bytecode_put(
        &session, &keys[0], first, bytecode, sizeof(bytecode)));
    CHECK(!browser_session_module_bytecode_may_fit(
              &session, &keys[1], sizeof(bytecode), first)
          && !browser_session_module_bytecode_put(
              &session, &keys[1], first, bytecode, sizeof(bytecode))
          && browser_session_module_bytecode_entries(&session) == 2);
    /* ...while a later realm may evict the least recently used. */
    CHECK(browser_session_module_bytecode_put(
              &session, &keys[1], second, bytecode, sizeof(bytecode))
          && browser_session_module_bytecode_entries(&session) == 2
          && browser_session_module_bytecode_bytes(&session)
                 <= 100u * 1024u);
    key_a.digest_ready = false;
    CHECK(browser_session_script_bytecode_acquire(
              &session, BROWSER_SCRIPT_BYTECODE_MODULE, &key_a, second)
          == NULL);
    /* Nothing is read or written during a captive sign-in. */
    CHECK(browser_session_captive_portal_begin(&session,
                                               "http://portal.test/"));
    keys[1].digest_ready = false;
    CHECK(browser_session_script_bytecode_acquire(
              &session, BROWSER_SCRIPT_BYTECODE_MODULE, &keys[1], second)
              == NULL
          && !browser_session_module_bytecode_put(
              &session, &keys[2], second + 1, bytecode, 64));
    browser_session_captive_portal_end(&session);
    /* The reclaim hook path releases everything it is asked for. */
    size_t held = browser_session_module_bytecode_bytes(&session);
    CHECK(browser_session_script_bytecode_reclaim(&session, SIZE_MAX) == held
          && browser_session_module_bytecode_entries(&session) == 0);
    browser_session_module_bytecode_set_limit(&session, 0);
    CHECK(session.module_bytecode == NULL && budget.current == baseline);
    browser_session_destroy(&session);
    CHECK(budget.current == 0);
    return 0;
}

/* The cache holds room the page is not using: an allocation that would be
   refused evicts it instead. */
static int test_budget_reclaims_module_bytecode_before_refusing(void)
{
    Budget budget;
    budget_init(&budget, 1u * MIB);
    BrowserSession session;
    CHECK(browser_session_init(&session, &budget, 64u * 1024u));
    browser_session_module_bytecode_set_limit(&session, 512u * 1024u);
    static unsigned char bytecode[384u * 1024u];
    static const char source[] = "export const held=1;";
    BrowserScriptBytecodeKey key = {
        .module_name = "https://s.test/held.js",
        .response_url = "https://s.test/held.js",
        .partition_key = "https://s.test",
        .source = (const unsigned char *) source,
        .source_length = sizeof(source) - 1u
    };
    uint32_t generation = browser_session_module_bytecode_generation(
        &session);
    CHECK(browser_session_module_bytecode_put(
        &session, &key, generation, bytecode, sizeof(bytecode)));
    size_t room = budget_remaining(&budget);
    size_t request = room + 128u * 1024u;
    CHECK(budget_malloc(&budget, request) == NULL);
    budget_set_reclaim_hook(&budget, reclaim_module_bytecode,
                            &session);
    void *allocation = budget_malloc(&budget, request);
    CHECK(allocation != NULL
          && browser_session_module_bytecode_entries(&session) == 0
          && budget.reclaim_calls == 1);
    budget_free(&budget, allocation);
    budget_set_reclaim_hook(&budget, NULL, NULL);
    browser_session_destroy(&session);
    CHECK(budget.current == 0);
    return 0;
}

/* import() from a classic script names a module no module script has
   requested yet. Its referrer is the classic script's base URL (here the
   document). chatgpt.com's inline bootstrap does exactly this; the rejection
   made its startup watchdog reload every first visit. */
static int test_classic_script_dynamic_import(void)
{
    ModuleFixture fixture;
    CHECK(fixture_open(&fixture));
    ModuleMap map = {0};
    CHECK(module_map_add(&map, "https://mod.test/fresh.js",
              "https://mod.test/fresh.js",
              copy_text("export {w} from './inner.js';export const v=7;", 46))
          && module_map_add(&map, "https://mod.test/inner.js",
              "https://mod.test/inner.js",
              copy_text("export const w=8;", 17)));
    ScriptResult result;
    memset(&result, 0, sizeof(result));
    ScriptRuntime *runtime = script_runtime_create_configured(
        &fixture.document, &fixture.budget, 8u * MIB, 8000,
        "https://mod.test/", &fixture.options, &result);
    CHECK(runtime != NULL);
    script_runtime_set_module_loader(
        runtime, module_map_load, module_map_release, &map);
    CHECK(script_runtime_evaluate_diagnostic(
        runtime,
        "globalThis.pocSummary='PENDING';import('./fresh.js').then("
        "m=>{globalThis.pocSummary='OK:'+m.v+m.w},"
        "e=>{globalThis.pocSummary='FAIL:'+e})",
        "<inline-script>", &result));
    for (size_t turn = 0; turn < 8; turn++) {
        CHECK(script_runtime_advance(runtime, 0, 32, &result));
    }
    char summary[256];
    snprintf(summary, sizeof(summary), "%s", result.summary);
    bool ok = strcmp(summary, "OK:78") == 0
        && strcmp(map.referrer[0], "https://mod.test/") == 0
        && strcmp(map.referrer[1], "https://mod.test/fresh.js") == 0;
    if (!ok) fprintf(stderr, "classic import: %s referrers=%s,%s\n",
                     summary, map.referrer[0], map.referrer[1]);
    script_runtime_destroy(runtime);
    module_map_free(&map);
    CHECK(ok);
    CHECK(fixture_close(&fixture));
    return 0;
}

/* The configured script-source total is a floor: past it a script is still
   admitted while the page Budget keeps the realm's reserve free. On the PSP
   chatgpt.com's startup committed ~2 MiB of modules, and every module its
   send path imports was then refused. */
static int test_script_source_total_follows_memory_pressure(void)
{
    ModuleFixture fixture;
    CHECK(fixture_open(&fixture));
    fixture.options.maximum_scripts = 8;
    fixture.options.maximum_script_bytes = 64u * 1024u;
    fixture.options.maximum_script_file_bytes = 32u * 1024u;
    const char *outcomes[2] = {0};
    for (int grow = 0; grow < 2; grow++) {
        ScriptResult result;
        memset(&result, 0, sizeof(result));
        ScriptRuntime *runtime = script_runtime_create_configured(
            &fixture.document, &fixture.budget, 8u * MIB, 8000,
            "https://mod.test/", &fixture.options, &result);
        CHECK(runtime != NULL);
        size_t reserve = fixture.budget.limit / 5u;
        if (grow) script_runtime_enable_heap_growth(runtime, 16u * MIB,
                                                    reserve);
        /* Three 20 KB scripts fit the 64 KiB total; a fourth passes it. */
        bool fits = true;
        for (int i = 0; i < 3; i++) {
            ScriptQuotaReservation early = {0};
            fits = fits && script_runtime_script_quota_reserve(
                    runtime, SCRIPT_QUOTA_NEW_EXECUTABLE, 20000u, &early)
                == SCRIPT_QUOTA_RESERVE_GRANTED
                && script_runtime_script_quota_commit(runtime, &early,
                                                      20000u);
        }
        ScriptQuotaReservation second = {0};
        ScriptQuotaReserveResult past = script_runtime_script_quota_reserve(
            runtime, SCRIPT_QUOTA_NEW_EXECUTABLE, 20000u, &second);
        bool committed = past == SCRIPT_QUOTA_RESERVE_GRANTED
            && script_runtime_script_quota_commit(runtime, &second, 20000u);
        if (!committed && second.active)
            script_runtime_script_quota_abort(runtime, &second);
        outcomes[grow] = !fits ? "first-refused"
            : committed ? "admitted" : "refused";
        script_runtime_destroy(runtime);
    }
    if (strcmp(outcomes[0], "refused") != 0
        || strcmp(outcomes[1], "admitted") != 0)
        fprintf(stderr, "source total: fixed=%s growth=%s\n",
                outcomes[0], outcomes[1]);
    CHECK(strcmp(outcomes[0], "refused") == 0
          && strcmp(outcomes[1], "admitted") == 0);
    CHECK(fixture_close(&fixture));
    return 0;
}

/* Nested imports load inside the importer's compile (QuickJS resolves them
   in the JS_Eval that compiles it), so each module's compile/parse time must
   exclude exactly its imports' loads: root -> a -> b -> c, where a is
   expensive to parse and c is slow to fetch. Each loader call has to add
   its load exclusive of its own children to the nested total; adding the
   inclusive time at every level subtracted c from a twice, which zeroed
   a's (and root's) compile and left the parts summing well below the whole. */
static char *parse_heavy_module(const char *import_line, size_t functions)
{
    static const char item[] =
        "export function f%05zu(x){let s=0;for(let i=0;i<x;i++){"
        "s+=[i,i+1,i*2].map(v=>v^i).reduce((p,q)=>p+q,0);"
        "s-=[i,i+2,i*3].map(v=>v|i).reduce((p,q)=>p*q,1);"
        "s^=[i,i+3,i*4].filter(v=>v&i).reduce((p,q)=>p-q,2);"
        "s+=[i,i+4,i*5].map(v=>v<<i).reduce((p,q)=>p%%q,3)}return s}\n";
    size_t prefix = strlen(import_line);
    size_t capacity = prefix + functions * (sizeof(item) + 8u) + 1u;
    char *source = malloc(capacity);
    if (source == NULL) return NULL;
    memcpy(source, import_line, prefix);
    size_t used = prefix;
    for (size_t i = 0; i < functions; i++) {
        used += (size_t) snprintf(source + used, capacity - used, item, i);
    }
    return source;
}

/* One measurement; `ok` reports whether its wall-clock attribution held. */
static int nested_module_compile_attempt(bool *ok)
{
    ModuleFixture fixture;
    CHECK(fixture_open(&fixture));
    static const char b_source[] =
        "import {c} from './c.js';export const b=c+1;";
    static const char c_source[] = "export const c=1;";
    ModuleMap map = {0};
    CHECK(module_map_add(&map, "https://mod.test/a.js",
                         "https://mod.test/a.js",
                         parse_heavy_module(
                             "import {b} from './b.js';\n"
                             "export const a=b+1;\n", 1500u))
          && module_map_add(&map, "https://mod.test/b.js",
                            "https://mod.test/b.js",
                            copy_text(b_source, strlen(b_source)))
          && module_map_add(&map, "https://mod.test/c.js",
                            "https://mod.test/c.js",
                            copy_text(c_source, strlen(c_source))));
    map.delay_ms[1] = 10u;
    map.delay_ms[2] = 120u;
    static const char root[] =
        "import {a} from './a.js';globalThis.pocSummary='A:'+a";
    ScriptRuntime *runtime = NULL;
    ScriptResult result;
    CHECK(run_root(&fixture, &map, root, &runtime, &result));
    /* The root's compile, inclusive of every nested load and compile. */
    unsigned long long total =
        result.compile_us[SCRIPT_COMPILE_SOURCE_MODULE];
    unsigned long long fetch = result.module_fetch_us;
    unsigned long long parts = fetch + result.module_key_us
        + result.module_parse_us + result.module_store_us;
    unsigned long long compile_only = total > fetch ? total - fetch : 0;
    CHECK(strcmp(result.summary, "A:3") == 0
          && result.module_compile_count == 3u);
    *ok = strcmp(result.summary, "A:3") == 0
        && result.module_compile_count == 3u
        && fetch >= 130000u
        /* Nothing counted twice upward: the exclusive parts fit inside
           the whole, and module compile excludes every source load. */
        && parts <= total + 1000u
        && result.module_compile_us <= compile_only + 1000u
        /* Nothing subtracted twice: the parts account for the whole
           (a's parse dominates what is not a source load), and a's
           exclusive compile is most of the non-load time. */
        && total - (parts < total ? parts : total) < compile_only / 4u
        && result.module_compile_us >= compile_only / 2u;
    if (!*ok || getenv("TILEFINCH_TEST_VERBOSE") != NULL) {
        fprintf(stderr,
                "nested compile: summary=%s error=%s count=%zu total=%llu "
                "fetch=%llu key=%llu parse=%llu store=%llu compile=%llu\n",
                result.summary, result.error, result.module_compile_count,
                total, fetch,
                result.module_key_us, result.module_parse_us,
                result.module_store_us, result.module_compile_us);
    }
    script_runtime_destroy(runtime);
    module_map_free(&map);
    CHECK(fixture_close(&fixture));
    return 0;
}

/* The bounds compare wall-clock spans, and a preempted thread adds time no
   phase owns, so a loaded host can fail one measurement on noise alone
   (unattributed time 26.6 ms against a 26.5 ms bound, seen under a 32-way
   parallel run). Noise only adds, so one clean measurement out of three
   shows the attribution is right; double counting or double subtraction
   fails every attempt by tens of milliseconds. */
static int test_nested_module_compile_time_is_exclusive(void)
{
    for (unsigned attempt = 0; attempt < 3u; attempt++) {
        bool ok = false;
        CHECK(nested_module_compile_attempt(&ok) == 0);
        if (ok) return 0;
    }
    fprintf(stderr, "nested module compile attribution failed three "
            "measurements\n");
    return 1;
}

/* Web IDL receiver checks mark what the browser's lazy modules define,
   never a page's own code. A module of 8 KiB or more keeps no source text,
   so its functions cannot be told from the browser's by their form: a
   class it puts on the global (jQuery is one) stays an ordinary class
   after the page loads a lazy module (Intl, DOM traversal), callable on
   any receiver and with no interface class string, while the members the
   lazy modules defined (traversal, streams, canvas) reject a plain object.
   The same holds when the module is restored from the bytecode cache. */
static int test_lazy_module_leaves_page_classes_alone(void)
{
    ModuleFixture fixture;
    CHECK(fixture_open(&fixture));
    BrowserSession session;
    CHECK(browser_session_init(&session, &fixture.budget, 512u * 1024u));
    browser_session_module_bytecode_set_limit(&session, 1024u * 1024u);
    fixture.options.session = &session;
    ModuleMap map = {0};
    CHECK(module_map_add(&map, "https://mod.test/lib.js",
              "https://mod.test/lib.js",
              padded_source(
                  "class Foo{m(){return 'm:'+this.tag}get g(){return this.tag}}"
                  "function jQuery(){}jQuery.fn=jQuery.prototype;"
                  "jQuery.extend=jQuery.fn.extend=function(){return 'extended'};"
                  "jQuery.fn.each=function(){return this.tag};"
                  "window.Foo=Foo;window.jQuery=jQuery;"
                  "export const nativeText=String(Foo.prototype.m)"
                  ".includes('[native code]');",
                  9u * 1024u)));
    char *root = padded_source(
        "import {nativeText} from './lib.js';"
        "void Intl.DateTimeFormat;document.createTreeWalker(document.body);"
        "new WritableStream();document.createElement('canvas')"
        ".getContext('2d');"
        "const ok=(f)=>{try{return String(f())}catch(e){"
        "return 'throw:'+e.message}};"
        "globalThis.pocSummary=[nativeText,"
        "ok(()=>Foo.prototype.m.call({tag:'x'})),"
        "ok(()=>Object.getOwnPropertyDescriptor(Foo.prototype,'g')"
        ".get.call({tag:'y'})),"
        "ok(()=>jQuery.extend.call({})),"
        "ok(()=>jQuery.fn.each.call({tag:'z'})),"
        "ok(()=>Object.assign({},{e:jQuery.extend}).e()),"
        "Object.prototype.toString.call(new Foo()),"
        "Object.prototype.toString.call(Foo.prototype),"
        "ok(()=>new Intl.DateTimeFormat('en').resolvedOptions().locale),"
        "ok(()=>TreeWalker.prototype.nextNode.call({})),"
        "ok(()=>WritableStream.prototype.getWriter.call({})),"
        "ok(()=>CanvasRenderingContext2D.prototype.fillRect.call({}))"
        "].join('|');",
        9u * 1024u);
    CHECK(root != NULL);
    static const char expected[] =
        "false|m:x|y|extended|z|extended|[object Object]|[object Object]|en|"
        "throw:Illegal invocation|throw:Illegal invocation|"
        "throw:Illegal invocation";
    for (unsigned load = 0; load < 2u; load++) {
        ScriptRuntime *runtime = NULL;
        ScriptResult result;
        bool ran = run_root(&fixture, &map, root, &runtime, &result);
        if (!ran || strcmp(result.summary, expected) != 0)
            fprintf(stderr, "page classes (load %u): %s error=%s\n", load,
                    result.summary, result.error);
        CHECK(ran && strcmp(result.summary, expected) == 0);
        /* The second load restores both modules from bytecode. */
        CHECK(load == 0 || result.module_bytecode_cache_hits == 2);
        script_runtime_destroy(runtime);
    }
    free(root);
    browser_session_cache_clear(&session);
    browser_session_destroy(&session);
    module_map_free(&map);
    CHECK(fixture_close(&fixture));
    return 0;
}

static JSValue warm_ensure_callback(JSContext *context, JSValueConst self,
                                    int argc, JSValueConst *argv)
{
    (void) self;
    (void) argc;
    (void) argv;
    return JS_NewInt32(context, 73);
}

/* Reading dimensions on temporary canvases repeatedly reaches the lazy
   ensure even after Canvas is installed. No new interfaces can have been
   defined by a warm check without a callback. */
static int test_warm_lazy_ensure_has_no_allocation(void)
{
    ModuleFixture fixture;
    CHECK(script_page_fixture_open(&fixture, "<script></script>", 0));
    ScriptResult result;
    ScriptRuntime *runtime = script_runtime_create_configured(
        &fixture.document, &fixture.budget, 8u * MIB, 8000,
        "https://mod.test/", &fixture.options, &result);
    CHECK(runtime != NULL && result.success);
    JSContext *context = runtime->context;
    JSPropertyDescriptor descriptor;
    JSAtom name = JS_NewAtom(context, "__tilefinchEnsureCanvasBootstrap");
    CHECK(name != JS_ATOM_NULL
          && JS_GetBrowserGlobalProperty(context, &descriptor, name) == 1);
    CHECK(JS_IsFunction(context, descriptor.value));
    JS_FreeAtom(context, name);
    JS_FreeValue(context, descriptor.getter);
    JS_FreeValue(context, descriptor.setter);
    size_t loads = runtime->result.bootstrap_lazy_module_loads;
    JSValue initialized = JS_Call(
        context, descriptor.value, JS_UNDEFINED, 0, NULL);
    CHECK(JS_IsBool(initialized) && JS_ToBool(context, initialized) == 1);
    JS_FreeValue(context, initialized);
    CHECK(runtime->result.bootstrap_lazy_module_loads == loads + 1u);

    BudgetQuickJSActivity before, after;
    budget_quickjs_pool_activity(runtime->quickjs_pool, &before);
    for (size_t i = 0; i < 8u; i++) {
        JSValue ready = JS_Call(context, descriptor.value, JS_UNDEFINED, 0, NULL);
        CHECK(JS_IsBool(ready) && JS_ToBool(context, ready) == 1);
        JS_FreeValue(context, ready);
    }
    budget_quickjs_pool_activity(runtime->quickjs_pool, &after);
    CHECK(after.allocation_calls == before.allocation_calls
          && after.reallocation_calls == before.reallocation_calls);

    JSValue callback = JS_NewCFunction(context, warm_ensure_callback, "test", 0);
    CHECK(!JS_IsException(callback));
    JSValue value = JS_Call(context, descriptor.value, JS_UNDEFINED, 1, &callback);
    int32_t returned = 0;
    CHECK(JS_ToInt32(context, &returned, value) == 0 && returned == 73);
    JS_FreeValue(context, value);
    JS_FreeValue(context, callback);
    JS_FreeValue(context, descriptor.value);
    CHECK(runtime->result.bootstrap_lazy_module_loads == loads + 1u);
    script_runtime_destroy(runtime);
    CHECK(fixture_close(&fixture));
    return 0;
}

static int test_sha256_unaligned_multiblock_kat(void)
{
    static const uint8_t empty_expected[32] = {
        0xe3,0xb0,0xc4,0x42,0x98,0xfc,0x1c,0x14,0x9a,0xfb,0xf4,0xc8,0x99,0x6f,0xb9,0x24,
        0x27,0xae,0x41,0xe4,0x64,0x9b,0x93,0x4c,0xa4,0x95,0x99,0x1b,0x78,0x52,0xb8,0x55
    };
    static const uint8_t abc_expected[32] = {
        0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,
        0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad
    };
    static const char msg2[] =
        "abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmn"
        "hijklmnoijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu";
    static const uint8_t msg2_expected[32] = {
        0xcf,0x5b,0x16,0xa7,0x78,0xaf,0x83,0x80,0x03,0x6c,0xe5,0x9e,0x7b,0x04,0x92,0x37,
        0x0b,0x24,0x9b,0x11,0xe8,0xf0,0x7a,0x51,0xaf,0xac,0x45,0x03,0x7a,0xfe,0xe9,0xd1
    };
    uint8_t digest[32] = {0};
    CHECK(tilefinch_sha256_digest((const uint8_t *) "", 0, digest));
    CHECK(memcmp(digest, empty_expected, 32) == 0);
    CHECK(tilefinch_sha256_digest((const uint8_t *) "abc", 3, digest));
    CHECK(memcmp(digest, abc_expected, 32) == 0);
    CHECK(tilefinch_sha256_digest((const uint8_t *) msg2, sizeof(msg2) - 1u, digest));
    CHECK(memcmp(digest, msg2_expected, 32) == 0);
    /* Unaligned multi-block streaming across 64-byte block boundaries. */
    uint8_t buf[300];
    for (size_t i = 0; i < sizeof(buf); i++) buf[i] = (uint8_t) ((i * 37u + 11u) & 0xffu);
    uint8_t oneshot[32] = {0}, streamed[32] = {0};
    CHECK(tilefinch_sha256_digest(buf + 3, 257, oneshot));
    TilefinchSha256 sha;
    tilefinch_sha256_init(&sha);
    static const size_t chunks[] = { 1, 7, 13, 64, 65, 5, 102 };
    size_t off = 3;
    for (size_t i = 0; i < sizeof(chunks) / sizeof(chunks[0]); i++) {
        CHECK(tilefinch_sha256_update(&sha, buf + off, chunks[i]));
        off += chunks[i];
    }
    CHECK(off == 3u + 257u);
    CHECK(tilefinch_sha256_final(&sha, streamed));
    CHECK(memcmp(oneshot, streamed, 32) == 0);
    return 0;
}

int main(void)
{
    /* The persistent-tier tests use fixed directory names relative to the
       working directory, which CTest sets to the build tree. A second run in
       the same tree at the same time (a targeted ctest beside a full one, or
       two agents sharing a build) then cleared and counted the other run's
       files, and every concurrent run failed. Work inside a private
       directory instead. */
    char private_root[] = "module-bytecode-tests-XXXXXX";
    CHECK(mkdtemp(private_root) != NULL && chdir(private_root) == 0);
    CHECK(test_import_map_resolution() == 0);
    CHECK(test_import_attributes() == 0);
    CHECK(test_import_map_custom_scheme_key() == 0);
    CHECK(test_import_map_parser_inserted_only() == 0);
    CHECK(test_module_allocation_refusal_recovery() == 0);
    CHECK(test_import_map_cache_rebinding() == 0);
    CHECK(test_large_module_heap_excludes_source() == 0);
    CHECK(test_large_module_source_is_in_store() == 0);
    CHECK(test_uncalled_commented_function_keeps_no_text() == 0);
    puts("module source retention: PASS");
    CHECK(test_page_functions_compile_on_first_call() == 0);
    puts("lazy page functions: PASS");
    CHECK(test_session_module_bytecode_bounds() == 0);
    CHECK(test_budget_reclaims_module_bytecode_before_refusing() == 0);
    puts("module bytecode session bounds: PASS");
    CHECK(test_second_load_restores_modules() == 0);
    CHECK(test_no_store_modules_are_not_kept() == 0);
    CHECK(test_unrestorable_entry_falls_back_to_source() == 0);
    CHECK(test_restored_module_import_failure_matches_compile() == 0);
    CHECK(test_full_queue_stores_oldest_during_load() == 0);
    CHECK(test_graph_within_queue_restores_whole() == 0);
    puts("module bytecode cache: PASS");
    CHECK(test_lazy_module_leaves_page_classes_alone() == 0);
    puts("lazy modules leave page classes alone: PASS");
    CHECK(test_warm_lazy_ensure_has_no_allocation() == 0);
    puts("warm lazy ensure is allocation-free: PASS");
    /* The persistent tier, modules included: test_script_disk_cache.c. */
    CHECK(test_classic_script_dynamic_import() == 0);
    puts("classic script dynamic import: PASS");
    CHECK(test_script_source_total_follows_memory_pressure() == 0);
    puts("script source total follows memory pressure: PASS");
    CHECK(test_nested_module_compile_time_is_exclusive() == 0);
    puts("nested module compile time is exclusive: PASS");
    CHECK(test_sha256_unaligned_multiblock_kat() == 0);
    puts("sha256 unaligned multiblock KAT: PASS");
    /* Every test removes its own directories; rmdir() fails on leftovers. */
    CHECK(chdir("..") == 0 && rmdir(private_root) == 0);
    return 0;
}

/* ES-module pipeline: MIME admission, module graph registration, specifier
   normalization, the QuickJS module loader, and external classic/module
   evaluation entry points.  Split from js_runtime.c; shares the runtime
   internals through js_runtime_internal.h. */
#include "js_runtime_internal.h"
#include "data_url.h"

#include "tilefinch/platform.h"
#include "tilefinch/sha256.h"
#include "tilefinch/url.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <strings.h>

static bool script_ascii_whitespace(unsigned char value)
{
    return value == 0x09u || value == 0x0au || value == 0x0cu
        || value == 0x0du || value == 0x20u;
}

static bool script_javascript_mime_span_allowed(
    const char *content_type, size_t length)
{
    static const char *const javascript_mime_types[] = {
        "application/ecmascript", "application/javascript",
        "application/x-ecmascript", "application/x-javascript",
        "text/ecmascript", "text/javascript", "text/javascript1.0",
        "text/javascript1.1", "text/javascript1.2", "text/javascript1.3",
        "text/javascript1.4", "text/javascript1.5", "text/jscript",
        "text/livescript", "text/x-ecmascript", "text/x-javascript"
    };
    if (content_type == NULL) return false;
    while (length != 0
           && script_ascii_whitespace((unsigned char) *content_type)) {
        content_type++;
        length--;
    }
    const char *semicolon = memchr(content_type, ';', length);
    if (semicolon != NULL) length = (size_t) (semicolon - content_type);
    while (length != 0
           && script_ascii_whitespace(
                  (unsigned char) content_type[length - 1])) length--;
    if (length == 0) return false;
    for (size_t i = 0;
         i < sizeof(javascript_mime_types)
                 / sizeof(javascript_mime_types[0]); i++) {
        if (strlen(javascript_mime_types[i]) == length
            && strncasecmp(content_type, javascript_mime_types[i], length)
                   == 0) return true;
    }
    return false;
}

bool script_module_mime_type_allowed(const char *content_type)
{
    return content_type != NULL
        && script_javascript_mime_span_allowed(
            content_type, strlen(content_type));
}

bool script_compile_classic_bytecode(
    Budget *budget, const char *source, size_t source_length,
    const char *source_url, size_t maximum_bytecode_length,
    unsigned char **bytecode, size_t *bytecode_length)
{
    if (bytecode != NULL) *bytecode = NULL;
    if (bytecode_length != NULL) *bytecode_length = 0;
    if (budget == NULL || source == NULL || source_length == 0
        || source_length == SIZE_MAX
        || source_url == NULL || source_url[0] == '\0'
        || maximum_bytecode_length == 0 || bytecode == NULL
        || bytecode_length == NULL) return false;

    /* Cache/pack sources are exact byte spans. QuickJS requires a readable
       trailing NUL even when JS_Eval is passed an explicit length. */
    char *terminated_source = budget_malloc_category(
        budget, BUDGET_CATEGORY_JAVASCRIPT, source_length + 1u);
    if (terminated_source == NULL) return false;
    memcpy(terminated_source, source, source_length);
    terminated_source[source_length] = '\0';
    BudgetQuickJSPool *pool = budget_quickjs_pool_create(budget);
    if (pool == NULL) {
        budget_free(budget, terminated_source);
        return false;
    }
    JSRuntime *runtime = JS_NewRuntime2(
        budget_quickjs_pool_allocator(), pool);
    JSContext *context = NULL;
    JSValue compiled = JS_UNDEFINED;
    uint8_t *serialized = NULL;
    size_t serialized_length = 0;
    bool okay = false;
    if (runtime != NULL) {
        /* Installation is infrequent, but an untrusted package still must not
           create a second unbounded JavaScript heap beside the live page. */
        JS_SetMemoryLimit(runtime, 8u * 1024u * 1024u);
        JS_SetMaxStackSize(runtime, 256u * 1024u);
        /* The authoritative source is already retained in the offline pack.
           Keeping another source copy inside bytecode wastes most of the
           accelerator budget while adding no fallback or diagnostic value.
           Large games also carry disproportionately large line/debug tables;
           restoring those tables delayed their first usable frame by seconds
           on PSP.  Strip them only for the large-game class. Small scripts
           keep line metadata, while every package still retains source for a
           compiler-ABI miss or ordinary source recompile. */
        JS_SetStripInfo(runtime,
            source_length >= 128u * 1024u
                ? JS_STRIP_DEBUG : JS_STRIP_SOURCE);
        context = JS_NewContext(runtime);
    }
    if (context != NULL) {
        compiled = JS_Eval(
            context, terminated_source, source_length, source_url,
            JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        if (!JS_IsException(compiled)) {
            int write_flags = JS_WRITE_OBJ_BYTECODE;
            serialized = JS_WriteObject(
                context, &serialized_length, compiled, write_flags);
        }
        if (serialized != NULL && serialized_length != 0
            && serialized_length <= maximum_bytecode_length) {
            unsigned char *copy = budget_malloc_category(
                budget, BUDGET_CATEGORY_SESSION, serialized_length);
            if (copy != NULL) {
                memcpy(copy, serialized, serialized_length);
                *bytecode = copy;
                *bytecode_length = serialized_length;
                okay = true;
            }
        }
        if (JS_IsException(compiled)) {
            JSValue exception = JS_GetException(context);
            JS_FreeValue(context, exception);
        } else {
            JS_FreeValue(context, compiled);
        }
        js_free(context, serialized);
        JS_FreeContext(context);
    }
    if (runtime != NULL) JS_FreeRuntime(runtime);
    if (!budget_quickjs_pool_destroy(pool)) {
        budget_free(budget, *bytecode);
        *bytecode = NULL;
        *bytecode_length = 0;
        okay = false;
    }
    budget_free(budget, terminated_source);
    return okay;
}

bool script_type_attribute_classify(
    const char *type, size_t length, bool *module)
{
    if (module != NULL) *module = false;
    if (type == NULL) return true;
    while (length != 0
           && script_ascii_whitespace((unsigned char) *type)) {
        type++;
        length--;
    }
    while (length != 0
           && script_ascii_whitespace(
                  (unsigned char) type[length - 1u])) length--;
    if (length == 0) return true;
    if (length == 6u && strncasecmp(type, "module", 6u) == 0) {
        if (module != NULL) *module = true;
        return true;
    }
    return script_javascript_mime_span_allowed(type, length);
}

bool script_module_revalidated_mime_allowed(
    const char *cached_content_type, const char *response_content_type)
{
    return script_module_mime_type_allowed(cached_content_type)
        && (response_content_type == NULL
            || response_content_type[0] == '\0'
            || script_module_mime_type_allowed(response_content_type));
}

bool js_rt_module_set_import_meta(JSContext *context, JSValueConst module,
                            const char *response_url, bool is_main)
{
    if (JS_VALUE_GET_TAG(module) != JS_TAG_MODULE) return false;
    JSModuleDef *definition = JS_VALUE_GET_PTR(module);
    if (response_url == NULL || response_url[0] == '\0') return false;
    JSValue meta = JS_GetImportMeta(context, definition);
    bool ok = !JS_IsException(meta)
              && js_rt_define_field(
                     context, meta, "url",
                     JS_NewString(context, response_url)) >= 0
              && js_rt_define_field(
                     context, meta, "main", JS_NewBool(context, is_main)) >= 0;
    JS_FreeValue(context, meta);
    return ok;
}

const char *js_rt_runtime_module_base_lookup(const ScriptRuntime *runtime,
                                       const char *request_url)
{
    if (runtime == NULL || request_url == NULL) return NULL;
    for (size_t i = 0; i < runtime->module_base_count; i++) {
        if (strcmp(runtime->module_bases[i].request_url, request_url) == 0) {
            return runtime->module_bases[i].response_url;
        }
    }
    return NULL;
}

static size_t runtime_module_index_lookup(const ScriptRuntime *runtime,
                                          const char *request_url)
{
    if (runtime == NULL || request_url == NULL) return SIZE_MAX;
    for (size_t i = 0; i < runtime->module_base_count; i++) {
        if (strcmp(runtime->module_bases[i].request_url, request_url) == 0) {
            return i;
        }
    }
    return SIZE_MAX;
}

bool script_runtime_module_loaded(const ScriptRuntime *runtime,
                                  const char *request_url)
{
    size_t index = runtime_module_index_lookup(runtime, request_url);
    return index != SIZE_MAX
        && runtime->module_bases[index].response_url != NULL;
}

ScriptModuleMapStatus script_runtime_module_map_status(
    const ScriptRuntime *runtime, const char *request_url)
{
    size_t index = runtime_module_index_lookup(runtime, request_url);
    if (index == SIZE_MAX) return SCRIPT_MODULE_MAP_MISSING;
    uint8_t state = runtime->module_bases[index].root_state;
    return state <= SCRIPT_MODULE_MAP_ERRORED
        ? (ScriptModuleMapStatus) state : SCRIPT_MODULE_MAP_FAILED;
}

bool js_rt_runtime_module_root_state_set(
    ScriptRuntime *runtime, const char *request_url,
    ScriptModuleMapStatus state)
{
    size_t index = runtime_module_index_lookup(runtime, request_url);
    if (index == SIZE_MAX || state == SCRIPT_MODULE_MAP_MISSING) return false;
    runtime->module_bases[index].root_state = (uint8_t) state;
    return true;
}

uint8_t js_rt_runtime_module_referrer_policy_code(const char *policy)
{
    if (policy == NULL) return UINT8_MAX;
    return tilefinch_referrer_policy_code(policy, strlen(policy), false);
}

const char *js_rt_runtime_module_referrer_policy_text(uint8_t code)
{
    return tilefinch_referrer_policy_name(code);
}

static bool runtime_module_referrer_policy_valid(const char *policy)
{
    return js_rt_runtime_module_referrer_policy_code(policy) != UINT8_MAX;
}

static bool runtime_module_edge_register(
    ScriptRuntime *runtime, const char *request_url,
    size_t parent_index, const char *classic_referrer_url,
    const char *effective_referrer_policy,
    TilefinchCredentialsMode credentials, size_t *registered_index)
{
    if (registered_index != NULL) *registered_index = SIZE_MAX;
    uint8_t policy_code = js_rt_runtime_module_referrer_policy_code(
        effective_referrer_policy);
    if (runtime == NULL || request_url == NULL || request_url[0] == '\0'
        || (parent_index != SIZE_MAX
            && parent_index >= runtime->module_base_count)
        || (parent_index != SIZE_MAX && parent_index >= UINT16_MAX)
        || policy_code == UINT8_MAX
        || (credentials != TILEFINCH_CREDENTIALS_SAME_ORIGIN
            && credentials != TILEFINCH_CREDENTIALS_INCLUDE)) return false;
    size_t existing = runtime_module_index_lookup(runtime, request_url);
    if (existing != SIZE_MAX) {
        if (registered_index != NULL) *registered_index = existing;
        return true;
    }
    if (runtime->module_base_count >= SCRIPT_REALM_MAXIMUM_SCRIPTS) {
        return false;
    }
    if (runtime->module_base_count == runtime->module_base_capacity) {
        size_t next = runtime->module_base_capacity == 0
            ? 8 : runtime->module_base_capacity * 2;
        if (next > SCRIPT_REALM_MAXIMUM_SCRIPTS) {
            next = SCRIPT_REALM_MAXIMUM_SCRIPTS;
        }
        ScriptModuleBaseEntry *grown = budget_realloc(
            runtime->budget, runtime->module_bases,
            next * sizeof(*grown));
        if (grown == NULL) return false;
        runtime->module_bases = grown;
        runtime->module_base_capacity = next;
    }
    size_t request_length = strlen(request_url);
    char *request_copy = budget_malloc(runtime->budget, request_length + 1);
    if (request_copy == NULL) return false;
    memcpy(request_copy, request_url, request_length + 1);
    char *referrer_copy = NULL;
    if (parent_index == SIZE_MAX && classic_referrer_url != NULL
        && classic_referrer_url[0] != '\0') {
        size_t referrer_length = strlen(classic_referrer_url);
        referrer_copy = budget_malloc(runtime->budget, referrer_length + 1);
        if (referrer_copy == NULL) {
            budget_free(runtime->budget, request_copy);
            return false;
        }
        memcpy(referrer_copy, classic_referrer_url, referrer_length + 1);
    }
    size_t index = runtime->module_base_count++;
    runtime->module_bases[index] =
        (ScriptModuleBaseEntry) {
            .request_url = request_copy,
            .classic_referrer_url = referrer_copy,
            .credentials = credentials,
            .parent_index = parent_index == SIZE_MAX
                ? UINT16_MAX : (uint16_t) parent_index,
            .effective_referrer_policy = policy_code,
            /* A static import inherits its parent's; import() from a
               classic script inherits that script's. */
            .csp_grant = parent_index == SIZE_MAX
                ? runtime->bridge.current_script_csp_grant
                : runtime->module_bases[parent_index].csp_grant
        };
    if (registered_index != NULL) *registered_index = index;
    return true;
}

static bool runtime_module_response_register(
    ScriptRuntime *runtime, size_t index, const char *response_url,
    const char *response_referrer_policy)
{
    if (runtime == NULL || index >= runtime->module_base_count
        || response_url == NULL || response_url[0] == '\0'
        || response_referrer_policy == NULL
        || strlen(response_referrer_policy)
               >= BROWSER_MODULE_REFERRER_POLICY_LIMIT) return false;
    if (!runtime_module_referrer_policy_valid(response_referrer_policy)) {
        return false;
    }
    ScriptModuleBaseEntry *entry = &runtime->module_bases[index];
    if (entry->response_url != NULL) {
        return strcmp(entry->response_url, response_url) == 0;
    }
    size_t response_length = strlen(response_url);
    char *copy = budget_malloc(runtime->budget, response_length + 1);
    if (copy == NULL) return false;
    memcpy(copy, response_url, response_length + 1);
    entry->response_url = copy;
    if (response_referrer_policy[0] != '\0') {
        entry->effective_referrer_policy =
            js_rt_runtime_module_referrer_policy_code(response_referrer_policy);
    }
    return true;
}

uint8_t script_runtime_module_csp_grant(const ScriptRuntime *runtime,
                                        const char *module_url)
{
    if (runtime == NULL || module_url == NULL) return 0;
    for (size_t i = 0; i < runtime->module_base_count; i++) {
        const ScriptModuleBaseEntry *entry = &runtime->module_bases[i];
        if (strcmp(entry->request_url, module_url) == 0
            || (entry->response_url != NULL
                && strcmp(entry->response_url, module_url) == 0))
            return entry->csp_grant;
    }
    return 0;
}

void js_rt_runtime_module_csp_grant_set(ScriptRuntime *runtime,
                                        const char *request_url,
                                        uint8_t grant)
{
    size_t index = runtime == NULL || request_url == NULL ? SIZE_MAX
        : runtime_module_index_lookup(runtime, request_url);
    if (index != SIZE_MAX
        && runtime->module_bases[index].parent_index == UINT16_MAX)
        runtime->module_bases[index].csp_grant = grant;
}

bool js_rt_runtime_module_root_register(
ScriptRuntime *runtime, const char *request_url, const char *response_url,
const char *effective_referrer_policy,
TilefinchCredentialsMode credentials)
{
    size_t index = SIZE_MAX;
    return runtime_module_edge_register(
               runtime, request_url, SIZE_MAX, NULL,
               effective_referrer_policy == NULL
                   ? "" : effective_referrer_policy,
               credentials, &index)
        && runtime_module_response_register(runtime, index, response_url, "");
}

TilefinchCredentialsMode js_rt_module_credentials_for_node(
lxb_dom_node_t *node)
{
    return tilefinch_cors_settings_credentials(
        document_cors_settings(node), true);
}

void js_rt_module_referrer_policy_for_node(
lxb_dom_node_t *node, const char *fallback,
char output[BROWSER_MODULE_REFERRER_POLICY_LIMIT])
{
    const char *selected = fallback == NULL ? "" : fallback;
    char normalized[BROWSER_MODULE_REFERRER_POLICY_LIMIT] = {0};
    size_t length = 0;
    const char *attribute = document_attribute(
        node, "referrerpolicy", &length);
    if (attribute != NULL) {
        if (length != 0 && length < sizeof(normalized)) {
            for (size_t i = 0; i < length; i++) {
                normalized[i] = (char) tolower(
                    (unsigned char) attribute[i]);
            }
            normalized[length] = '\0';
            if (runtime_module_referrer_policy_valid(normalized)) {
                selected = normalized;
            }
        }
    }
    if (!runtime_module_referrer_policy_valid(selected)) selected = "";
    snprintf(output, BROWSER_MODULE_REFERRER_POLICY_LIMIT, "%s", selected);
}

/*
 * Source retention for page modules.
 *
 * QuickJS keeps each function's source text so Function.prototype.toString()
 * can return it; with shared source spans that is close to one copy of every
 * compiled module in the page heap, plus a copy of each nested function's
 * text while the parser runs. A module of at least
 * SCRIPT_MODULE_STRIP_SOURCE_MINIMUM_BYTES therefore compiles with
 * JS_STRIP_SOURCE, and its text goes to the realm's function-source store
 * in the page Budget instead, as a large classic script's does
 * (js_runtime_evaluation.c, "Function source outside the heap"): toString() returns
 * exactly the text, lazily compiled functions read their bodies from the
 * store, and the line/column table and file name stay, so Error.stack and
 * uncaught-error reports carry file:line:col.
 *
 * When the store cannot take the text (the Budget refused the copy, or the
 * lab switch TILEFINCH_JS_MODULE_SOURCE_STORE=0 turns modules off), the
 * module is still stripped and keeps no text: toString() of its functions
 * returns QuickJS's NativeFunction form, "function name() {\n
 * [native code]\n}" (as the specification allows when no source text is
 * retained). Modules smaller than the threshold keep their source in the
 * heap.
 *
 * A small module's bytecode therefore carries its text, as every classic
 * script's does. That is why a no-store module response, like a classic
 * one, is compiled and run but its bytecode never kept: retaining it would
 * retain the response. Cacheable responses keep their text in bytecode just
 * as the HTTP cache may keep the response itself. A large module's record
 * names its stored text by offset instead: it is keyed apart
 * (SCRIPT_MODULE_KEY_SOURCE_STORE), and its restore registers the module's
 * text with the store; a restore whose text the store refuses is dropped
 * and the module compiled from source.
 */
#define SCRIPT_MODULE_STRIP_SOURCE_MINIMUM_BYTES (8u * 1024u)
/* Key flag of a record whose functions read their text from the store. */
#define SCRIPT_MODULE_KEY_SOURCE_STORE 0x100u

static int script_module_strip_flags(size_t source_length)
{
    return source_length >= SCRIPT_MODULE_STRIP_SOURCE_MINIMUM_BYTES
        ? JS_STRIP_SOURCE : 0;
}

/*
 * Module bytecode cache (BrowserScriptBytecodeTable in session.h).
 *
 * chatgpt.com loads ~112 modules and reloads itself once during startup, so
 * the whole graph used to be compiled twice; a revisit compiled it again.
 * After a module compiles, its record is serialized with JS_WriteObject and
 * kept in the session, keyed by the module name QuickJS bakes into the
 * record, the response URL, the top-level site that fetched it, the strip
 * policy and the exact source. A later load of the same bytes restores it
 * with JS_ReadObject and then resolves its imports (JS_ResolveModule) the
 * way JS_Eval does after a compile, so loading, linking, import.meta, dynamic
 * import and error unwinding take the same path either way. The cache sits
 * after fetching: every CSP, SRI, CORS, MIME and quota check has already
 * admitted the bytes, and the compile-admission size policy is applied to a
 * hit as to a compile. A record that fails to restore is dropped and the
 * source compiled instead.
 */
static bool module_bytecode_key_init(
    ScriptRuntime *runtime, BrowserScriptBytecodeKey *key,
    char partition[TILEFINCH_ORIGIN_SERIALIZED_LIMIT], const char *source,
    size_t source_length, const char *module_name, const char *response_url,
    int strip_flags)
{
    memset(key, 0, sizeof(*key));
    /* An opaque origin has no network partition to key by. */
    if (runtime->session == NULL || response_url == NULL
        || response_url[0] == '\0'
        || runtime->session->maximum_module_bytecode_bytes == 0
        || script_runtime_origin_is_opaque(runtime)
        || runtime->bridge.top_level_url == NULL
        || !tilefinch_url_site_key(runtime->bridge.top_level_url, partition,
                                   TILEFINCH_ORIGIN_SERIALIZED_LIMIT)) {
        return false;
    }
    if (runtime->module_bytecode_generation == 0) {
        runtime->module_bytecode_generation =
            browser_session_module_bytecode_generation(runtime->session);
    }
    *key = (BrowserScriptBytecodeKey) {
        .module_name = module_name,
        .response_url = response_url,
        .partition_key = partition,
        .source = (const unsigned char *) source,
        .source_length = source_length,
        .compile_flags = (uint32_t) strip_flags
    };
    return true;
}

static void module_bytecode_clear_exception(JSContext *context)
{
    JSValue exception = JS_GetException(context);
    JS_FreeValue(context, exception);
}

/* The RAM table, then the persistent tier: on a RAM miss the pack for this
   key's group (if the tier's index names one) is read and verified, at
   most once per load, and its records copied into RAM, where the lookup is
   repeated. The synchronous disk work is timed, hit or not. */
static BrowserSharedBody *script_bytecode_lookup(
    ScriptRuntime *runtime, BrowserScriptBytecodeKind kind,
    BrowserScriptBytecodeKey *key, ScriptResult *result, bool *from_disk)
{
    *from_disk = false;
    BrowserSharedBody *cached = browser_session_script_bytecode_acquire(
        runtime->session, kind, key, runtime->module_bytecode_generation);
    if (cached != NULL
        || !browser_session_script_disk_enabled(runtime->session))
        return cached;
    uint64_t started_ns = js_rt_monotonic_time_ns();
    /* A module record the RAM table has no room for (it holds this load's
       own) comes straight from its pack. */
    BrowserSharedBody *direct = NULL;
    bool promoted = kind == BROWSER_SCRIPT_BYTECODE_MODULE
        ? browser_session_script_disk_promote_module(
              runtime->session, key, runtime->module_bytecode_generation,
              &direct)
        : browser_session_script_disk_promote(
              runtime->session, kind, key,
              runtime->module_bytecode_generation);
    if (direct != NULL) {
        cached = direct;
    } else if (promoted) {
        cached = browser_session_script_bytecode_acquire(
            runtime->session, kind, key,
            runtime->module_bytecode_generation);
    }
    result->script_bytecode_disk_load_us +=
        (js_rt_monotonic_time_ns() - started_ns) / 1000u;
    *from_disk = cached != NULL;
    return cached;
}

/* Queue a freshly compiled module's store when there is room; idle turns
   serialize it (JS_WriteObject) and a flush before navigation teardown
   stores what is still queued. A compile that finds the queue full stores
   the oldest queued entry on the spot to make room, so a graph of more
   modules than the queue holds does serialize during the load
   (pending_bytecode_enqueue_module says why). */
static bool pending_bytecode_enqueue_module(ScriptRuntime *runtime,
                                            JSContext *context,
                                            BrowserScriptBytecodeKey *key,
                                            JSValueConst compiled,
                                            ScriptResult *result);

static void module_bytecode_store(ScriptRuntime *runtime, JSContext *context,
                                  BrowserScriptBytecodeKey *key,
                                  JSValueConst compiled,
                                  ScriptResult *result)
{
    if (pending_bytecode_enqueue_module(runtime, context, key, compiled,
                                        result)) {
        return;
    }
    js_rt_saturating_add_size(
        &result->module_bytecode_cache_admission_skips, 1);
}

/* Restore a cached record. Returns true when it was restored (its import
   resolution may still have failed: then *module is JS_EXCEPTION with the
   exception pending, exactly as a compile whose imports fail). Returns false
   when there was nothing usable to restore. */
static bool module_bytecode_restore(ScriptRuntime *runtime,
                                    JSContext *context,
                                    BrowserScriptBytecodeKey *key,
                                    ScriptResult *result, bool *admitted,
                                    JSValue *module)
{
    bool from_disk = false;
    BrowserSharedBody *cached = script_bytecode_lookup(
        runtime, BROWSER_SCRIPT_BYTECODE_MODULE, key, result, &from_disk);
    if (cached == NULL) return false;
    if (!js_rt_admit_cached_compile_source(
            context, key->source_length, key->module_name,
            SCRIPT_COMPILE_SOURCE_MODULE, result)) {
        /* The same refusal a compile of these bytes would get. */
        browser_shared_body_release(cached);
        *module = JS_EXCEPTION;
        return true;
    }
    *admitted = true;
    uint64_t started_ns = js_rt_monotonic_time_ns();
    bool store_backed =
        (key->compile_flags & SCRIPT_MODULE_KEY_SOURCE_STORE) != 0;
    uint32_t restore_source = store_backed
        ? js_rt_source_store_begin_restore(
              runtime, (const char *) key->source, key->source_length)
        : 0;
    JSValue restored = JS_ReadObject(context, cached->data, cached->length,
                                     JS_READ_OBJ_BYTECODE);
    /* Restored functions that cannot read their text: a failed restore. */
    if (store_backed
        && !js_rt_source_store_end_restore(runtime, restore_source,
                                           (const char *) key->source)
        && !JS_IsException(restored)) {
        JS_FreeValue(context, restored);
        restored = JS_EXCEPTION;
    }
    uint64_t read_ns = js_rt_monotonic_time_ns();
    /* Deserialization, successful or not. */
    result->module_bytecode_restore_us += (read_ns - started_ns) / 1000u;
    size_t restored_bytes = cached->length;
    bool restored_module = !JS_IsException(restored)
        && JS_VALUE_GET_TAG(restored) == JS_TAG_MODULE;
    if (from_disk && restored_module)
        js_rt_saturating_add_size(&result->script_bytecode_disk_hits, 1);
    browser_shared_body_release(cached);
    if (JS_IsException(restored)
        || JS_VALUE_GET_TAG(restored) != JS_TAG_MODULE) {
        if (JS_IsException(restored)) {
            module_bytecode_clear_exception(context);
        } else {
            JS_FreeValue(context, restored);
        }
        *admitted = false;
        js_rt_saturating_add_size(
            &result->module_bytecode_cache_restore_failures, 1);
        /* Neither tier keeps what does not restore. */
        browser_session_module_bytecode_invalidate(runtime->session, key);
        browser_session_script_disk_discard(
            runtime->session, BROWSER_SCRIPT_BYTECODE_MODULE, key);
        return false;
    }
    js_rt_saturating_add_size(&result->module_bytecode_cache_hits, 1);
    js_rt_saturating_add_size(&result->module_bytecode_cache_bytes,
                              restored_bytes);
    js_rt_heavy_note_restored(runtime, key->source_length, from_disk);
    /* JS_Eval resolves a compiled module's imports before returning it;
       do the same here, loading each import through the ordinary loader. */
    if (JS_ResolveModule(context, restored) < 0) {
        JS_FreeValue(context, restored);
        *module = JS_EXCEPTION;
        return true;
    }
    *module = restored;
    return true;
}

JSValue js_rt_module_compile_external(
    ScriptRuntime *runtime, JSContext *context, const char *source,
    size_t source_length, const char *module_name, const char *response_url,
    bool response_no_store, ScriptResult *result, bool *admitted)
{
    if (admitted != NULL) *admitted = false;
    if (context == NULL) return JS_UNDEFINED;
    if (runtime == NULL || source == NULL
        || module_name == NULL || result == NULL || admitted == NULL) {
        return JS_ThrowInternalError(context, "invalid module compilation state");
    }
    uint64_t lazy_started_ns = js_rt_monotonic_time_ns();
    JSValue lazy_compiled = js_rt_lazy_webpack_compile_module(
        runtime, context, source, source_length, module_name, response_url,
        response_no_store, result, admitted);
    if (!JS_IsUninitialized(lazy_compiled)) {
        result->module_parse_us +=
            (js_rt_monotonic_time_ns() - lazy_started_ns) / 1000u;
        result->module_source_bytes += source_length;
        return lazy_compiled;
    }
    int strip_flags = script_module_strip_flags(source_length);
    char partition[TILEFINCH_ORIGIN_SERIALIZED_LIMIT];
    BrowserScriptBytecodeKey key;
    uint64_t key_started_ns = js_rt_monotonic_time_ns();
    bool cacheable = module_bytecode_key_init(
        runtime, &key, partition, source, source_length, module_name,
        response_url,
        strip_flags | (strip_flags != 0 && js_rt_module_source_store_enabled()
                           ? (int) SCRIPT_MODULE_KEY_SOURCE_STORE : 0));
    result->module_key_us +=
        (js_rt_monotonic_time_ns() - key_started_ns) / 1000u;
    if (cacheable) {
        JSValue restored = JS_UNDEFINED;
        if (module_bytecode_restore(runtime, context, &key, result,
                                    admitted, &restored)) {
            return restored;
        }
        js_rt_saturating_add_size(&result->module_bytecode_cache_misses, 1);
    }
    /* The strip flag is runtime-wide and read when each function definition
       is created, so it covers exactly this module's parse. Imports resolved
       inside JS_Eval run through runtime_module_loader(), which clears it
       again before anything else can compile. */
    JSRuntime *js_runtime = JS_GetRuntime(context);
    int previous_strip = JS_GetStripInfo(js_runtime);
    JS_SetStripInfo(js_runtime, strip_flags);
    uint64_t parse_started_ns = js_rt_monotonic_time_ns();
    uint64_t nested_before_ns = runtime->module_nested_ns;
    JSValue compiled = js_rt_compile_source_type(
        context, source, source_length, module_name, JS_EVAL_TYPE_MODULE,
        SCRIPT_COMPILE_SOURCE_MODULE, result, admitted);
    uint64_t parse_finished_ns = js_rt_monotonic_time_ns();
    /* Exclusive: imports loaded and compiled inside this JS_Eval are
       charged to their own modules. */
    uint64_t nested_ns = runtime->module_nested_ns - nested_before_ns;
    uint64_t parse_ns = parse_finished_ns - parse_started_ns;
    result->module_parse_us +=
        (parse_ns > nested_ns ? parse_ns - nested_ns : 0) / 1000u;
    result->module_source_bytes += source_length;
    JS_SetStripInfo(js_runtime, previous_strip);
    if (cacheable && *admitted && !JS_IsException(compiled)) {
        if (response_no_store) {
            /* As for a classic script: no-store asks that the response not
               be kept, and a small module's bytecode carries its text. */
            js_rt_saturating_add_size(
                &result->module_bytecode_cache_no_store_skips, 1);
        } else {
            module_bytecode_store(runtime, context, &key, compiled, result);
            result->module_store_us +=
                (js_rt_monotonic_time_ns() - parse_finished_ns) / 1000u;
        }
    }
    return compiled;
}

/* Import maps are private, immutable snapshots before first resolution.
   No map property is exposed to author code or read through its prototypes.
   Later maps need resolved-specifier bookkeeping and are not supported yet. */
#define SCRIPT_IMPORT_MAP_ENTRIES 128u
#define SCRIPT_IMPORT_MAP_BYTES (64u * 1024u)
typedef struct ScriptImportMapEntry {
    char *specifier;
    char *address;
    char *scope;
} ScriptImportMapEntry;

static void runtime_import_map_clear(ScriptRuntime *runtime)
{
    for (size_t i = 0; i < runtime->import_map_count; i++) {
        budget_free(runtime->budget, runtime->import_map[i].specifier);
        budget_free(runtime->budget, runtime->import_map[i].address);
        budget_free(runtime->budget, runtime->import_map[i].scope);
    }
    budget_free(runtime->budget, runtime->import_map);
    runtime->import_map = NULL;
    runtime->import_map_count = 0;
}

static bool module_url_like(const char *name)
{
    return name[0] == '/' || strncmp(name, "./", 2) == 0
        || strncmp(name, "../", 3) == 0 || strchr(name, ':') != NULL;
}

static bool module_blob_url_valid(const char *url, size_t length)
{
    if (url == NULL || length <= 5u || length >= 2048u
        || strncasecmp(url, "blob:", 5) != 0)
        return false;
    for (size_t i = 0; i < length; i++) {
        unsigned char c = (unsigned char) url[i];
        if (c <= 0x20u || c == 0x7fu) return false;
    }
    return true;
}

static bool module_blob_mime_allowed(const char *type)
{
    if (type == NULL || type[0] == '\0') return false;
    while (*type == ' ' || *type == '\t') type++;
    const char *end = type;
    while (*end != '\0' && *end != ';' && *end != ' ' && *end != '\t') end++;
    size_t len = (size_t) (end - type);
    static const char *const allowed[] = {
        "text/javascript", "application/javascript",
        "text/ecmascript", "application/ecmascript",
        "application/x-javascript", "text/x-javascript",
        "text/jscript", "text/livescript",
        "text/javascript1.0", "text/javascript1.1", "text/javascript1.2",
        "text/javascript1.3", "text/javascript1.4", "text/javascript1.5",
        "text/x-ecmascript", "application/x-ecmascript"
    };
    for (size_t i = 0; i < sizeof(allowed) / sizeof(allowed[0]); i++) {
        if (strlen(allowed[i]) == len && strncasecmp(type, allowed[i], len) == 0)
            return true;
    }
    return false;
}

static JSValue import_map_own(JSContext *context, JSValueConst object,
                              const char *name)
{
    JSAtom atom = JS_NewAtom(context, name);
    if (atom == JS_ATOM_NULL) return JS_EXCEPTION;
    JSPropertyDescriptor descriptor;
    int found = JS_GetOwnProperty(context, &descriptor, object, atom);
    JS_FreeAtom(context, atom);
    if (found <= 0) return found < 0 ? JS_EXCEPTION : JS_UNDEFINED;
    JS_FreeValue(context, descriptor.getter);
    JS_FreeValue(context, descriptor.setter);
    return descriptor.value;
}

static bool import_map_object(JSContext *context, JSValueConst value)
{
    if (!JS_IsObject(value)) return false;
    bool is_array = false;
    if (!js_rt_is_array(context, value, &is_array)) {
        JS_FreeValue(context, JS_GetException(context));
        return false;
    }
    return !is_array;
}

static void import_map_names_free(JSContext *context,
                                  JSPropertyEnum *names, uint32_t count)
{
    for (uint32_t i = 0; i < count; i++) JS_FreeAtom(context, names[i].atom);
    js_free(context, names);
}

static bool import_map_add_set(ScriptRuntime *runtime, JSValueConst object,
                               const char *base, const char *scope,
                               size_t *retained)
{
    JSContext *context = runtime->context;
    if (JS_IsUndefined(object)) return true;
    if (!import_map_object(context, object)) return true;
    JSPropertyEnum *names = NULL;
    uint32_t count = 0;
    if (JS_GetOwnPropertyNames(context, &names, &count, object,
                              JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0)
        return false;
    bool okay = count <= SCRIPT_IMPORT_MAP_ENTRIES;
    for (uint32_t i = 0; okay && i < count; i++) {
        JSValue key_value = JS_AtomToString(context, names[i].atom);
        size_t key_bytes = 0;
        const char *key = JS_ToCStringLen(context, &key_bytes, key_value);
        JS_FreeValue(context, key_value);
        JSValue value = JS_GetProperty(context, object, names[i].atom);
        const char *address = NULL;
        size_t address_length = 0;
        if (JS_IsString(value))
            address = JS_ToCStringLen(context, &address_length, value);
        char normalized[2048], target[2048];
        const char *specifier = key != NULL && memchr(key, 0, key_bytes) == NULL ? key : NULL;
        if (key == NULL || JS_IsException(value)
            || (JS_IsString(value) && address == NULL)) okay = false;
        else if (specifier != NULL && key[0] != '\0') {
            /* A key the fetcher cannot resolve (an absolute URL of a scheme
               it does not know, such as web-mobile:entry) stays its own
               text, the form such an opaque URL already has, and maps the
               identical specifier. */
            if (module_url_like(key)
                && fetch_resolve_url(base, key, normalized, sizeof(normalized)))
                specifier = normalized;
            bool mapped = false;
            if (address != NULL && memchr(address, 0, address_length) == NULL) {
                if (module_blob_url_valid(address, address_length)) {
                    memcpy(target, address, address_length + 1u);
                    mapped = true;
                } else {
                    mapped = fetch_resolve_url(base, address, target,
                                               sizeof(target));
                }
            }
            size_t key_length = specifier == NULL ? 0 : strlen(specifier);
            if (mapped && key_length != 0 && specifier[key_length - 1] == '/')
                mapped = target[0] != 0 && target[strlen(target) - 1] == '/';
            bool duplicate = false;
            for (size_t at = 0; at < runtime->import_map_count; at++) {
                const ScriptImportMapEntry *entry = &runtime->import_map[at];
                if (specifier != NULL && strcmp(entry->specifier, specifier) == 0
                    && ((scope == NULL && entry->scope == NULL)
                        || (scope != NULL && entry->scope != NULL
                            && strcmp(scope, entry->scope) == 0))) {
                    duplicate = true; break;
                }
            }
            if (specifier != NULL && !duplicate) {
                size_t charge = key_length + 1u + (mapped ? strlen(target) + 1u : 0)
                    + (scope == NULL ? 0 : strlen(scope) + 1u);
                if (runtime->import_map_count == SCRIPT_IMPORT_MAP_ENTRIES
                    || charge > SCRIPT_IMPORT_MAP_BYTES - *retained) okay = false;
                else {
                    ScriptImportMapEntry entry = {0};
                    entry.specifier = budget_malloc(runtime->budget, key_length + 1);
                    if (mapped) entry.address = budget_malloc(runtime->budget, strlen(target) + 1);
                    if (scope != NULL) entry.scope = budget_malloc(runtime->budget, strlen(scope) + 1);
                    okay = entry.specifier != NULL && (!mapped || entry.address != NULL)
                        && (scope == NULL || entry.scope != NULL);
                    if (okay) {
                        memcpy(entry.specifier, specifier, key_length + 1);
                        if (mapped) strcpy(entry.address, target);
                        if (scope != NULL) strcpy(entry.scope, scope);
                        runtime->import_map[runtime->import_map_count++] = entry;
                        *retained += charge;
                    } else {
                        budget_free(runtime->budget, entry.specifier);
                        budget_free(runtime->budget, entry.address);
                        budget_free(runtime->budget, entry.scope);
                    }
                }
            }
        }
        JS_FreeCString(context, address);
        JS_FreeValue(context, value);
        JS_FreeCString(context, key);
    }
    import_map_names_free(context, names, count);
    return okay;
}

static bool runtime_import_map_parse(ScriptRuntime *runtime,
                                     lxb_dom_node_t *node,
                                     const char *base, size_t *retained)
{
    char *text = NULL;
    size_t bytes = 0;
    unsigned children = 0;
    for (lxb_dom_node_t *child = node->first_child; child != NULL;
         child = child->next) {
        size_t length = 0;
        (void) document_text_data(child, &length);
        if (++children > 256 || length > SCRIPT_IMPORT_MAP_BYTES - bytes) return false;
        bytes += length;
    }
    text = budget_malloc(runtime->budget, bytes + 1);
    if (text == NULL) return false;
    size_t at = 0;
    for (lxb_dom_node_t *child = node->first_child; child != NULL;
         child = child->next) {
        size_t length = 0;
        const char *part = document_text_data(child, &length);
        if (part != NULL && length != 0) memcpy(text + at, part, length);
        at += length;
    }
    text[bytes] = 0;
    JSContext *context = runtime->context;
    JSValue root = JS_ParseJSON(context, text, bytes, "<import-map>");
    budget_free(runtime->budget, text);
    bool okay = true;
    if (import_map_object(context, root)) {
        JSValue imports = import_map_own(context, root, "imports");
        okay = !JS_IsException(imports)
            && import_map_add_set(runtime, imports, base, NULL, retained);
        JS_FreeValue(context, imports);
        JSValue scopes = import_map_own(context, root, "scopes");
        if (okay && import_map_object(context, scopes)) {
            JSPropertyEnum *names = NULL;
            uint32_t count = 0;
            okay = JS_GetOwnPropertyNames(context, &names, &count, scopes,
                JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) >= 0 && count <= 32;
            for (uint32_t i = 0; okay && i < count; i++) {
                JSValue key_value = JS_AtomToString(context, names[i].atom);
                size_t key_bytes = 0;
                const char *key = JS_ToCStringLen(context, &key_bytes, key_value);
                JS_FreeValue(context, key_value);
                char scope[2048];
                JSValue entries = JS_GetProperty(context, scopes, names[i].atom);
                okay = key != NULL && !JS_IsException(entries);
                if (okay && memchr(key, 0, key_bytes) == NULL
                    && fetch_resolve_url(base, key, scope, sizeof(scope)))
                    okay = import_map_add_set(runtime, entries, base, scope, retained);
                JS_FreeValue(context, entries);
                JS_FreeCString(context, key);
            }
            import_map_names_free(context, names, count);
        } else if (JS_IsException(scopes)) okay = false;
        JS_FreeValue(context, scopes);
    }
    if (JS_IsException(root)) { JS_FreeValue(context, JS_GetException(context)); }
    JS_FreeValue(context, root);
    return okay;
}

/* Whether a connected import map script is eligible to register a map.
   Fragment-parsed scripts (innerHTML, insertAdjacentHTML) are "already
   started" in browsers and never register, so markup injection that cannot
   run script cannot redirect a later import() either. Both parser-inserted
   and script-created (document.createElement('script')) maps register when
   connected before module resolution, subject to CSP. */
static bool runtime_import_map_eligible(ScriptRuntime *runtime,
                                        const lxb_dom_node_t *node)
{
    const ScriptElementState *state =
        js_rt_script_element_state_find(&runtime->bridge, node);
    if (state == NULL) return !runtime->bridge.fragment_script_state_overflow;
    return !state->fragment_parsed;
}

static void runtime_import_map_prepare(ScriptRuntime *runtime)
{
    if (runtime->import_map_prepared) return;
    runtime->import_map_prepared = true;
    if (runtime->document == NULL || runtime->document->html == NULL) return;
    const char *base = js_rt_bridge_calculated_base_url(&runtime->bridge);
    if (base == NULL) return;
    size_t retained = 0;
    unsigned maps = 0;
    lxb_dom_node_t *root = lxb_dom_interface_node(runtime->document->html);
    /* A document too large to scan completely gets no import map rather
       than one that misses a later map. */
    DomDocumentOrderTraversal walk = {
        .next = root, .boundary = root, .visit_limit = 65536u,
    };
    for (lxb_dom_node_t *node = dom_document_order_next(&walk); node != NULL;
         node = dom_document_order_next(&walk)) {
        size_t type_length = 0, tag_length = 0;
        const char *tag = document_element_name(node, &tag_length);
        const char *type = document_attribute(node, "type", &type_length);
        if (node->ns == LXB_NS_HTML
            && tag_length == 6 && tag != NULL && memcmp(tag, "script", 6) == 0
            && type_length == 9 && type != NULL && strncasecmp(type, "importmap", 9) == 0
            && !lxb_dom_element_has_attribute(lxb_dom_interface_element(node),
                (const lxb_char_t *) "src", 3)
            && runtime_import_map_eligible(runtime, node)
            && tilefinch_csp_allows_inline_script(
                &runtime->document->content_security_policy, node)) {
            if (++maps > 32) {
                runtime_import_map_clear(runtime);
                return;
            }
            if (runtime->import_map == NULL) runtime->import_map = budget_calloc(
                runtime->budget, SCRIPT_IMPORT_MAP_ENTRIES, sizeof(*runtime->import_map));
            if (runtime->import_map == NULL
                || !runtime_import_map_parse(runtime, node, base, &retained)) {
                runtime_import_map_clear(runtime);
                JS_FreeValue(runtime->context, JS_GetException(runtime->context));
                return;
            }
        }
    }
    if (walk.exhausted) runtime_import_map_clear(runtime);
}

static const ScriptImportMapEntry *runtime_import_map_match(
    ScriptRuntime *runtime, const char *specifier, const char *referrer)
{
    const ScriptImportMapEntry *best = NULL;
    size_t best_scope = 0, best_key = 0;
    for (size_t i = 0; i < runtime->import_map_count; i++) {
        const ScriptImportMapEntry *entry = &runtime->import_map[i];
        size_t scope = entry->scope == NULL ? 0 : strlen(entry->scope);
        if (scope != 0 && strcmp(entry->scope, referrer) != 0
            && (entry->scope[scope - 1] != '/' || strncmp(entry->scope, referrer, scope) != 0)) continue;
        size_t key = strlen(entry->specifier);
        if (strcmp(entry->specifier, specifier) != 0
            && (entry->specifier[key - 1] != '/' || strncmp(entry->specifier, specifier, key) != 0)) continue;
        if (best == NULL || scope > best_scope || (scope == best_scope && key > best_key)) {
            best = entry; best_scope = scope; best_key = key;
        }
    }
    return best;
}

/* A data: URL is no base for a relative URL and no referrer (Fetch strips
   a local scheme's), so one too long for a URL buffer stands in as
   "data:,": a data: module script may be any length, and its absolute
   imports resolve as from a short one. */
static const char *module_data_url_stand_in(const char *url, size_t limit)
{
    return url != NULL && strlen(url) >= limit
        && strncasecmp(url, "data:", 5) == 0 ? "data:," : url;
}

static char *runtime_module_normalize(JSContext *context,
                                      const char *base_name,
                                      const char *module_name,
                                      void *opaque)
{
    /* QuickJS rejects import() with the pending exception when this
       returns NULL, so every refusal throws: with none pending the promise
       was rejected with the engine's uninitialized marker, which page code
       then read as a TDZ ReferenceError. */
    ScriptRuntime *runtime = opaque;
    if (runtime == NULL || module_name == NULL) {
        JS_ThrowTypeError(context, "module loading is unavailable");
        return NULL;
    }
    size_t parent_index = base_name == NULL || base_name[0] == '<'
        ? SIZE_MAX : runtime_module_index_lookup(runtime, base_name);
    TilefinchCredentialsMode credentials =
        script_runtime_module_credentials(runtime);
    char base[TILEFINCH_URL_SERIALIZED_LIMIT];
    char policy[BROWSER_MODULE_REFERRER_POLICY_LIMIT];
    const char *selected_base = NULL;
    const char *selected_policy = runtime->bridge.referrer_policy;
    if (parent_index != SIZE_MAX) {
        const ScriptModuleBaseEntry *parent =
            &runtime->module_bases[parent_index];
        selected_base = parent->response_url;
        selected_policy = js_rt_runtime_module_referrer_policy_text(
            parent->effective_referrer_policy);
        credentials = parent->credentials;
    } else if (base_name != NULL && base_name[0] != '<') {
        selected_base = base_name;
    } else {
        selected_base = js_rt_bridge_calculated_base_url(&runtime->bridge);
    }
    if (selected_base == NULL) selected_base = runtime->document_url;
    selected_base = module_data_url_stand_in(selected_base, sizeof(base));
    if (selected_policy == NULL) selected_policy = "";
    if (strlen(selected_base) >= sizeof(base)
        || strlen(selected_policy) >= sizeof(policy)) {
        JS_ThrowRangeError(context, "module base URL is too long");
        return NULL;
    }
    snprintf(base, sizeof(base), "%s", selected_base);
    snprintf(policy, sizeof(policy), "%s", selected_policy);
    char resolved[2048];
    /* Frame contexts share the runtime's module loader, not its document
       import map. Until they own separate snapshots, do not resolve a child
       realm's bare names through the top document's declarations. */
    bool document_map = context == runtime->context;
    if (document_map) runtime_import_map_prepare(runtime);
    bool url_like = module_url_like(module_name);
    /* A URL-like specifier the fetcher cannot resolve (a scheme it does not
       know) is looked up in the import map as its own text, as the map
       keeps such a key; unmapped, it fails below and is never fetched. */
    bool url_valid = false;
    if (url_like) {
        size_t name_length = strlen(module_name);
        url_valid = module_blob_url_valid(module_name, name_length);
        if (url_valid) memcpy(resolved, module_name, name_length + 1u);
        else url_valid = fetch_resolve_url(base, module_name, resolved,
                                           sizeof(resolved));
    }
    if (!url_valid && url_like
        && strncasecmp(module_name, "data:", 5) == 0) {
        /* Too long for the URL buffer, and absolute: a data: module is as
           long as its source, so it is taken as it is, unmapped. */
        if (!runtime_module_edge_register(
                runtime, module_name, parent_index,
                parent_index == SIZE_MAX ? base : NULL, policy, credentials,
                NULL)) {
            JS_ThrowRangeError(context, "module metadata limit exceeded");
            return NULL;
        }
        return js_strdup(context, module_name);
    }
    const char *specifier = url_valid ? resolved : module_name;
    const ScriptImportMapEntry *mapping = document_map
        ? runtime_import_map_match(runtime, specifier, base) : NULL;
    if (mapping != NULL) {
        size_t key = strlen(mapping->specifier);
        char mapped[2048];
        bool okay = mapping->address != NULL;
        if (okay && mapping->specifier[key - 1] == '/') {
            okay = fetch_resolve_url(mapping->address, specifier + key,
                mapped, sizeof(mapped))
                && strncmp(mapped, mapping->address, strlen(mapping->address)) == 0;
        } else if (okay) snprintf(mapped, sizeof(mapped), "%s", mapping->address);
        if (!okay) {
            JS_ThrowTypeError(context, "module specifier blocked by import map");
            return NULL;
        }
        snprintf(resolved, sizeof(resolved), "%s", mapped);
    } else if (!url_valid) {
        JS_ThrowTypeError(context, url_like ? "invalid module specifier URL"
                                            : "unmapped bare module specifier");
        return NULL;
    }
    /* A request with no module parent comes from a classic script (or a
       host evaluation); its base URL is the request's referrer. */
    if (!runtime_module_edge_register(
            runtime, resolved, parent_index,
            parent_index == SIZE_MAX ? base : NULL, policy, credentials,
            NULL)) {
        JS_ThrowRangeError(context, "module metadata limit exceeded");
        return NULL;
    }
    return js_strdup(context, resolved);
}

/* Forgets a request that ran nothing. A data: URL is stored whole, so
   refused ones would hold their bytes until the page goes; a short one stays
   as any failed module's does. Only the last entry can go: the others are
   named by index. */
static void runtime_module_edge_discard(ScriptRuntime *runtime, size_t index)
{
    if (index + 1u != runtime->module_base_count) return;
    ScriptModuleBaseEntry *entry = &runtime->module_bases[index];
    if (strlen(entry->request_url) < TILEFINCH_URL_SERIALIZED_LIMIT) return;
    budget_free(runtime->budget, entry->request_url);
    budget_free(runtime->budget, entry->response_url);
    budget_free(runtime->budget, entry->classic_referrer_url);
    *entry = (ScriptModuleBaseEntry) {0};
    runtime->module_base_count--;
}

/* Charges the source of a module that came from no server to the script
   quota and records its response URL. False with an exception thrown. */
static bool runtime_module_local_admit(
    ScriptRuntime *runtime, JSContext *context, size_t module_index,
    size_t source_length, const char *response_url)
{
    ScriptQuotaReservation quota = {0};
    if (js_rt_bridge_script_quota_reserve_known(
            &runtime->bridge, SCRIPT_QUOTA_NEW_EXECUTABLE, source_length,
            &quota) != SCRIPT_QUOTA_RESERVE_GRANTED
        || !js_rt_bridge_script_quota_commit(&runtime->bridge, &quota,
                                             source_length)) {
        js_rt_bridge_script_quota_abort(&runtime->bridge, &quota);
        runtime->module_host_failures++;
        JS_ThrowRangeError(context, "script limit exceeded");
        return false;
    }
    if (!runtime_module_response_register(runtime, module_index,
                                          response_url, "")) {
        runtime->module_host_failures++;
        JS_ThrowRangeError(context, "module metadata limit exceeded");
        return false;
    }
    return true;
}

/* Compiles the source of a blob: or data: URL's module. `meta_url` is its
   import.meta.url. */
static JSModuleDef *runtime_module_compile_local(
    ScriptRuntime *runtime, JSContext *context, size_t module_index,
    const char *source, size_t source_length, const char *module_name,
    const char *response_url, const char *meta_url)
{
    if (!runtime_module_local_admit(runtime, context, module_index,
                                    source_length, response_url)) return NULL;
    bool admitted = false;
    script_runtime_note_script_source(runtime, source_length, source_length);
    JSValue compiled = js_rt_module_compile_external(
        runtime, context, source, source_length, module_name, response_url,
        true, &runtime->result, &admitted);
    if (!admitted) {
        runtime->module_host_failures++;
        JS_ThrowRangeError(context, "%s", runtime->result.error);
        return NULL;
    }
    if (JS_IsException(compiled)
        || !js_rt_module_set_import_meta(context, compiled, meta_url,
                                         false)) {
        JS_FreeValue(context, compiled);
        return NULL;
    }
    JSModuleDef *module = JS_VALUE_GET_PTR(compiled);
    JS_FreeValue(context, compiled);
    return module;
}

/* A JSON MIME type's essence: application/json, text/json or any +json. */
static bool module_json_mime_type(const char *type)
{
    size_t length = strcspn(type, "; \t");
    return (length == 16u && strncasecmp(type, "application/json", 16) == 0)
        || (length == 9u && strncasecmp(type, "text/json", 9) == 0)
        || (length > 5u && memchr(type, '/', length - 5u) != NULL
            && strncasecmp(type + length - 5u, "+json", 5) == 0);
}

static int module_json_initialize(JSContext *context, JSModuleDef *module)
{
    return JS_SetModuleExport(context, module, "default",
                              JS_GetModulePrivateValue(context, module));
}

/* A module whose default export is the parsed text (NUL-terminated). */
static JSModuleDef *module_json_create(JSContext *context, const char *name,
                                       const char *source, size_t length)
{
    /* JSON.parse takes no byte order mark; decoding the file drops one. */
    if (length >= 3u && memcmp(source, "\xef\xbb\xbf", 3) == 0) {
        source += 3;
        length -= 3u;
    }
    JSValue value = JS_ParseJSON(context, source, length, "<json module>");
    if (JS_IsException(value)) return NULL;
    JSModuleDef *module = JS_NewCModule(context, name,
                                        module_json_initialize);
    if (module == NULL
        || JS_AddModuleExport(context, module, "default") < 0) {
        JS_FreeValue(context, value);
        return NULL;
    }
    JS_SetModulePrivateValue(context, module, value);
    return module;
}

/* Only `type: "json"` is understood; any other attribute or type fails the
   import rather than run the file as a script. */
static int runtime_module_check_attributes(JSContext *context, void *opaque,
                                           JSValueConst attributes)
{
    (void) opaque;
    JSPropertyEnum *names = NULL;
    uint32_t count = 0;
    if (JS_GetOwnPropertyNames(context, &names, &count, attributes,
                               JS_GPN_STRING_MASK) < 0) return -1;
    bool known = true;
    for (uint32_t i = 0; known && i < count; i++) {
        const char *name = JS_AtomToCString(context, names[i].atom);
        if (name == NULL) { known = false; break; }
        JSValue value = JS_GetProperty(context, attributes, names[i].atom);
        if (JS_IsException(value)) {
            JS_FreeCString(context, name);
            known = false;
            break;
        }
        const char *text = JS_ToCString(context, value);
        known = text != NULL && strcmp(name, "type") == 0
            && strcmp(text, "json") == 0;
        JS_FreeCString(context, text);
        JS_FreeCString(context, name);
        JS_FreeValue(context, value);
    }
    JS_FreePropertyEnum(context, names, count);
    if (known) return 0;
    if (!JS_HasException(context)) {
        JS_ThrowTypeError(context, "unsupported import attribute");
    }
    return -1;
}

/* 1 when the import's attributes ask for JSON, 0 when not, -1 on error. */
static int module_attributes_json(JSContext *context, JSValueConst attributes)
{
    if (!JS_IsObject(attributes)) return 0;
    JSValue type = JS_GetPropertyStr(context, attributes, "type");
    if (JS_IsException(type)) return -1;
    int json = 0;
    if (JS_IsString(type)) {
        const char *text = JS_ToCString(context, type);
        if (text == NULL) {
            JS_FreeValue(context, type);
            return -1;
        }
        json = strcmp(text, "json") == 0;
        JS_FreeCString(context, text);
    }
    JS_FreeValue(context, type);
    return json;
}

static JSModuleDef *runtime_module_load_data_url(
    ScriptRuntime *runtime, JSContext *context, size_t module_index,
    const char *module_name, bool json)
{
    unsigned char *source = NULL;
    size_t source_length = 0;
    char media_type[128];
    /* A page's <script> of the same URL has its own use of the entry. */
    bool loaded = runtime->module_bases[module_index].response_url != NULL;
    size_t maximum = runtime->bridge.maximum_script_file_bytes != 0
        ? runtime->bridge.maximum_script_file_bytes : 4u * 1024u * 1024u;
    if ((runtime->document != NULL
         && !tilefinch_csp_allows_request_granted(
                &runtime->document->content_security_policy,
                TILEFINCH_DESTINATION_SCRIPT, "data:,",
                runtime->module_bases[module_index].csp_grant))
        || data_url_decode(runtime->budget, module_name,
                           strcspn(module_name, "#"),
                           maximum, &source, &source_length, media_type,
                           sizeof(media_type)) != DATA_URL_DECODED
        || !(json ? module_json_mime_type(media_type)
                  : script_module_mime_type_allowed(media_type))) {
        budget_free(runtime->budget, source);
        runtime->module_host_failures++;
        if (!loaded) runtime_module_edge_discard(runtime, module_index);
        JS_ThrowTypeError(context, "could not load a data: module");
        return NULL;
    }
    const char *response_url = module_data_url_stand_in(
        module_name, TILEFINCH_URL_SERIALIZED_LIMIT);
    JSModuleDef *module = !json
        ? runtime_module_compile_local(
              runtime, context, module_index, (const char *) source,
              source_length, module_name, response_url, module_name)
        : runtime_module_local_admit(runtime, context, module_index,
                                     source_length, response_url)
        ? module_json_create(context, module_name, (const char *) source,
                             source_length)
        : NULL;
    budget_free(runtime->budget, source);
    /* JSON imports nothing, so no other entry names its own by index. */
    if ((module == NULL || json) && !loaded)
        runtime_module_edge_discard(runtime, module_index);
    return module;
}

static JSModuleDef *runtime_module_load_record(JSContext *context,
                                               const char *module_name,
                                               void *opaque,
                                               JSValueConst attributes)
{
    ScriptRuntime *runtime = opaque;
    if (runtime->module_load == NULL) {
        runtime->module_host_failures++;
        JS_ThrowReferenceError(context, "module loading is disabled");
        return NULL;
    }
    size_t module_index = runtime_module_index_lookup(runtime, module_name);
    if (module_index == SIZE_MAX) {
        runtime->module_host_failures++;
        JS_ThrowReferenceError(context,
                               "module metadata is missing for '%s'",
                               module_name);
        return NULL;
    }
    int json = module_attributes_json(context, attributes);
    if (json < 0) return NULL;
    if (strncasecmp(module_name, "data:", 5) == 0)
        return runtime_module_load_data_url(runtime, context, module_index,
                                            module_name, json != 0);
    if (json != 0) {
        /* The fetch paths admit scripts alone. */
        runtime->module_host_failures++;
        JS_ThrowTypeError(context, "could not load JSON module '%s'",
                          module_name);
        return NULL;
    }
    uint16_t stored_parent_index =
        runtime->module_bases[module_index].parent_index;
    size_t parent_index = stored_parent_index;
    const ScriptModuleBaseEntry *entry = &runtime->module_bases[module_index];
    const char *referrer = entry->classic_referrer_url;
    if (stored_parent_index != UINT16_MAX
        && parent_index < runtime->module_base_count) {
        referrer = runtime->module_bases[parent_index].response_url;
    }
    if (referrer == NULL) {
        runtime->module_host_failures++;
        JS_ThrowReferenceError(context,
                               "module referrer is missing for '%s'",
                               module_name);
        return NULL;
    }
    char request_url[TILEFINCH_URL_SERIALIZED_LIMIT];
    char referrer_url[TILEFINCH_URL_SERIALIZED_LIMIT];
    char referrer_policy[BROWSER_MODULE_REFERRER_POLICY_LIMIT];
    const char *entry_policy = js_rt_runtime_module_referrer_policy_text(
        entry->effective_referrer_policy);
    referrer = module_data_url_stand_in(referrer, sizeof(referrer_url));
    if (strlen(entry->request_url) >= sizeof(request_url)
        || strlen(referrer) >= sizeof(referrer_url)
        || entry_policy == NULL
        || strlen(entry_policy) >= sizeof(referrer_policy)) {
        runtime->module_host_failures++;
        JS_ThrowRangeError(context, "module request metadata is too large");
        return NULL;
    }
    snprintf(request_url, sizeof(request_url), "%s", entry->request_url);
    snprintf(referrer_url, sizeof(referrer_url), "%s", referrer);
    snprintf(referrer_policy, sizeof(referrer_policy), "%s",
             entry_policy);
    TilefinchCredentialsMode credentials = entry->credentials;
    ScriptModuleLoadRequest request = {
        .request_url = request_url,
        .referrer_url = referrer_url,
        .referrer_policy = referrer_policy,
        .csp_grant = entry->csp_grant,
        .credentials = credentials
    };
    runtime->active_module_credentials = credentials;
    if (tilefinch_trace_module_order()) {
        fprintf(stderr, "tilefinch: module-load %s <- %s\n", request_url,
                referrer_url);
    }
    if (strncasecmp(request_url, "blob:", 5) == 0) {
        if (runtime->document != NULL
            && !tilefinch_csp_allows_request_granted(
                   &runtime->document->content_security_policy,
                   TILEFINCH_DESTINATION_SCRIPT, request_url,
                   entry->csp_grant)) {
            runtime->module_host_failures++;
            JS_ThrowReferenceError(context, "could not load module '%s'",
                                   module_name);
            return NULL;
        }
        JSValue global = JS_GetGlobalObject(context);
        JSValue lookup = JS_IsException(global)
            ? JS_EXCEPTION : JS_GetPropertyStr(context, global,
                                               "__tilefinchBlobForURL");
        JSValue to_text = JS_IsException(lookup)
            ? JS_EXCEPTION : JS_GetPropertyStr(context, global,
                                               "__tilefinchBlobText");
        JS_FreeValue(context, global);
        JSValue url_arg = JS_IsException(to_text)
            ? JS_EXCEPTION : JS_NewString(context, request_url);
        JSValue blob = !JS_IsException(url_arg) && JS_IsFunction(context, lookup)
            ? JS_Call(context, lookup, JS_UNDEFINED, 1, &url_arg)
            : JS_IsException(url_arg) ? JS_EXCEPTION : JS_NULL;
        JS_FreeValue(context, url_arg);
        JS_FreeValue(context, lookup);
        if (JS_IsException(blob) || JS_IsNull(blob) || JS_IsUndefined(blob)
            || !JS_IsFunction(context, to_text)) {
            if (JS_HasException(context))
                JS_FreeValue(context, JS_GetException(context));
            JS_FreeValue(context, blob);
            JS_FreeValue(context, to_text);
            runtime->module_host_failures++;
            JS_ThrowReferenceError(context, "could not load module '%s'",
                                   module_name);
            return NULL;
        }
        JSValue type_val = JS_GetPropertyStr(context, blob, "type");
        if (JS_IsException(type_val)) {
            JS_FreeValue(context, blob);
            JS_FreeValue(context, to_text);
            runtime->module_host_failures++;
            return NULL;
        }
        JSValue size_val = JS_GetPropertyStr(context, blob, "size");
        if (JS_IsException(size_val)) {
            JS_FreeValue(context, type_val);
            JS_FreeValue(context, blob);
            JS_FreeValue(context, to_text);
            runtime->module_host_failures++;
            return NULL;
        }
        const char *mime = JS_IsString(type_val)
            ? JS_ToCString(context, type_val) : NULL;
        bool mime_threw = JS_IsString(type_val) && mime == NULL;
        int64_t blob_size = -1;
        size_t max_blob_bytes = runtime->bridge.maximum_script_file_bytes != 0
            ? runtime->bridge.maximum_script_file_bytes : (4u * 1024u * 1024u);
        bool size_ok = !mime_threw
            && JS_ToInt64(context, &blob_size, size_val) == 0
            && blob_size >= 0
            && (size_t) blob_size <= max_blob_bytes;
        bool mime_ok = !mime_threw && module_blob_mime_allowed(mime);
        JS_FreeCString(context, mime);
        JS_FreeValue(context, type_val);
        JS_FreeValue(context, size_val);
        if (!size_ok || !mime_ok) {
            JS_FreeValue(context, blob);
            JS_FreeValue(context, to_text);
            runtime->module_host_failures++;
            if (!JS_HasException(context)) {
                JS_ThrowTypeError(context, "could not load module '%s'",
                                  module_name);
            }
            return NULL;
        }
        JSValue enc = JS_NewString(context, "utf-8");
        JSValue args[2] = { blob, enc };
        JSValue text_val = JS_IsException(enc)
            ? JS_EXCEPTION
            : JS_Call(context, to_text, JS_UNDEFINED, 2, args);
        JS_FreeValue(context, enc);
        JS_FreeValue(context, blob);
        JS_FreeValue(context, to_text);
        if (JS_IsException(text_val) || !JS_IsString(text_val)) {
            if (JS_IsException(text_val))
                JS_FreeValue(context, JS_GetException(context));
            JS_FreeValue(context, text_val);
            runtime->module_host_failures++;
            JS_ThrowReferenceError(context, "could not load module '%s'",
                                   module_name);
            return NULL;
        }
        size_t source_length = 0;
        const char *source = JS_ToCStringLen(context, &source_length, text_val);
        JSModuleDef *module = source == NULL ? NULL
            : runtime_module_compile_local(runtime, context, module_index,
                  source, source_length, module_name, request_url,
                  request_url);
        JS_FreeCString(context, source);
        JS_FreeValue(context, text_val);
        return module;
    }
    ScriptModuleLoadResult loaded = {0};
    uint64_t fetch_started_ns = js_rt_monotonic_time_ns();
    bool fetched = runtime->module_load(runtime->module_opaque, &request,
                                        &loaded);
    runtime->result.module_fetch_us +=
        (js_rt_monotonic_time_ns() - fetch_started_ns) / 1000u;
    if (!fetched
        || loaded.source == NULL || loaded.response_url == NULL
        || loaded.response_url[0] == '\0'
        || memchr(loaded.response_referrer_policy, '\0',
                  sizeof(loaded.response_referrer_policy)) == NULL) {
        if (runtime->module_release != NULL
            && (loaded.source != NULL || loaded.response_url != NULL)) {
            runtime->module_release(runtime->module_opaque, &loaded);
        }
        runtime->module_host_failures++;
        JS_ThrowReferenceError(context, "could not load module '%s'",
                               module_name);
        return NULL;
    }
    bool registered = runtime_module_response_register(
        runtime, module_index, loaded.response_url,
        loaded.response_referrer_policy);
    if (!registered) {
        if (runtime->module_release != NULL) {
            runtime->module_release(runtime->module_opaque, &loaded);
        }
        runtime->module_host_failures++;
        JS_ThrowRangeError(context, "module metadata limit exceeded");
        return NULL;
    }
    bool admitted = false;
    uint64_t compile_started_ns = js_rt_monotonic_time_ns();
    uint64_t nested_before_ns = runtime->module_nested_ns;
    size_t restores_before = runtime->result.module_bytecode_cache_hits;
    script_runtime_note_script_source(
        runtime, loaded.source_length, loaded.source_length);
    JSValue compiled = js_rt_module_compile_external(
        runtime, context, loaded.source, loaded.source_length, module_name,
        loaded.response_url, loaded.response_no_store, &runtime->result,
        &admitted);
    /* Restores are timed as module_bytecode_restore_us. Exclusive of the
       imports this compile loaded (each counts its own compile). */
    if (runtime->result.module_bytecode_cache_hits == restores_before) {
        uint64_t elapsed_ns = js_rt_monotonic_time_ns() - compile_started_ns;
        uint64_t nested_ns = runtime->module_nested_ns - nested_before_ns;
        runtime->result.module_compile_us +=
            (elapsed_ns > nested_ns ? elapsed_ns - nested_ns : 0) / 1000u;
        runtime->result.module_compile_count++;
    }
    if (!admitted) {
        if (runtime->module_release != NULL) {
            runtime->module_release(runtime->module_opaque, &loaded);
        }
        runtime->module_host_failures++;
        JS_ThrowRangeError(context, "%s", runtime->result.error);
        return NULL;
    }
    if (JS_IsException(compiled)) {
        if (runtime->module_release != NULL) {
            runtime->module_release(runtime->module_opaque, &loaded);
        }
        JS_FreeValue(context, compiled);
        return NULL;
    }
    const char *response_url = js_rt_runtime_module_base_lookup(
        runtime, module_name);
    bool meta_set = response_url != NULL
        && js_rt_module_set_import_meta(context, compiled, response_url, false);
    if (runtime->module_release != NULL) {
        runtime->module_release(runtime->module_opaque, &loaded);
    }
    if (!meta_set) {
        JS_FreeValue(context, compiled);
        return NULL;
    }
    JSModuleDef *module = JS_VALUE_GET_PTR(compiled);
    JS_FreeValue(context, compiled);
    return module;
}

/* Charges one nested load to the importer's nested total. The load's own
   imports were added to that total while it ran, but they are already inside
   its wall time, so the total becomes its value before the load plus the
   load's inclusive time: every importer up the chain subtracts each
   descendant exactly once. */
static JSModuleDef *runtime_module_load_timed(JSContext *context,
                                              const char *module_name,
                                              void *opaque,
                                              JSValueConst attributes)
{
    ScriptRuntime *runtime = opaque;
    uint64_t nested_before_ns =
        runtime == NULL ? 0 : runtime->module_nested_ns;
    uint64_t started_ns = js_rt_monotonic_time_ns();
    JSModuleDef *module = runtime_module_load_record(
        context, module_name, opaque, attributes);
    if (runtime != NULL) {
        runtime->module_nested_ns = nested_before_ns
            + (js_rt_monotonic_time_ns() - started_ns);
    }
    return module;
}

static JSModuleDef *runtime_module_loader(JSContext *context,
                                          const char *module_name,
                                          void *opaque,
                                          JSValueConst attributes)
{
    /* QuickJS resolves a module's imports inside the JS_Eval that compiled
       it, i.e. while that module's strip flag is still installed. Nothing
       loaded or run from here inherits it; the dependency's own compile
       chooses its flag. */
    JSRuntime *js_runtime = JS_GetRuntime(context);
    int previous_strip = JS_GetStripInfo(js_runtime);
    JS_SetStripInfo(js_runtime, 0);
    JSModuleDef *module = runtime_module_load_timed(
        context, module_name, opaque, attributes);
    JS_SetStripInfo(js_runtime, previous_strip);
    return module;
}

void js_rt_runtime_module_metadata_clear(ScriptRuntime *runtime)
{
    if (runtime == NULL) return;
    runtime_import_map_clear(runtime);
    for (size_t i = 0; i < runtime->module_base_count; i++) {
        budget_free(runtime->budget, runtime->module_bases[i].response_url);
        budget_free(runtime->budget, runtime->module_bases[i].request_url);
        budget_free(runtime->budget,
                    runtime->module_bases[i].classic_referrer_url);
    }
    budget_free(runtime->budget, runtime->module_bases);
    runtime->module_bases = NULL;
    runtime->module_base_count = 0;
    runtime->module_base_capacity = 0;
}

void script_runtime_set_module_loader(
    ScriptRuntime *runtime, ScriptModuleLoadCallback load,
    ScriptModuleFreeCallback release, void *opaque)
{
    script_runtime_set_module_loader_owned(runtime, load, release, opaque,
                                           NULL);
}

void script_runtime_set_module_loader_owned(
    ScriptRuntime *runtime, ScriptModuleLoadCallback load,
    ScriptModuleFreeCallback release, void *opaque,
    ScriptModuleOpaqueDestroyCallback destroy_opaque)
{
    if (runtime == NULL) return;
    if (runtime->module_opaque_destroy != NULL
        && runtime->module_opaque != opaque) {
        runtime->module_opaque_destroy(runtime->module_opaque);
    }
    runtime->module_load = load;
    runtime->module_release = release;
    runtime->module_opaque = opaque;
    runtime->module_opaque_destroy = destroy_opaque;
    JS_SetModuleLoaderFunc2(runtime->runtime,
                            load == NULL ? NULL : runtime_module_normalize,
                            load == NULL ? NULL : runtime_module_loader,
                            load == NULL ? NULL
                                : runtime_module_check_attributes,
                            load == NULL ? NULL : runtime);
}

void *script_runtime_module_loader_opaque(
    const ScriptRuntime *runtime, ScriptModuleLoadCallback load)
{
    return runtime != NULL && load != NULL && runtime->module_load == load
        ? runtime->module_opaque : NULL;
}

#ifndef TILEFINCH_NO_TRACE
/* Site-census diagnosis (TILEFINCH_TRACE_CENSUS): one line per classic
   external-script bytecode lookup and per store attempt. Lab builds only. */
static void census_trace_classic_bytecode(const char *record,
                                          const char *result, size_t bytes,
                                          size_t bytecode, uint32_t ordinal,
                                          const char *url)
{
    if (!tilefinch_trace_census()) return;
    printf("census-bytecode-%s result=%s bytes=%zu bytecode=%zu ordinal=%u "
           "url=%.300s\n", record, result, bytes, bytecode,
           (unsigned) ordinal, url == NULL ? "" : url);
}
#define CENSUS_TRACE_CLASSIC_BYTECODE(record, result, bytes, bytecode,    \
                                      ordinal, url)                        \
    census_trace_classic_bytecode(record, result, bytes, bytecode,         \
                                  ordinal, url)
#else
#define CENSUS_TRACE_CLASSIC_BYTECODE(record, result, bytes, bytecode,    \
                                      ordinal, url)                        \
    ((void) 0)
#endif

/*
 * Classic external-script bytecode (the session's CLASSIC table). Keyed like
 * a module: compile name, request URL (the HTTP cache key), top-level site,
 * ResourceLoader segment ordinal, compile type and the SHA-256 of the exact
 * bytes compiled. The lookup sits after fetching and every CSP, SRI, MIME
 * and quota check, and a hit passes the same compile-admission size policy
 * as a compile. An opaque-origin realm has no partition to key by.
 */
static bool classic_bytecode_key_init(
    ScriptRuntime *runtime, BrowserScriptBytecodeKey *key,
    char partition[TILEFINCH_ORIGIN_SERIALIZED_LIMIT], const char *source,
    size_t source_length, const char *name, const char *cache_url,
    uint32_t ordinal)
{
    memset(key, 0, sizeof(*key));
    if (runtime->session == NULL || source == NULL || source_length == 0
        || name == NULL || name[0] == '\0' || cache_url == NULL
        || cache_url[0] == '\0'
        || runtime->session->maximum_classic_bytecode_bytes == 0
        /* Not network responses: a data: script's URL is its source and a
           blob: URL is minted afresh by every page that makes one. */
        || strncasecmp(cache_url, "data:", 5) == 0
        || strncasecmp(cache_url, "blob:", 5) == 0
        || script_runtime_origin_is_opaque(runtime)
        || runtime->bridge.top_level_url == NULL
        || !tilefinch_url_site_key(runtime->bridge.top_level_url, partition,
                                   TILEFINCH_ORIGIN_SERIALIZED_LIMIT)) {
        return false;
    }
    if (runtime->module_bytecode_generation == 0) {
        runtime->module_bytecode_generation =
            browser_session_module_bytecode_generation(runtime->session);
    }
    *key = (BrowserScriptBytecodeKey) {
        .module_name = name,
        .response_url = cache_url,
        .partition_key = partition,
        .source = (const unsigned char *) source,
        .source_length = source_length,
        .compile_flags = (uint32_t) JS_EVAL_TYPE_GLOBAL,
        .ordinal = ordinal
    };
    return true;
}

/*
 * Deferred classic stores.
 *
 * Serializing a compiled script (JS_WriteObject) and copying it into the
 * table used to sit between a script's compile and its execution, on the
 * load's critical path: 141 ms of host time across the census corpus on a
 * first visit, an estimated two seconds or more on the PSP for one large
 * news page. Now the load only queues the store: it digests the source
 * (the key needs the exact bytes, which are not kept) and retains the
 * compiled top-level function, which QuickJS would otherwise free once the
 * script has run. Idle work (script_runtime_store_pending_bytecode)
 * serializes one queued script per turn into the table.
 *
 * The retained function is the cheapest thing that can still be
 * serialized: no source copy, no early serialization. Its functions are
 * shared with the closures the script created, so it keeps alive only the
 * parts of the script nothing else references (typically the top level and
 * run-once wrappers). Lazily compiled functions the script called during
 * the load are serialized with their bodies (they would otherwise be
 * written as stubs that compile on first call): the same functions from the
 * same bytes, compiled earlier.
 *
 * The queue belongs to the realm and dies with it. A page left (or a realm
 * replaced) before its idle turns stored everything still holds valid
 * compiles, so teardown stores the oldest of them up to
 * SCRIPT_BYTECODE_TEARDOWN_FLUSH_BYTES of source and drops the rest: that
 * bounds what the next navigation pays (serialization is the cheap part of
 * a store; the source digest was taken during the load). A cache clear
 * (the session's epoch moves), JavaScript heap pressure, and a queue that
 * would exceed the table's ceiling or entry count drop queued stores too.
 *
 * Module compiles share the queue. A classic compile that finds it full is
 * skipped; a module compile stores the oldest queued entry first
 * (pending_bytecode_enqueue_module).
 */
typedef struct ScriptBytecodePending {
    JSValue compiled;
    /* "name\0url\0partition\0" in one allocation. */
    char *strings;
    const char *url;
    const char *partition;
    size_t source_length;
    uint32_t ordinal;
    uint32_t compile_flags;
    uint32_t epoch;
    BrowserScriptBytecodeKind kind;
    uint8_t source_digest[32];
} ScriptBytecodePending;

#define SCRIPT_BYTECODE_PENDING_LIMIT BROWSER_SCRIPT_BYTECODE_ENTRIES

static void pending_bytecode_release(ScriptRuntime *runtime,
                                     ScriptBytecodePending *entry,
                                     const char *reason)
{
    if (reason != NULL) {
        if (entry->kind == BROWSER_SCRIPT_BYTECODE_MODULE) {
            runtime->result.module_bytecode_cache_admission_skips++;
        } else {
            runtime->result.external_script_bytecode_deferred_dropped++;
            CENSUS_TRACE_CLASSIC_BYTECODE("store", reason, entry->source_length,
                                          0, entry->ordinal, entry->url);
        }
    }
    (void) reason;
    JS_FreeValue(runtime->context, entry->compiled);
    budget_free(runtime->budget, entry->strings);
    runtime->bytecode_pending_bytes -=
        entry->source_length <= runtime->bytecode_pending_bytes
            ? entry->source_length : runtime->bytecode_pending_bytes;
}

/* Removes queue entry `at`, keeping the rest in order (oldest first). */
static void pending_bytecode_remove(ScriptRuntime *runtime, size_t at,
                                    const char *reason)
{
    ScriptBytecodePending *queue = runtime->bytecode_pending;
    pending_bytecode_release(runtime, &queue[at], reason);
    memmove(&queue[at], &queue[at + 1u],
            (runtime->bytecode_pending_count - at - 1u) * sizeof(*queue));
    runtime->bytecode_pending_count--;
}

/* An empty queue holds no memory. */
static void pending_bytecode_trim(ScriptRuntime *runtime)
{
    if (runtime->bytecode_pending_count != 0) return;
    budget_free(runtime->budget, runtime->bytecode_pending);
    runtime->bytecode_pending = NULL;
    runtime->bytecode_pending_bytes = 0;
}

void script_runtime_drop_pending_bytecode(ScriptRuntime *runtime,
                                          const char *reason)
{
    if (runtime == NULL || runtime->context == NULL) return;
    while (runtime->bytecode_pending_count != 0)
        pending_bytecode_remove(runtime, runtime->bytecode_pending_count - 1u,
                                reason);
    pending_bytecode_trim(runtime);
}

size_t script_runtime_pending_bytecode_count(const ScriptRuntime *runtime)
{
    return runtime == NULL ? 0 : runtime->bytecode_pending_count;
}

static size_t pending_bytecode_heap_reserve(size_t source_length);

size_t script_runtime_release_pending_bytecode_for_heap(
    ScriptRuntime *runtime, bool growth_refused)
{
    if (runtime == NULL || runtime->context == NULL
        || runtime->bytecode_pending_count == 0
        || runtime->bytecode_pending_busy) return 0;
    size_t dropped = 0;
    /* A queued compile pins its whole function tree, including the code of
       every function the page never called, until idle work stores it. A
       busy page may give idle work no turn before it runs short, and the
       next store's own check comes only with the next script. Once the
       store would be skipped anyway (the same reserve
       pending_bytecode_store_oldest checks), or the page has already been
       refused memory, the page needs the heap more than the table needs
       the entry. Oldest first, as the store-time check drops them. */
    size_t at = 0;
    while (at < runtime->bytecode_pending_count) {
        if (growth_refused
            || script_runtime_heap_available(runtime)
                   < pending_bytecode_heap_reserve(
                         runtime->bytecode_pending[at].source_length)) {
            pending_bytecode_remove(runtime, at,
                                    growth_refused ? "drop-heap-refused"
                                                   : "drop-heap-pressure");
            dropped++;
        } else {
            at++;
        }
    }
    pending_bytecode_trim(runtime);
    return dropped;
}

static bool pending_bytecode_same_record(const ScriptBytecodePending *entry,
                                         BrowserScriptBytecodeKind kind,
                                         const BrowserScriptBytecodeKey *key)
{
    return entry->kind == kind
        && entry->ordinal == key->ordinal
        && strcmp(entry->strings, key->module_name) == 0
        && strcmp(entry->url, key->response_url) == 0
        && strcmp(entry->partition, key->partition_key) == 0;
}

static bool pending_bytecode_key_digest(BrowserScriptBytecodeKey *key)
{
    if (!key->digest_ready)
        key->digest_ready = key->source != NULL && tilefinch_sha256_digest(
            key->source, key->source_length, key->source_digest);
    return key->digest_ready;
}

/* The queued compile of exactly this key, or JS_UNDEFINED. */
static JSValue pending_bytecode_lookup(ScriptRuntime *runtime,
                                       BrowserScriptBytecodeKey *key)
{
    for (size_t i = 0; i < runtime->bytecode_pending_count; i++) {
        ScriptBytecodePending *entry = &runtime->bytecode_pending[i];
        if (!pending_bytecode_same_record(entry,
                                          BROWSER_SCRIPT_BYTECODE_CLASSIC, key))
            continue;
        if (entry->source_length != key->source_length
            || entry->compile_flags != key->compile_flags
            || entry->epoch != runtime->session->script_bytecode_epoch
            || !pending_bytecode_key_digest(key)
            || memcmp(entry->source_digest, key->source_digest,
                      sizeof(entry->source_digest)) != 0)
            return JS_UNDEFINED;
        return JS_DupValue(runtime->context, entry->compiled);
    }
    return JS_UNDEFINED;
}

/* Heap the realm keeps free while a store is queued or serialized: the
   module store's reserve. */
static size_t pending_bytecode_heap_reserve(size_t source_length)
{
    return script_admission_work_reserve(
        source_length, SCRIPT_ADMISSION_STORE_HEAP_MULTIPLIER, SIZE_MAX);
}

/* Largest classic script source whose compile is queued for the table. A
   queued compile keeps the script's whole function tree in the realm heap
   until idle work stores it, and storing it needs about four times its
   source of heap more. Above this size that is a large share of a 5 MiB
   realm on exactly the pages that load such bundles: on the second site
   census no store above it ever completed, at any table ceiling, and
   queuing gitlab's 1.4 MB bundle moved its realm's out-of-memory point. */
#define CLASSIC_BYTECODE_ENTRY_SOURCE_LIMIT (768u * 1024u)

/* Queues a freshly compiled classic script's store. Skipped, never
   affecting the script, when the realm or the table has no room for it. A
   no-store response (`no_store`) runs from source every time: no-store
   asks that the response not be kept, and its bytecode carries its source
   text for Function.prototype.toString. */
static void classic_bytecode_store(ScriptRuntime *runtime,
                                   BrowserScriptBytecodeKey *key,
                                   JSValueConst compiled, bool no_store)
{
    uint64_t started_ns = js_rt_monotonic_time_ns();
    size_t source_length = key->source_length;
    size_t heap_reserve = pending_bytecode_heap_reserve(source_length);
    /* The copy lands in the page Budget, which keeps the presentation
       reserve. */
    const size_t budget_reserve = SCRIPT_ADMISSION_PRESENTATION_RESERVE_BYTES;
    size_t budget_left = budget_remaining(runtime->session->budget);
    /* Classic bytecode keeps each function's source text, so it is never
       much smaller than the source (1.0-1.4x across the site census):
       checking that much room first avoids a serialization put() refuses.
       Scripts already queued will need their room too. */
    size_t minimum_bytecode = source_length;
    size_t queued = runtime->bytecode_pending_bytes;
    /* A queued store holds JavaScript heap: give it back before the page
       runs short, oldest first. */
    while (runtime->bytecode_pending_count != 0
           && script_runtime_heap_available(runtime) < heap_reserve) {
        pending_bytecode_remove(runtime, 0, "drop-heap-pressure");
        pending_bytecode_trim(runtime);
        queued = runtime->bytecode_pending_bytes;
    }
    const char *skip = NULL;
    if (no_store) {
        skip = "skip-no-store";
    } else if (source_length > CLASSIC_BYTECODE_ENTRY_SOURCE_LIMIT) {
        skip = "skip-entry-size";
    } else if (script_runtime_heap_available(runtime) < heap_reserve) {
        skip = "skip-heap-reserve";
    } else if (budget_left < budget_reserve
               || minimum_bytecode > budget_left - budget_reserve) {
        skip = "skip-budget-reserve";
    } else if (runtime->bytecode_pending_count
                   >= SCRIPT_BYTECODE_PENDING_LIMIT
               || queued > SIZE_MAX - minimum_bytecode
               || !browser_session_script_bytecode_may_fit(
                   runtime->session, BROWSER_SCRIPT_BYTECODE_CLASSIC, key,
                   minimum_bytecode + queued,
                   runtime->module_bytecode_generation)) {
        skip = "skip-table-full";
    }
    ScriptBytecodePending *slot = NULL;
    char *strings = NULL;
    if (skip == NULL && !pending_bytecode_key_digest(key))
        skip = "skip-digest";
    if (skip == NULL) {
        size_t name = strlen(key->module_name) + 1u;
        size_t url = strlen(key->response_url) + 1u;
        size_t partition = strlen(key->partition_key) + 1u;
        if (runtime->bytecode_pending == NULL)
            runtime->bytecode_pending = budget_malloc_category(
                runtime->budget, BUDGET_CATEGORY_JAVASCRIPT,
                SCRIPT_BYTECODE_PENDING_LIMIT
                    * sizeof(*runtime->bytecode_pending));
        strings = runtime->bytecode_pending == NULL ? NULL
            : budget_malloc_category(runtime->budget,
                                     BUDGET_CATEGORY_JAVASCRIPT,
                                     name + url + partition);
        if (strings == NULL) {
            skip = "skip-queue-allocation";
            pending_bytecode_trim(runtime);
        } else {
            memcpy(strings, key->module_name, name);
            memcpy(strings + name, key->response_url, url);
            memcpy(strings + name + url, key->partition_key, partition);
            /* One queued store per record: the newer compile replaces it. */
            for (size_t i = 0; i < runtime->bytecode_pending_count; i++) {
                if (pending_bytecode_same_record(
                        &runtime->bytecode_pending[i],
                        BROWSER_SCRIPT_BYTECODE_CLASSIC, key)) {
                    pending_bytecode_remove(runtime, i, NULL);
                    break;
                }
            }
            slot = &runtime->bytecode_pending[
                runtime->bytecode_pending_count++];
            *slot = (ScriptBytecodePending) {
                .compiled = JS_DupValue(runtime->context, compiled),
                .strings = strings,
                .url = strings + name,
                .partition = strings + name + url,
                .source_length = source_length,
                .ordinal = key->ordinal,
                .compile_flags = key->compile_flags,
                .epoch = runtime->session->script_bytecode_epoch,
                .kind = BROWSER_SCRIPT_BYTECODE_CLASSIC
            };
            memcpy(slot->source_digest, key->source_digest,
                   sizeof(slot->source_digest));
            runtime->bytecode_pending_bytes += source_length;
        }
    }
    runtime->result.external_script_bytecode_store_us +=
        (js_rt_monotonic_time_ns() - started_ns) / 1000u;
    if (skip != NULL) {
        runtime->result.external_script_bytecode_cache_admission_skips++;
        CENSUS_TRACE_CLASSIC_BYTECODE("store", skip, source_length, 0,
                                      key->ordinal, key->response_url);
        return;
    }
    runtime->result.external_script_bytecode_deferred++;
    CENSUS_TRACE_CLASSIC_BYTECODE("store", "deferred", source_length, 0,
                                  key->ordinal, key->response_url);
}

static bool pending_bytecode_store_oldest(ScriptRuntime *runtime,
                                          ScriptResult *result_snapshot,
                                          const char *stored_label);

static bool pending_bytecode_enqueue_module(ScriptRuntime *runtime,
                                            JSContext *context,
                                            BrowserScriptBytecodeKey *key,
                                            JSValueConst compiled,
                                            ScriptResult *result)
{
    if (runtime == NULL || context == NULL || runtime->session == NULL
        || runtime->session->budget == NULL || key == NULL) return false;
    size_t source_length = key->source_length;
    size_t heap_reserve = pending_bytecode_heap_reserve(source_length);
    const size_t budget_reserve = SCRIPT_ADMISSION_PRESENTATION_RESERVE_BYTES;
    size_t budget_left = budget_remaining(runtime->session->budget);
    size_t minimum_bytecode = source_length / 4u + 1u;
    while (runtime->bytecode_pending_count != 0
           && script_runtime_heap_available(runtime) < heap_reserve) {
        pending_bytecode_remove(runtime, 0, "drop-heap-pressure");
        pending_bytecode_trim(runtime);
    }
    bool ram = browser_session_module_bytecode_may_fit(
        runtime->session, key, minimum_bytecode,
        runtime->module_bytecode_generation);
    bool disk = !ram && browser_session_script_disk_may_queue(
        runtime->session, key, minimum_bytecode);
    if (script_runtime_heap_available(runtime) < heap_reserve
        || budget_left < budget_reserve
        || minimum_bytecode > budget_left - budget_reserve
        || (!ram && !disk)) {
        return false;
    }
    if (!pending_bytecode_key_digest(key)) return false;
    if (runtime->bytecode_pending_count >= SCRIPT_BYTECODE_PENDING_LIMIT) {
        /* Full: store the oldest now rather than skip this compile. Both
           fill the table oldest first, but a module serialized while its
           graph is still loading is smaller than one serialized at idle
           (the functions the graph calls are still uncompiled), so on a
           graph of more modules than the queue holds this keeps more of the
           graph's compile work within the table's bytes for a revisit. When
           the table has no room for the oldest, it is dropped unserialized. */
        (void) pending_bytecode_store_oldest(runtime, result, "stored");
        if (runtime->bytecode_pending_count >= SCRIPT_BYTECODE_PENDING_LIMIT)
            return false;
    }
    size_t name = strlen(key->module_name) + 1u;
    size_t url = strlen(key->response_url) + 1u;
    size_t partition = strlen(key->partition_key) + 1u;
    if (runtime->bytecode_pending == NULL) {
        runtime->bytecode_pending = budget_malloc_category(
            runtime->budget, BUDGET_CATEGORY_JAVASCRIPT,
            SCRIPT_BYTECODE_PENDING_LIMIT
                * sizeof(*runtime->bytecode_pending));
    }
    char *strings = runtime->bytecode_pending == NULL ? NULL
        : budget_malloc_category(runtime->budget,
                                 BUDGET_CATEGORY_JAVASCRIPT,
                                 name + url + partition);
    if (strings == NULL) {
        pending_bytecode_trim(runtime);
        return false;
    }
    memcpy(strings, key->module_name, name);
    memcpy(strings + name, key->response_url, url);
    memcpy(strings + name + url, key->partition_key, partition);
    for (size_t i = 0; i < runtime->bytecode_pending_count; i++) {
        if (pending_bytecode_same_record(&runtime->bytecode_pending[i],
                                         BROWSER_SCRIPT_BYTECODE_MODULE, key)) {
            pending_bytecode_remove(runtime, i, NULL);
            break;
        }
    }
    ScriptBytecodePending *slot =
        &runtime->bytecode_pending[runtime->bytecode_pending_count++];
    *slot = (ScriptBytecodePending) {
        .compiled = JS_DupValue(context, compiled),
        .strings = strings,
        .url = strings + name,
        .partition = strings + name + url,
        .source_length = source_length,
        .ordinal = key->ordinal,
        .compile_flags = key->compile_flags,
        .epoch = runtime->session->script_bytecode_epoch,
        .kind = BROWSER_SCRIPT_BYTECODE_MODULE
    };
    memcpy(slot->source_digest, key->source_digest,
           sizeof(slot->source_digest));
    runtime->bytecode_pending_bytes += source_length;
    return true;
}

static void pending_bytecode_publish(const ScriptRuntime *runtime,
                                     ScriptResult *result)
{
    if (result == NULL) return;
    const ScriptResult *live = &runtime->result;
    result->external_script_bytecode_cache_stores =
        live->external_script_bytecode_cache_stores;
    result->external_script_bytecode_cache_stored_bytes =
        live->external_script_bytecode_cache_stored_bytes;
    result->external_script_bytecode_cache_admission_skips =
        live->external_script_bytecode_cache_admission_skips;
    result->external_script_bytecode_deferred_dropped =
        live->external_script_bytecode_deferred_dropped;
    result->external_script_bytecode_idle_store_us =
        live->external_script_bytecode_idle_store_us;
    result->module_bytecode_cache_stores =
        live->module_bytecode_cache_stores;
    result->module_bytecode_cache_stored_bytes =
        live->module_bytecode_cache_stored_bytes;
    result->module_bytecode_cache_disk_queued =
        live->module_bytecode_cache_disk_queued;
    result->module_bytecode_cache_disk_queued_bytes =
        live->module_bytecode_cache_disk_queued_bytes;
    result->module_bytecode_cache_admission_skips =
        live->module_bytecode_cache_admission_skips;
}

bool script_runtime_store_pending_bytecode(ScriptRuntime *runtime,
                                           ScriptResult *result_snapshot)
{
    return pending_bytecode_store_oldest(runtime, result_snapshot, "stored");
}

void script_runtime_flush_pending_bytecode(ScriptRuntime *runtime,
                                           size_t source_budget)
{
    if (runtime == NULL || runtime->context == NULL) return;
    while (runtime->bytecode_pending_count != 0
           && runtime->bytecode_pending[0].source_length <= source_budget) {
        source_budget -= runtime->bytecode_pending[0].source_length;
        (void) pending_bytecode_store_oldest(runtime, NULL,
                                             "stored-teardown");
    }
    script_runtime_drop_pending_bytecode(runtime, "drop-navigation");
}

static bool pending_bytecode_store_oldest(ScriptRuntime *runtime,
                                          ScriptResult *result_snapshot,
                                          const char *stored_label)
{
    if (runtime == NULL || runtime->context == NULL
        || runtime->bytecode_pending_count == 0) return false;
    if (runtime->session == NULL || runtime->session->budget == NULL) {
        script_runtime_drop_pending_bytecode(runtime, "drop-no-session");
        pending_bytecode_publish(runtime, result_snapshot);
        return true;
    }
    uint64_t started_ns = js_rt_monotonic_time_ns();
    ScriptBytecodePending *entry = &runtime->bytecode_pending[0];
    if (entry->epoch != runtime->session->script_bytecode_epoch) {
        pending_bytecode_remove(runtime, 0, "drop-cache-cleared");
        pending_bytecode_trim(runtime);
        pending_bytecode_publish(runtime, result_snapshot);
        return true;
    }
    BrowserScriptBytecodeKey key = {
        .module_name = entry->strings,
        .response_url = entry->url,
        .partition_key = entry->partition,
        .source_length = entry->source_length,
        .compile_flags = entry->compile_flags,
        .ordinal = entry->ordinal,
        .digest_ready = true
    };
    memcpy(key.source_digest, entry->source_digest,
           sizeof(key.source_digest));
    const size_t budget_reserve = SCRIPT_ADMISSION_PRESENTATION_RESERVE_BYTES;
    size_t budget_left = budget_remaining(runtime->session->budget);
    const char *result = NULL;
    size_t length = 0;
    bool is_module = entry->kind == BROWSER_SCRIPT_BYTECODE_MODULE;
    size_t minimum_bytecode = is_module
        ? entry->source_length / 4u + 1u : entry->source_length;
    bool ram = false;
    bool disk = false;
    bool queued_disk = false;
    if (is_module) {
        ram = browser_session_module_bytecode_may_fit(
            runtime->session, &key, minimum_bytecode,
            runtime->module_bytecode_generation);
        disk = !ram && browser_session_script_disk_may_queue(
            runtime->session, &key, minimum_bytecode);
    } else {
        ram = browser_session_script_bytecode_may_fit(
            runtime->session, BROWSER_SCRIPT_BYTECODE_CLASSIC, &key,
            minimum_bytecode, runtime->module_bytecode_generation);
    }
    if (script_runtime_heap_available(runtime)
            < pending_bytecode_heap_reserve(entry->source_length)) {
        result = "skip-heap-reserve";
    } else if (budget_left < budget_reserve
               || minimum_bytecode > budget_left - budget_reserve) {
        result = "skip-budget-reserve";
    } else if (!ram && !disk) {
        result = "skip-table-full";
    } else {
        /* Serializing allocates in the realm heap, and a collection there
           may release queued stores (script_runtime_gc_hook): keep `entry`
           in place until it is removed below. */
        runtime->bytecode_pending_busy = true;
        uint8_t *bytecode = JS_WriteObject(runtime->context, &length,
                                           entry->compiled,
                                           JS_WRITE_OBJ_BYTECODE);
        if (bytecode == NULL) {
            JSValue exception = JS_GetException(runtime->context);
            JS_FreeValue(runtime->context, exception);
            result = "serialize-failed";
        } else {
            budget_left = budget_remaining(runtime->session->budget);
            bool room = length != 0 && budget_left >= budget_reserve
                && length <= budget_left - budget_reserve;
            bool stored = false;
            if (is_module) {
                stored = room && ram
                    && browser_session_module_bytecode_put(
                           runtime->session, &key,
                           runtime->module_bytecode_generation,
                           bytecode, length);
                queued_disk = room && !stored
                    && browser_session_script_disk_queue(
                           runtime->session, &key, bytecode, length);
            } else {
                stored = room
                    && browser_session_script_bytecode_put(
                           runtime->session, BROWSER_SCRIPT_BYTECODE_CLASSIC,
                           &key, runtime->module_bytecode_generation, bytecode,
                           length);
            }
            js_free(runtime->context, bytecode);
            result = stored ? stored_label
                : queued_disk ? "queued-disk" : "put-refused";
        }
        runtime->bytecode_pending_busy = false;
    }
    bool stored = result == stored_label;
    if (is_module) {
        if (stored) {
            js_rt_saturating_add_size(
                &runtime->result.module_bytecode_cache_stores, 1);
            js_rt_saturating_add_size(
                &runtime->result.module_bytecode_cache_stored_bytes, length);
        } else if (queued_disk) {
            js_rt_saturating_add_size(
                &runtime->result.module_bytecode_cache_disk_queued, 1);
            js_rt_saturating_add_size(
                &runtime->result.module_bytecode_cache_disk_queued_bytes,
                length);
        } else {
            js_rt_saturating_add_size(
                &runtime->result.module_bytecode_cache_admission_skips, 1);
        }
    } else {
        if (stored) {
            runtime->result.external_script_bytecode_cache_stores++;
            js_rt_saturating_add_size(
                &runtime->result.external_script_bytecode_cache_stored_bytes,
                length);
        } else {
            runtime->result.external_script_bytecode_cache_admission_skips++;
        }
        CENSUS_TRACE_CLASSIC_BYTECODE("store", result, entry->source_length,
                                      length, entry->ordinal, entry->url);
    }
    pending_bytecode_remove(runtime, 0, NULL);
    pending_bytecode_trim(runtime);
    runtime->result.external_script_bytecode_idle_store_us +=
        (js_rt_monotonic_time_ns() - started_ns) / 1000u;
    pending_bytecode_publish(runtime, result_snapshot);
    return true;
}

/* Restores the bytecode for `key`, or returns JS_UNDEFINED with nothing
   pending when there is none or it does not restore (the entry is then
   dropped). A compile this load queued for storing is used as it is.
   *admitted is false only when compile admission refused the source,
   exactly as it would refuse a compile. */
static JSValue classic_bytecode_restore(ScriptRuntime *runtime,
                                        BrowserScriptBytecodeKey *key,
                                        const char *name, bool *admitted,
                                        bool *disk_hit)
{
    *admitted = true;
    *disk_hit = false;
    uint64_t started_ns = js_rt_monotonic_time_ns();
    JSValue queued = pending_bytecode_lookup(runtime, key);
    if (!JS_IsUndefined(queued)) {
        if (!js_rt_admit_cached_compile_source(
                runtime->context, key->source_length, name,
                SCRIPT_COMPILE_SOURCE_EXTERNAL, &runtime->result)) {
            JS_FreeValue(runtime->context, queued);
            *admitted = false;
            return JS_UNDEFINED;
        }
        runtime->result.external_script_bytecode_restore_us +=
            (js_rt_monotonic_time_ns() - started_ns) / 1000u;
        runtime->result.external_script_bytecode_cache_hits++;
        runtime->result.external_script_bytecode_pending_hits++;
        /* Compiled earlier in this realm and still queued for storing. */
        js_rt_heavy_note_restored(runtime, key->source_length, false);
        return queued;
    }
    bool from_disk = false;
    BrowserSharedBody *cached = script_bytecode_lookup(
        runtime, BROWSER_SCRIPT_BYTECODE_CLASSIC, key, &runtime->result,
        &from_disk);
    if (cached == NULL) {
        runtime->result.external_script_bytecode_restore_us +=
            (js_rt_monotonic_time_ns() - started_ns) / 1000u;
        return JS_UNDEFINED;
    }
    if (!js_rt_admit_cached_compile_source(
            runtime->context, key->source_length, name,
            SCRIPT_COMPILE_SOURCE_EXTERNAL, &runtime->result)) {
        browser_shared_body_release(cached);
        *admitted = false;
        return JS_UNDEFINED;
    }
    JSValue compiled = JS_ReadObject(runtime->context, cached->data,
                                     cached->length, JS_READ_OBJ_BYTECODE);
    runtime->result.external_script_bytecode_restore_us +=
        (js_rt_monotonic_time_ns() - started_ns) / 1000u;
    size_t restored_bytes = cached->length;
    browser_shared_body_release(cached);
    if (JS_IsException(compiled)) {
        JSValue exception = JS_GetException(runtime->context);
        JS_FreeValue(runtime->context, exception);
        runtime->result.external_script_bytecode_cache_restore_failures++;
        browser_session_script_bytecode_invalidate(
            runtime->session, BROWSER_SCRIPT_BYTECODE_CLASSIC, key);
        browser_session_script_disk_discard(
            runtime->session, BROWSER_SCRIPT_BYTECODE_CLASSIC, key);
        return JS_UNDEFINED;
    }
    if (from_disk) runtime->result.script_bytecode_disk_hits++;
    *disk_hit = from_disk;
    runtime->result.external_script_bytecode_cache_hits++;
    js_rt_saturating_add_size(
        &runtime->result.external_script_bytecode_cache_bytes,
        restored_bytes);
    js_rt_heavy_note_restored(runtime, key->source_length, from_disk);
    return compiled;
}

/* A classic script's fallback encoding is its charset attribute when that
   names an encoding, else the document's (HTML "fetch a classic script").
   The response's Content-Type charset is not plumbed this far, so a legacy
   decode applies only to a source that is not valid UTF-8: a UTF-8 script
   on a legacy page is never re-decoded, and a legacy one no longer fails
   to compile on its first non-ASCII string literal. Returns a NUL-ended
   budget copy, or NULL to evaluate the bytes as they are. */
static char *js_rt_decode_classic_script_source(
    ScriptRuntime *runtime, lxb_dom_node_t *script_node,
    const char *source, size_t *length)
{
    if (runtime == NULL || source == NULL || length == NULL) return NULL;
    TilefinchEncoding encoding = TILEFINCH_ENCODING_NONE;
    size_t charset_length = 0;
    const char *charset = document_attribute(
        script_node, "charset", &charset_length);
    if (charset != NULL) {
        encoding = tilefinch_encoding_for_label(charset, charset_length);
    }
    if (!tilefinch_encoding_decodable(encoding)
        && runtime->document != NULL) {
        encoding = (TilefinchEncoding) runtime->document->encoding;
    }
    if (!tilefinch_encoding_decodable(encoding)
        || encoding == TILEFINCH_ENCODING_UTF8
        || tilefinch_utf8_valid((const unsigned char *) source, *length)) {
        return NULL;
    }
    size_t capacity = tilefinch_decoder_maximum_output(encoding, *length);
    if (capacity == SIZE_MAX) return NULL;
    char *decoded = budget_malloc(runtime->budget, capacity + 1u);
    if (decoded == NULL) return NULL;
    TilefinchDecoder decoder;
    tilefinch_decoder_init(&decoder, encoding);
    const unsigned char *input = (const unsigned char *) source;
    size_t remaining = *length;
    size_t written = tilefinch_decoder_decode(
        &decoder, &input, &remaining, (unsigned char *) decoded, capacity,
        true);
    decoded[written] = '\0';
    *length = written;
    return decoded;
}

static bool script_runtime_evaluate_external_typed_run(
    ScriptRuntime *runtime, lxb_dom_node_t *script_node,
    const char *source, size_t source_length, const char *request_url,
    const char *response_url, const char *module_referrer_policy,
    TilefinchCredentialsMode module_credentials, bool module,
    bool dispatch_completion, const char *classic_cache_url,
    uint32_t classic_ordinal, bool response_no_store, ScriptResult *result)
{
    /* Taken here so that a nested evaluation never sees the offer. */
    ScriptSourceReleaseFn release_source = NULL;
    void *release_opaque = NULL;
    ScriptRunningSource outer_running = {0};
    bool running_armed = false;
    if (runtime != NULL) {
        release_source = runtime->source_release;
        release_opaque = runtime->source_release_opaque;
        runtime->source_release = NULL;
        runtime->source_release_opaque = NULL;
    }
    /* A NULL source is an installed app's classic script restored as
       bytecode only (browser_session_offline_script_*). */
    if (runtime == NULL || script_node == NULL
        || (source == NULL
            && (module || classic_cache_url == NULL
                || runtime->session == NULL))) return false;
    if (!script_runtime_refresh_named_properties(runtime)) {
        js_rt_runtime_update_result(runtime, result);
        return false;
    }
    const char *previous_rejection_source =
        runtime->promise_rejection_state.active_source;
    runtime->promise_rejection_state.active_source =
        request_url == NULL ? "<external-script>" : request_url;
    int64_t script_handle = js_rt_bridge_register_node(
        &runtime->bridge, script_node);
    /* Kept across evaluation for its load or error event. */
    js_rt_bridge_keep_node_handle(&runtime->bridge, script_handle);
    if (script_handle == 0) {
        runtime->promise_rejection_state.active_source =
            previous_rejection_source;
        return false;
    }
    js_rt_runtime_arm_watchdog(runtime);
    if (module && tilefinch_trace_startup_failure()) {
        static const char expose_startup_failure[] =
            "if(globalThis.__webMobileStartupRecovery)"
            "globalThis.__webMobileStartupRecovery.recover=()=>false;";
        if (!js_rt_evaluate_source(
                runtime->context, expose_startup_failure,
                sizeof(expose_startup_failure) - 1,
                "<startup-failure-diagnostic>", &runtime->result)) {
            runtime->result.success = false;
            js_rt_runtime_update_result(runtime, result);
            runtime->promise_rejection_state.active_source =
                previous_rejection_source;
            return false;
        }
    }
    ScriptCurrentScriptScope previous_current_script = {
        .value = JS_UNDEFINED
    };
    bool current_script_active = js_rt_current_script_scope_begin(
        runtime->context, script_node, module, &previous_current_script,
        &runtime->result);
    bool evaluated = current_script_active;
    const char *evaluated_source = source;
    size_t evaluated_length = source_length;
    char *instrumented = NULL;
    bool page_diagnostic = false;
    {
        JSValue trace_global = JS_GetGlobalObject(runtime->context);
        JSAtom trace_atom = JS_IsException(trace_global) ? JS_ATOM_NULL
            : JS_NewAtom(runtime->context, "__tilefinchPageTrace");
        if (trace_atom != JS_ATOM_NULL) {
            JSPropertyDescriptor desc;
            int own = JS_GetOwnProperty(
                runtime->context, &desc, trace_global, trace_atom);
            if (own > 0) {
                if ((desc.flags & JS_PROP_GETSET) == 0) {
                    int truthy = JS_ToBool(runtime->context, desc.value);
                    if (truthy < 0)
                        JS_FreeValue(runtime->context,
                                     JS_GetException(runtime->context));
                    page_diagnostic = truthy == 1;
                }
                JS_FreeValue(runtime->context, desc.value);
                JS_FreeValue(runtime->context, desc.getter);
                JS_FreeValue(runtime->context, desc.setter);
            } else if (own < 0) {
                JS_FreeValue(runtime->context,
                             JS_GetException(runtime->context));
            }
            JS_FreeAtom(runtime->context, trace_atom);
        } else {
            JS_FreeValue(runtime->context, JS_GetException(runtime->context));
        }
        JS_FreeValue(runtime->context, trace_global);
    }
    /* Its source stays in the app pack and is read only when something
       needs the bytes: the page-trace wrapper or a failed restore. */
    BrowserSharedBody *source_lease = NULL;
    BrowserSharedBody *offline_bytecode = NULL;
    if (evaluated && source == NULL) {
        if (!page_diagnostic && dispatch_completion)
            offline_bytecode = browser_session_offline_script_bytecode(
                runtime->session, classic_cache_url, source_length);
        if (offline_bytecode == NULL) {
            source_lease = browser_session_offline_script_source(
                runtime->session, classic_cache_url, source_length);
            if (source_lease == NULL) evaluated = false;
            else source = (const char *) source_lease->data;
        }
        evaluated_source = source;
    }
    static const char trace_prefix[] = "with(__tilefinchGlobalProxy){";
    static const char trace_suffix[] = "\n}";
    /* A Module is always parsed in strict mode, where a WithStatement is a
       syntax error.  The capability tracer's `with` wrapper is therefore
       valid only for classic scripts.  Module globals are still observed by
       the proxied host objects installed by navigation_page_capability_trace_setup();
       compiling the author's module source unchanged preserves module
       grammar and strict-mode semantics. */
    char *decoded = NULL;
    if (evaluated && !module && evaluated_source != NULL) {
        decoded = js_rt_decode_classic_script_source(
            runtime, script_node, evaluated_source, &evaluated_length);
        if (decoded != NULL) evaluated_source = decoded;
    }
    if (evaluated && page_diagnostic && !module) {
        size_t body_length = evaluated_length;
        evaluated_length = sizeof(trace_prefix) - 1 + body_length
                           + sizeof(trace_suffix) - 1;
        instrumented = budget_malloc(runtime->budget, evaluated_length + 1);
        if (instrumented == NULL) evaluated = false;
        else {
            memcpy(instrumented, trace_prefix, sizeof(trace_prefix) - 1);
            memcpy(instrumented + sizeof(trace_prefix) - 1, evaluated_source,
                   body_length);
            memcpy(instrumented + sizeof(trace_prefix) - 1 + body_length,
                   trace_suffix, sizeof(trace_suffix));
            instrumented[evaluated_length] = '\0';
            evaluated_source = instrumented;
        }
    }
    if (evaluated) {
        const char *name =
            request_url == NULL ? "<external-script>" : request_url;
        bool previous_muted = runtime->script_errors_muted;
        runtime->script_errors_muted = !module && js_rt_script_errors_muted(
            runtime, script_node,
            response_url != NULL ? response_url : request_url);
        bool classic_cacheable = !module && !page_diagnostic
            && classic_cache_url != NULL && runtime->session != NULL;
#ifndef TILEFINCH_NO_TRACE
        if (!module && !classic_cacheable && tilefinch_trace_census()) {
            CENSUS_TRACE_CLASSIC_BYTECODE(
                "lookup",
                page_diagnostic ? "ineligible-diagnostic"
                    : classic_cache_url == NULL ? "ineligible-no-cache-url"
                    : "ineligible-no-session",
                evaluated_length, 0, classic_ordinal, name);
        }
#endif
        if (classic_cacheable) {
            /* An installed app's bytecode comes with the app: restored with
               it (offline_bytecode) or attached to its response entry. */
            BrowserSharedBody *cached = offline_bytecode;
            if (cached == NULL && classic_ordinal == 0 && dispatch_completion
                && evaluated_source != NULL) {
                cached = browser_session_classic_script_bytecode_acquire(
                    runtime->session, classic_cache_url,
                    (const unsigned char *) evaluated_source,
                    evaluated_length);
            }
            char partition[TILEFINCH_ORIGIN_SERIALIZED_LIMIT];
            BrowserScriptBytecodeKey key;
            bool keyed = cached == NULL && classic_bytecode_key_init(
                runtime, &key, partition, evaluated_source, evaluated_length,
                name, classic_cache_url, classic_ordinal);
#ifndef TILEFINCH_NO_TRACE
            /* Printed once the lookup is over: a persistent-tier read
               happens inside it. */
            const char *census_lookup = NULL;
            if (tilefinch_trace_census()) {
                JSValue queued = keyed
                    ? pending_bytecode_lookup(runtime, &key) : JS_UNDEFINED;
                census_lookup = cached != NULL ? "hit-installed"
                    : !keyed ? "ineligible-key"
                    : !JS_IsUndefined(queued) ? "hit-pending"
                    : browser_session_script_bytecode_diagnose(
                          runtime->session, BROWSER_SCRIPT_BYTECODE_CLASSIC,
                          &key);
                JS_FreeValue(runtime->context, queued);
            }
#endif
            JSValue compiled = JS_UNDEFINED;
            bool restored = false;
            bool cache_admitted = true;
            if (cached != NULL) {
                cache_admitted = js_rt_admit_cached_compile_source(
                        runtime->context, evaluated_length, name,
                        SCRIPT_COMPILE_SOURCE_EXTERNAL, &runtime->result);
                if (cache_admitted) {
                    uint64_t restore_started_ns = js_rt_monotonic_time_ns();
                    /* Its functions read their text from the script's
                       (js_runtime_evaluation.c, "Function source outside the
                       heap"). */
                    uint32_t restore_source = js_rt_source_store_begin_restore(
                        runtime, evaluated_source, evaluated_length);
                    compiled = JS_ReadObject(
                        runtime->context, cached->data, cached->length,
                        JS_READ_OBJ_BYTECODE);
                    if (!js_rt_source_store_end_restore(
                            runtime, restore_source, evaluated_source)
                        && !JS_IsException(compiled)) {
                        JS_FreeValue(runtime->context, compiled);
                        compiled = JS_ThrowOutOfMemory(runtime->context);
                    }
                    runtime->result.external_script_bytecode_restore_us +=
                        (js_rt_monotonic_time_ns() - restore_started_ns)
                        / 1000u;
                    restored = !JS_IsException(compiled);
                }
                if (restored) {
                    runtime->result.external_script_bytecode_cache_hits++;
                    js_rt_saturating_add_size(
                        &runtime->result.external_script_bytecode_cache_bytes,
                        cached->length);
                    /* An installed app's bytecode, restored from RAM. */
                    js_rt_heavy_note_restored(runtime, evaluated_length,
                                              false);
                } else if (cache_admitted) {
                    if (JS_IsException(compiled)) {
                        JSValue exception =
                            JS_GetException(runtime->context);
                        JS_FreeValue(runtime->context, exception);
                    } else {
                        JS_FreeValue(runtime->context, compiled);
                    }
                    compiled = JS_UNDEFINED;
                    runtime->result
                        .external_script_bytecode_cache_restore_failures++;
                    if (evaluated_source == NULL) {
                        source_lease = browser_session_offline_script_source(
                            runtime->session, classic_cache_url,
                            evaluated_length);
                        if (source_lease != NULL)
                            source = evaluated_source =
                                (const char *) source_lease->data;
                    }
                    if (evaluated_source != NULL)
                        browser_session_classic_script_bytecode_invalidate(
                            runtime->session, classic_cache_url,
                            (const unsigned char *) evaluated_source,
                            evaluated_length);
                }
                browser_shared_body_release(cached);
            } else if (keyed) {
                bool disk_hit = false;
                uint32_t restore_source = js_rt_source_store_begin_restore(
                    runtime, evaluated_source, evaluated_length);
                compiled = classic_bytecode_restore(
                    runtime, &key, name, &cache_admitted, &disk_hit);
                if (!js_rt_source_store_end_restore(
                        runtime, restore_source, evaluated_source)
                    && !JS_IsUndefined(compiled)) {
                    /* compiled from source below instead */
                    JS_FreeValue(runtime->context, compiled);
                    compiled = JS_UNDEFINED;
                }
                restored = !JS_IsUndefined(compiled);
#ifndef TILEFINCH_NO_TRACE
                if (disk_hit) census_lookup = "hit-disk";
#else
                (void) disk_hit;
#endif
            }
#ifndef TILEFINCH_NO_TRACE
            if (census_lookup != NULL)
                CENSUS_TRACE_CLASSIC_BYTECODE("lookup", census_lookup,
                                              evaluated_length, 0,
                                              classic_ordinal,
                                              classic_cache_url);
#endif
            if (!cache_admitted || (!restored && evaluated_source == NULL)) {
                evaluated = false;
            } else if (!restored) {
                bool admitted = false;
                runtime->result.external_script_bytecode_cache_misses++;
                compiled = js_rt_compile_source_type(
                    runtime->context, evaluated_source, evaluated_length,
                    name, JS_EVAL_TYPE_GLOBAL,
                    SCRIPT_COMPILE_SOURCE_EXTERNAL, &runtime->result,
                    &admitted);
                if (!admitted) {
                    evaluated = false;
                } else if (keyed && !JS_IsException(compiled)) {
                    classic_bytecode_store(runtime, &key, compiled,
                                           response_no_store);
                }
            }
            if (evaluated) {
                /* Compiled or restored, the run and its microtask
                   checkpoint read none of the source (QuickJS, or for a
                   script of 8 KiB or more the realm's function-source
                   store, filled before this point, keeps its own copy of
                   what lazy functions and toString need):
                   meanwhile the realm may take the whole body back if it
                   runs short. Only the innermost run's; an outer one's is
                   restored after. */
                outer_running = runtime->running_source;
                running_armed = true;
                runtime->running_source = (ScriptRunningSource) {
                    .release = source == NULL ? NULL : release_source,
                    .opaque = release_opaque,
                    .length = source_length
                };
                evaluated = js_rt_evaluate_compiled_source(
                    runtime->context, compiled, name, evaluated_length,
                    &runtime->result);
                if (runtime->running_source.released) {
                    source = NULL;
                    evaluated_source = NULL;
                }
            }
        } else if (module) {
            bool previous_no_store = runtime->module_root_no_store;
            runtime->module_root_no_store = response_no_store;
            evaluated = js_rt_evaluate_external_module_at(
                runtime->context, evaluated_source, evaluated_length, name,
                response_url != NULL ? response_url : request_url,
                module_referrer_policy, module_credentials,
                &runtime->result);
            runtime->module_root_no_store = previous_no_store;
        } else {
            evaluated = js_rt_evaluate_source_type_at(
                runtime->context, evaluated_source, evaluated_length, name,
                request_url, NULL, TILEFINCH_CREDENTIALS_SAME_ORIGIN,
                JS_EVAL_TYPE_GLOBAL, SCRIPT_COMPILE_SOURCE_EXTERNAL,
                &runtime->result);
        }
        runtime->script_errors_muted = previous_muted;
        if (!evaluated) {
            js_rt_capture_error_source_context(source, source_length, request_url,
                                         &runtime->result);
        }
    }
    /* HTML's classic-script cleanup checkpoint precedes restoring
       currentScript. Load events and later tasks run outside that scope.
       Segmented registrations still have only one, final checkpoint. */
    if (evaluated && dispatch_completion) {
        evaluated = js_rt_runtime_run_jobs(runtime);
    } else if (!evaluated && runtime->script_error_reported
               && !js_rt_runtime_run_jobs(runtime)) {
        /* The script ended at its exception, which the window error event
           reported; its checkpoint still runs before the load event. One
           that fails is the browser's (an interrupt or a refusal). */
        runtime->script_error_reported = false;
    }
    if (current_script_active
        && !js_rt_current_script_scope_end(
               runtime->context, &previous_current_script,
               &runtime->result)) evaluated = false;
    js_lazy_webpack_recover_failure(runtime);
    /*
     * A segmented ResourceLoader response is still one classic-script job.
     * Intermediate registrations must not expose a microtask checkpoint or
     * refreshed host state before every later registration has run.
     */
    if (evaluated && dispatch_completion) {
        evaluated = js_rt_runtime_refresh(runtime);
    }
    if (running_armed) {
        if (runtime->running_source.released) {
            runtime->source_released = true;
            source = NULL;
        }
        runtime->running_source = outer_running;
    }
    budget_free(runtime->budget, instrumented);
    budget_free(runtime->budget, decoded);
    if (!evaluated) {
        js_rt_capture_error_source_context(source, source_length, request_url,
                                     &runtime->result);
        browser_shared_body_release(source_lease);
        source_lease = NULL;
        /* Compilation/evaluation failure is an author-script error, not a
           failed document load.  In a bounded realm the failed evaluation
           may leave unreachable parser objects and wrapper cycles at the
           heap ceiling; collect them before allocating the script's error
           event or the later DOMContentLoaded task. */
        (void) script_runtime_collect_and_trim(runtime);
        runtime->result.external_scripts_failed++;
        runtime->result.success = true;
        size_t slot = 0;
        if (!script_runtime_document_refresh_failed(runtime)
            && js_rt_bridge_node_slot_for_handle(
                &runtime->bridge, script_handle, &slot)) {
            (void) script_runtime_dispatch_node(
                runtime, runtime->bridge.nodes[slot],
                runtime->script_error_reported ? "load" : "error", NULL);
        }
        js_rt_runtime_update_result(runtime, result);
        runtime->promise_rejection_state.active_source =
            previous_rejection_source;
        return false;
    }
    browser_shared_body_release(source_lease);
    runtime->result.external_script_bytes += source_length;
    if (!dispatch_completion) {
        runtime->result.success = true;
        js_rt_runtime_update_result(runtime, result);
        runtime->promise_rejection_state.active_source =
            previous_rejection_source;
        return true;
    }
    runtime->result.external_scripts_loaded++;
    size_t slot = 0;
    bool live = js_rt_bridge_node_slot_for_handle(
        &runtime->bridge, script_handle, &slot);
    bool dispatched = !live || script_runtime_dispatch_node(
        runtime, runtime->bridge.nodes[slot], "load", result);
    runtime->result.success = dispatched;
    js_rt_runtime_update_result(runtime, result);
    runtime->promise_rejection_state.active_source = previous_rejection_source;
    return dispatched;
}

/* HTML "execute the script element": the element gets `load` once its
   script ran, even if it threw or failed to parse (the window error event
   reported that), and `error` when the browser could not run it at all. */
static bool script_runtime_evaluate_external_typed_at(
    ScriptRuntime *runtime, lxb_dom_node_t *script_node,
    const char *source, size_t source_length, const char *request_url,
    const char *response_url, const char *module_referrer_policy,
    TilefinchCredentialsMode module_credentials, bool module,
    bool dispatch_completion, const char *classic_cache_url,
    uint32_t classic_ordinal, bool response_no_store, ScriptResult *result)
{
    if (runtime == NULL) return false;
    bool outer_reported = runtime->script_error_reported;
    bool outer_author_error = runtime->script_author_error;
    runtime->script_error_reported = false;
    runtime->script_author_error = false;
    bool evaluated = script_runtime_evaluate_external_typed_run(
        runtime, script_node, source, source_length, request_url,
        response_url, module_referrer_policy, module_credentials, module,
        dispatch_completion, classic_cache_url, classic_ordinal,
        response_no_store, result);
    /* The element's `load` and the author-error outcome agree: both mean
       the script ran and its own exception was reported. */
    runtime->last_script_author_error =
        !evaluated && runtime->script_error_reported;
    runtime->script_error_reported = outer_reported;
    runtime->script_author_error = outer_author_error;
    return evaluated;
}

bool script_runtime_evaluate_external_typed(
    ScriptRuntime *runtime, lxb_dom_node_t *script_node,
    const char *source, size_t source_length, const char *source_url,
    bool module, ScriptResult *result)
{
    char module_referrer_policy[BROWSER_MODULE_REFERRER_POLICY_LIMIT] = {0};
    if (runtime != NULL && module) {
        runtime->active_module_credentials =
            js_rt_module_credentials_for_node(script_node);
        js_rt_module_referrer_policy_for_node(
            script_node, runtime->bridge.referrer_policy,
            module_referrer_policy);
    }
    return script_runtime_evaluate_external_typed_at(
        runtime, script_node, source, source_length, source_url, source_url,
        runtime == NULL ? NULL
                        : (module ? module_referrer_policy
                                  : runtime->bridge.referrer_policy),
        runtime == NULL ? TILEFINCH_CREDENTIALS_SAME_ORIGIN
                        : runtime->active_module_credentials,
        module, true, module ? NULL : source_url, 0, false, result);
}

bool js_rt_evaluate_external_classic_dynamic(
    ScriptRuntime *runtime, lxb_dom_node_t *script_node,
    const char *source, size_t source_length, const char *source_url,
    bool response_no_store)
{
    return script_runtime_evaluate_external_typed_at(
        runtime, script_node, source, source_length, source_url, source_url,
        runtime == NULL ? NULL : runtime->bridge.referrer_policy,
        TILEFINCH_CREDENTIALS_SAME_ORIGIN, false, true, source_url, 0,
        response_no_store, NULL);
}

bool script_runtime_evaluate_external_classic_cached(
    ScriptRuntime *runtime, lxb_dom_node_t *script_node,
    const char *source, size_t source_length, const char *request_url,
    const char *response_url, bool response_no_store, ScriptResult *result)
{
    const char *name = response_url == NULL ? request_url : response_url;
    return script_runtime_evaluate_external_typed_at(
        runtime, script_node, source, source_length, name, name,
        runtime == NULL ? NULL : runtime->bridge.referrer_policy,
        TILEFINCH_CREDENTIALS_SAME_ORIGIN, false, true, request_url, 0,
        response_no_store, result);
}

/* A segment's bytecode is keyed by its own bytes and its ordinal. */
bool js_rt_evaluate_external_classic_segment(
    ScriptRuntime *runtime, lxb_dom_node_t *script_node,
    const char *source, size_t source_length, const char *source_url,
    size_t segment_index, bool response_no_store, bool final_segment)
{
    return script_runtime_evaluate_external_typed_at(
        runtime, script_node, source, source_length, source_url, source_url,
        runtime == NULL ? NULL : runtime->bridge.referrer_policy,
        TILEFINCH_CREDENTIALS_SAME_ORIGIN, false, final_segment,
        segment_index >= UINT32_MAX - 1u ? NULL : source_url,
        (uint32_t) segment_index + 1u, response_no_store, NULL);
}

bool js_rt_preflight_external_classic_segment(
    ScriptRuntime *runtime, lxb_dom_node_t *script_node,
    const char *source, size_t source_length, const char *source_url,
    size_t segment_index, bool response_no_store)
{
    if (runtime == NULL || script_node == NULL || source == NULL) return false;
    const char *name =
        source_url == NULL ? "<external-script-preflight>" : source_url;
    const char *previous_source =
        runtime->promise_rejection_state.active_source;
    runtime->promise_rejection_state.active_source = name;
    js_rt_runtime_arm_watchdog(runtime);
    /* A compile (queued for storing, or stored bytecode) of exactly these
       bytes proves they compile; otherwise the compile below is queued, so
       the segment's evaluation runs it instead of compiling the same bytes
       a second time. */
    char partition[TILEFINCH_ORIGIN_SERIALIZED_LIMIT];
    BrowserScriptBytecodeKey key;
    bool keyed = source_url != NULL && segment_index < UINT32_MAX - 1u
        && classic_bytecode_key_init(
               runtime, &key, partition, source, source_length, name,
               source_url, (uint32_t) segment_index + 1u);
    if (keyed) {
        JSValue queued = pending_bytecode_lookup(runtime, &key);
        bool found = !JS_IsUndefined(queued);
        JS_FreeValue(runtime->context, queued);
        bool from_disk = false;
        BrowserSharedBody *cached = found ? NULL
            : script_bytecode_lookup(runtime, BROWSER_SCRIPT_BYTECODE_CLASSIC,
                                     &key, &runtime->result, &from_disk);

        bool hit = (found || cached != NULL)
            && js_rt_admit_cached_compile_source(
                   runtime->context, source_length, name,
                   SCRIPT_COMPILE_SOURCE_EXTERNAL, &runtime->result);
        browser_shared_body_release(cached);
        if (hit) {
            CENSUS_TRACE_CLASSIC_BYTECODE("preflight",
                                          from_disk ? "hit-disk" : "hit",
                                          source_length, 0, key.ordinal,
                                          source_url);
            runtime->promise_rejection_state.active_source = previous_source;
            return true;
        }
    }
    bool admitted = false;
    JSValue compiled = js_rt_compile_source_type(
        runtime->context, source, source_length, name, JS_EVAL_TYPE_GLOBAL,
        SCRIPT_COMPILE_SOURCE_EXTERNAL, &runtime->result, &admitted);
    bool ok = admitted && !JS_IsException(compiled);
    if (ok) {
        if (keyed)
            classic_bytecode_store(runtime, &key, compiled,
                                   response_no_store);
        JS_FreeValue(runtime->context, compiled);
        runtime->promise_rejection_state.active_source = previous_source;
        return true;
    }
    /* A segment's SyntaxError is the whole script's: none of it runs, the
       window error event reports it and the element gets `load`. */
    bool reported = false;
    if (JS_IsException(compiled)) {
        bool previous_muted = runtime->script_errors_muted;
        bool outer_reported = runtime->script_error_reported;
        bool outer_author_error = runtime->script_author_error;
        runtime->script_errors_muted = js_rt_script_errors_muted(
            runtime, script_node, source_url);
        reported = js_rt_record_script_exception(
            runtime->context, name, SCRIPT_COMPILE_SOURCE_EXTERNAL,
            &runtime->result);
        runtime->script_errors_muted = previous_muted;
        runtime->script_error_reported = outer_reported;
        runtime->script_author_error = outer_author_error;
    } else {
        JS_FreeValue(runtime->context, compiled);
    }
    js_rt_capture_error_source_context(
        source, source_length, name, &runtime->result);
    if (tilefinch_trace_script_failures()) {
        fprintf(stderr,
                "dynamic-script-segment-preflight-failure url=\"%s\" "
                "bytes=%zu error=\"%s\" context=\"%s\"\n",
                name, source_length, runtime->result.error,
                runtime->result.error_source_context);
    }
    runtime->result.external_scripts_failed++;
    runtime->result.success = true;
    (void) script_runtime_collect_and_trim(runtime);
    (void) script_runtime_dispatch_node(
        runtime, script_node, reported ? "load" : "error", NULL);
    runtime->promise_rejection_state.active_source = previous_source;
    return false;
}

bool script_runtime_evaluate_external_module_context(
    ScriptRuntime *runtime, lxb_dom_node_t *script_node,
    const char *source, size_t source_length, const char *request_url,
    const char *response_url, const char *effective_referrer_policy,
    TilefinchCredentialsMode credentials, ScriptResult *result)
{
    return script_runtime_evaluate_external_module_response(
        runtime, script_node, source, source_length, request_url,
        response_url, effective_referrer_policy, credentials, false, result);
}

bool script_runtime_evaluate_external_module_response(
    ScriptRuntime *runtime, lxb_dom_node_t *script_node,
    const char *source, size_t source_length, const char *request_url,
    const char *response_url, const char *effective_referrer_policy,
    TilefinchCredentialsMode credentials, bool response_no_store,
    ScriptResult *result)
{
    if (runtime == NULL
        || !runtime_module_referrer_policy_valid(
               effective_referrer_policy)
        || (credentials != TILEFINCH_CREDENTIALS_SAME_ORIGIN
            && credentials != TILEFINCH_CREDENTIALS_INCLUDE)) return false;
    ScriptModuleMapStatus settled = script_runtime_module_map_status(
        runtime, request_url);
    if (settled == SCRIPT_MODULE_MAP_EVALUATED
        || settled == SCRIPT_MODULE_MAP_FAILED
        || settled == SCRIPT_MODULE_MAP_ERRORED) {
        bool succeeded = settled == SCRIPT_MODULE_MAP_EVALUATED;
        if (succeeded) {
            js_rt_saturating_add_size(
                &runtime->result.external_scripts_loaded, 1);
        } else {
            js_rt_saturating_add_size(
                &runtime->result.external_scripts_failed, 1);
        }
        runtime->result.success = true;
        bool dispatched = script_runtime_dispatch_node(
            runtime, script_node,
            settled == SCRIPT_MODULE_MAP_FAILED ? "error" : "load", result);
        js_rt_runtime_update_result(runtime, result);
        return succeeded && dispatched;
    }
    runtime->active_module_credentials = credentials;
    return script_runtime_evaluate_external_typed_at(
        runtime, script_node, source, source_length, request_url, response_url,
        effective_referrer_policy, credentials, true, true, NULL, 0,
        response_no_store, result);
}

TilefinchCredentialsMode script_runtime_module_credentials(
    const ScriptRuntime *runtime)
{
    return runtime != NULL
        && runtime->active_module_credentials == TILEFINCH_CREDENTIALS_INCLUDE
            ? TILEFINCH_CREDENTIALS_INCLUDE
            : TILEFINCH_CREDENTIALS_SAME_ORIGIN;
}

bool script_runtime_evaluate_external(ScriptRuntime *runtime,
                                      lxb_dom_node_t *script_node,
                                      const char *source,
                                      size_t source_length,
                                      const char *source_url,
                                      ScriptResult *result)
{
    return script_runtime_evaluate_external_typed(
        runtime, script_node, source, source_length, source_url, false,
        result);
}

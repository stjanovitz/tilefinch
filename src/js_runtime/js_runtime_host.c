/* Host primitives and the realm's native tables: clocks, document and
   navigation state, geometry, frame realms, storage, cookies, URLs and
   history, microtasks and checkpoints, the native install path, and
   js_runtime_install_globals(), which installs the tables.
   Part of the js_runtime owner (src/js_runtime/js_runtime_private.h). */

#include "js_runtime/js_runtime_private.h"
#include "web_url.h"

/* HTML's HostGetCodeForEval operation unwraps only authentic TrustedScript
   instances.  The bootstrap helper is non-configurable and validates its
   private WeakMap brand; ordinary objects therefore retain ECMAScript's
   non-string eval behavior without invoking author coercion hooks. */
#if defined(TILEFINCH_QUICKJS_DYNAMIC_CODE_POLICY)
int js_runtime_host_get_code_for_eval(
    JSContext *context, JSValueConst input, JSValue *code_out, void *opaque)
{
    (void) opaque;
    if (code_out == NULL) return -1;
    *code_out = JS_UNDEFINED;
    JSValue global = JS_GetGlobalObject(context);
    if (JS_IsException(global)) return -1;
    JSValue unwrap = JS_GetPropertyStr(
        context, global, "__tilefinchTrustedScriptForEval");
    JS_FreeValue(context, global);
    if (JS_IsException(unwrap)) return -1;
    if (!JS_IsFunction(context, unwrap)) {
        JS_FreeValue(context, unwrap);
        return 0;
    }
    JSValue result = JS_Call(context, unwrap, JS_UNDEFINED, 1, &input);
    JS_FreeValue(context, unwrap);
    if (JS_IsException(result)) return -1;
    if (JS_IsUndefined(result)) {
        JS_FreeValue(context, result);
        return 0;
    }
    if (!JS_IsString(result)) {
        JS_FreeValue(context, result);
        JS_ThrowInternalError(
            context, "TrustedScript eval hook returned a non-string value");
        return -1;
    }
    *code_out = result;
    return 1;
}
#endif

static bool clock_source_argument(
    JSContext *context, int argc, JSValueConst *argv,
    ScriptDeterministicClockSource first,
    ScriptDeterministicClockSource last,
    ScriptDeterministicClockSource *source)
{
    int32_t value = -1;
    if (argc != 1 || JS_ToInt32(context, &value, argv[0]) < 0
        || value < (int32_t) first || value > (int32_t) last) {
        JS_ThrowRangeError(context,
                           "invalid deterministic clock observation source");
        return false;
    }
    *source = (ScriptDeterministicClockSource) value;
    return true;
}

static void clock_increment(uint64_t *value)
{
    if (*value < UINT64_MAX) (*value)++;
}

/* DOM "parse a selector" for querySelector(), matches() and closest():
   false when the argument is no valid selector list (selector_syntax.c),
   else true, or the text to use in its place when it was not normal. */
static JSValue js_selector_syntax_valid(JSContext *context,
                                        JSValueConst this_value,
                                        int argc, JSValueConst *argv)
{
    (void) this_value;
    if (argc < 1) return JS_FALSE;
    size_t length = 0;
    const char *text = JS_ToCStringLen(context, &length, argv[0]);
    if (text == NULL) return JS_EXCEPTION;
    unsigned mode = argc > 1 && JS_ToBool(context, argv[1]) > 0
        ? SELECTOR_SYNTAX_FORGIVING : SELECTOR_SYNTAX_SUPPORTS;
    JSValue result = JS_UNDEFINED;
    if (mode == SELECTOR_SYNTAX_FORGIVING
        && selector_syntax_plain(text, length)) {
        result = JS_TRUE;
    } else if (selector_text_is_normal(text, length, false)) {
        result = JS_NewBool(context,
                            selector_syntax_valid_mode(text, length, mode));
    } else {
        char *normal = length > (SIZE_MAX - 1u) / 6u ? NULL
            : js_malloc(context, length * 6u + 1u);
        if (normal == NULL) result = JS_EXCEPTION;
        else {
            length = selector_text_normalize(text, length, normal, false);
            result = selector_syntax_valid_mode(normal, length, mode)
                ? JS_NewStringLen(context, normal, length) : JS_FALSE;
            js_free(context, normal);
        }
    }
    JS_FreeCString(context, text);
    return result;
}

static JSValue js_css_supports(JSContext *context,
                               JSValueConst this_value,
                               int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || argc < 1 || argc > 2) return JS_FALSE;
    Stylesheet *scratch = NULL;
    Stylesheet *sheet = (Stylesheet *) bridge->stylesheet;
    if (sheet == NULL) {
        scratch = budget_calloc(bridge->budget, 1u, sizeof(*scratch));
        if (scratch == NULL) return JS_FALSE;
        if (!stylesheet_initialize(
                scratch, bridge->budget, bridge->viewport_width,
                bridge->viewport_height, bridge->viewport_width,
                bridge->viewport_height)) {
            stylesheet_destroy(scratch);
            budget_free(bridge->budget, scratch);
            return JS_FALSE;
        }
        sheet = scratch;
    }
    size_t first_length = 0;
    const char *first = JS_ToCStringLen(
        context, &first_length, argv[0]);
    if (first == NULL) {
        if (scratch != NULL) {
            stylesheet_destroy(scratch);
            budget_free(bridge->budget, scratch);
        }
        return JS_EXCEPTION;
    }
    bool supported = false;
    if (argc == 1) {
        supported = stylesheet_supports_matches(sheet, first, first_length);
    } else {
        size_t second_length = 0;
        const char *second = JS_ToCStringLen(
            context, &second_length, argv[1]);
        if (second == NULL) {
            JS_FreeCString(context, first);
            if (scratch != NULL) {
                stylesheet_destroy(scratch);
                budget_free(bridge->budget, scratch);
            }
            return JS_EXCEPTION;
        }
        supported = stylesheet_supports_declaration(
            sheet, first, first_length, second, second_length);
        JS_FreeCString(context, second);
    }
    JS_FreeCString(context, first);
    if (scratch != NULL) {
        stylesheet_destroy(scratch);
        budget_free(bridge->budget, scratch);
    }
    return JS_NewBool(context, supported);
}

double js_rt_performance_clock_value(DomBridge *bridge, bool advance,
                                      ScriptDeterministicClockSource source)
{
    /* High Resolution Time deliberately coarsens non-isolated realms to a
       100us clock.  Tilefinch does not expose cross-origin isolation, so
       publishing the host/PSP nanosecond clock here both fingerprints the
       device and gives page code a stronger timing side channel than a
       normal browser.  Do the reduction in integer space so repeated reads
       stay monotonic and never round up beyond the sampled host time.  The
       deterministic replay clock is an explicit test/capture contract and
       retains its one-millisecond call quantum. */
    static const uint64_t performance_quantum_ns = UINT64_C(100000);
    bool deterministic = bridge != NULL && bridge->deterministic_clock;
    uint64_t current = deterministic
        ? bridge->clock_monotonic_elapsed_ms : js_rt_monotonic_time_ns();
    double elapsed = 0.0;
    if (deterministic) elapsed = (double) current;
    else if (bridge != NULL && current >= bridge->performance_origin_ns) {
        uint64_t elapsed_ns = current - bridge->performance_origin_ns;
        elapsed = (double) (elapsed_ns / performance_quantum_ns) / 10.0;
    }
    if (deterministic) {
        clock_increment(&bridge->clock_source_counts[source]);
        if (advance
            && bridge->clock_monotonic_elapsed_ms
                   <= UINT64_MAX
                      - SCRIPT_DETERMINISTIC_CLOCK_CALL_QUANTUM_MS) {
            bridge->clock_monotonic_elapsed_ms +=
                SCRIPT_DETERMINISTIC_CLOCK_CALL_QUANTUM_MS;
        }
    }
    if (bridge != NULL && bridge->result != NULL) {
        bridge->result->performance_now_calls++;
        bridge->result->performance_now_last_ms = elapsed;
    }
    return elapsed;
}

static JSValue js_performance_now(JSContext *context,
                                  JSValueConst this_value,
                                  int argc, JSValueConst *argv)
{
    (void) this_value;
    ScriptDeterministicClockSource source;
    if (!clock_source_argument(
            context, argc, argv, SCRIPT_CLOCK_SOURCE_PERFORMANCE_NOW,
            SCRIPT_CLOCK_SOURCE_IDLE_DEADLINE_TIME_REMAINING, &source)) {
        return JS_EXCEPTION;
    }
    DomBridge *bridge = JS_GetContextOpaque(context);
    return JS_NewFloat64(
        context, js_rt_performance_clock_value(bridge, true, source));
}

static JSValue js_performance_sample(JSContext *context,
                                     JSValueConst this_value,
                                     int argc, JSValueConst *argv)
{
    (void) this_value;
    ScriptDeterministicClockSource source;
    if (!clock_source_argument(
            context, argc, argv, SCRIPT_CLOCK_SOURCE_ANIMATION_FRAME,
            SCRIPT_CLOCK_SOURCE_IDLE_CALLBACK_START, &source)) {
        return JS_EXCEPTION;
    }
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (source == SCRIPT_CLOCK_SOURCE_ANIMATION_FRAME && bridge
        && bridge->scripted_frames && bridge->host)
        return JS_NewFloat64(context, bridge->host->host_state[SCRIPT_HOST_STATE_NOW]);
    return JS_NewFloat64(
        context, js_rt_performance_clock_value(bridge, false, source));
}

/* A negative value selects scheduler.js's caller-driven deterministic clock.
   Otherwise the timer wheel uses this side-effect-free monotonic sample as its
   sole clock. Keeping the domains disjoint prevents owner-supplied elapsed time
   from charging callback wall time a second time. */
double js_rt_scheduler_sample(const DomBridge *bridge)
{
    if (bridge == NULL || bridge->deterministic_clock
        || !bridge->wall_clock_timers)
        return -1.0;
    uint64_t current = js_rt_monotonic_time_ns();
    return current >= bridge->performance_origin_ns
        ? (double) (current - bridge->performance_origin_ns)
              / 1000000.0
        : 0.0;
}

static size_t js_rt_base_heap_obtainable(const ScriptRuntime *runtime)
{
    if (runtime == NULL || runtime->quickjs_pool == NULL
        || runtime->budget == NULL) return 0;
    size_t reserved = budget_quickjs_pool_reserved_current(
        runtime->quickjs_pool);
    size_t base_room = runtime->base_memory_limit > reserved
        ? runtime->base_memory_limit - reserved : 0;
    size_t free_bytes = budget_remaining(runtime->budget);
    return base_room < free_bytes ? base_room : free_bytes;
}

/* Whether a page may add one more to `count` things of a kind that no
   standard limits (timers, observers, queued messages). The tables ask
   only past the count any page may have, and then the memory the page has
   left decides: room for as many again at JS_GROWN_ENTRY_BYTES each, up to
   what a realm needs to survive a refused allocation. The fixed bound stops
   a page that adds forever. */
enum { JS_GROWN_ENTRY_LIMIT = 65536, JS_GROWN_ENTRY_BYTES = 1024 };
static JSValue js_may_grow(JSContext *context, JSValueConst this_value,
                           int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    ScriptRuntime *runtime = bridge == NULL ? NULL : bridge->host;
    int64_t count = 0;
    /* With no count, bootstrap asks once for the realm's capacity tier.
       Use both configured ceilings, not temporary startup headroom. */
    if (argc < 1) {
        size_t page = runtime && runtime->budget ? runtime->budget->limit : 0;
        size_t heap = runtime ? runtime->base_memory_limit : 0;
        return JS_NewInt32(context,
            page >= (128u << 20) && heap >= (64u << 20) ? 4 :
            page >= (64u << 20) && heap >= (32u << 20) ? 2 : 1);
    }
    if (runtime == NULL) return JS_FALSE;
    if (argc >= 2) {
        double bytes = 0.0;
        if (JS_ToFloat64(context, &bytes, argv[1]) < 0) return JS_EXCEPTION;
        if (!(bytes >= 0.0) || bytes > (double) SIZE_MAX) return JS_FALSE;
        size_t needed = (size_t) bytes;
        size_t room = js_rt_base_heap_obtainable(runtime);
        if (room < needed) {
            (void) script_runtime_collect_and_trim(runtime);
            room = js_rt_base_heap_obtainable(runtime);
        }
        return JS_NewBool(context, room >= needed);
    }
    if (JS_ToInt64(context, &count, argv[0]) < 0) return JS_EXCEPTION;
    if (count < 0 || count >= JS_GROWN_ENTRY_LIMIT)
        return JS_FALSE;
    size_t needed = (size_t) count * JS_GROWN_ENTRY_BYTES;
    if (needed > SCRIPT_ADMISSION_MEMORY_STOP_HEADROOM_BYTES)
        needed = SCRIPT_ADMISSION_MEMORY_STOP_HEADROOM_BYTES;
    size_t room = script_runtime_heap_obtainable(runtime);
    if (room < needed
        && js_rt_gc_due(runtime)) {
        JS_RunGC(runtime->runtime);
        room = script_runtime_heap_obtainable(runtime);
    }
    return JS_NewBool(context, room >= needed);
}

static JSValue js_scheduler_now(JSContext *context,
                                JSValueConst this_value,
                                int argc, JSValueConst *argv)
{
    (void) this_value;
    (void) argc;
    (void) argv;
    double elapsed = js_rt_scheduler_sample(JS_GetContextOpaque(context));
    return elapsed < 0 ? JS_NewInt32(context, -1)
                       : JS_NewFloat64(context, elapsed);
}

static JSValue js_date_now(JSContext *context, JSValueConst this_value,
                           int argc, JSValueConst *argv)
{
    (void) this_value;
    ScriptDeterministicClockSource source;
    if (!clock_source_argument(
            context, argc, argv, SCRIPT_CLOCK_SOURCE_DATE_NOW,
            SCRIPT_CLOCK_SOURCE_DATE_CONSTRUCTOR, &source)) {
        return JS_EXCEPTION;
    }
    DomBridge *bridge = JS_GetContextOpaque(context);
    bool deterministic = bridge != NULL && bridge->deterministic_clock;
    uint64_t milliseconds = 0;
    if (deterministic) {
        const uint64_t maximum_date_ms = UINT64_C(8640000000000000);
        milliseconds = bridge->clock_wall_elapsed_ms
                           > maximum_date_ms - bridge->clock_origin_ms
            ? maximum_date_ms
            : bridge->clock_origin_ms + bridge->clock_wall_elapsed_ms;
        if (!bridge->fixed_wall_clock && bridge->clock_wall_elapsed_ms
                <= UINT64_MAX
                   - SCRIPT_DETERMINISTIC_CLOCK_CALL_QUANTUM_MS) {
            bridge->clock_wall_elapsed_ms +=
                SCRIPT_DETERMINISTIC_CLOCK_CALL_QUANTUM_MS;
        }
        clock_increment(&bridge->clock_source_counts[source]);
    } else milliseconds = wall_time_ms();
    double current = (double) milliseconds;
    if (bridge != NULL && bridge->result != NULL) {
        bridge->result->date_now_calls++;
        bridge->result->date_now_last_ms = current;
    }
    return JS_NewFloat64(context, current);
}

/* The default time zone Intl reports must be the one Date's local-time
   methods use. QuickJS derives local time from localtime_r(), so:
   - PSP: the newlib build compiles QuickJS's tm_gmtoff read to a constant
     zero (cmake/TilefinchDependencies.cmake), so Date is UTC and so is Intl.
   - A deterministic realm replaces Date's local methods with UTC ones.
   - Host: report the IANA name libc is using when it is genuinely known
     (TZ naming an installed zoneinfo file, or the /etc/localtime link),
     otherwise the current offset as an ECMA-402 offset identifier. */
#if !defined(__PSP__) && !defined(_WIN32)
#include <sys/stat.h>
#include <unistd.h>

static bool host_time_zone_name_valid(const char *name)
{
    size_t length = strlen(name);
    if (length == 0 || length >= 64 || name[0] == '/' || name[0] == '.'
        || strstr(name, "..") != NULL || strstr(name, "//") != NULL
        || name[length - 1] == '/') {
        return false;
    }
    for (size_t at = 0; at < length; at++) {
        unsigned char c = (unsigned char) name[at];
        if (!isalnum(c) && c != '/' && c != '_' && c != '-' && c != '+')
            return false;
    }
    return true;
}

static bool host_time_zone_installed(const char *name)
{
    static const char *const roots[] = {
        "/usr/share/zoneinfo/", "/var/db/timezone/zoneinfo/"};
    for (size_t at = 0; at < sizeof(roots) / sizeof(roots[0]); at++) {
        char path[160];
        struct stat info;
        int written = snprintf(path, sizeof(path), "%s%s", roots[at], name);
        if (written > 0 && (size_t) written < sizeof(path)
            && stat(path, &info) == 0 && S_ISREG(info.st_mode)) {
            return true;
        }
    }
    return false;
}

static const char *host_time_zone_from_path(const char *path)
{
    const char *marker = strstr(path, "zoneinfo/");
    return marker == NULL ? NULL : marker + strlen("zoneinfo/");
}
#endif

void js_rt_default_time_zone(const DomBridge *bridge, char *out,
                                    size_t capacity)
{
    snprintf(out, capacity, "UTC");
    if (bridge != NULL && bridge->deterministic_clock) return;
#if !defined(__PSP__) && !defined(_WIN32)
    const char *candidate = NULL;
    char link[256];
    const char *tz = getenv("TZ");
    if (tz != NULL) {
        if (tz[0] == ':') tz++;
        candidate = tz[0] == '/' ? host_time_zone_from_path(tz) : tz;
        /* POSIX: an empty TZ means UTC. */
        if (tz[0] == '\0') return;
    } else {
        ssize_t length = readlink("/etc/localtime", link, sizeof(link) - 1);
        if (length > 0) {
            link[length] = '\0';
            candidate = host_time_zone_from_path(link);
        }
    }
    if (candidate != NULL && host_time_zone_name_valid(candidate)
        && host_time_zone_installed(candidate)) {
        static const char *const utc_aliases[] = {
            "UTC", "Etc/UTC", "Etc/UCT", "UCT", "Etc/GMT", "GMT",
            "Etc/Universal", "Universal", "Etc/Zulu", "Zulu", "Etc/GMT0",
            "GMT0", "Etc/GMT+0", "Etc/GMT-0", "GMT+0", "GMT-0",
            "Etc/Greenwich", "Greenwich"};
        for (size_t at = 0; at < sizeof(utc_aliases) / sizeof(utc_aliases[0]);
             at++) {
            if (strcmp(candidate, utc_aliases[at]) == 0) return;
        }
        if (strlen(candidate) < capacity) {
            snprintf(out, capacity, "%s", candidate);
            return;
        }
    }
    time_t now = time(NULL);
    struct tm local;
    if (localtime_r(&now, &local) == NULL) return;
    long offset_minutes = local.tm_gmtoff / 60;
    if (offset_minutes == 0) return;
    long magnitude = offset_minutes < 0 ? -offset_minutes : offset_minutes;
    snprintf(out, capacity, "%c%02ld:%02ld", offset_minutes < 0 ? '-' : '+',
             magnitude / 60, magnitude % 60);
#endif
}

static JSValue js_document_current_script(JSContext *context,
                                          JSValueConst this_value,
                                          int argc, JSValueConst *argv)
{
    (void) this_value; (void) argc; (void) argv;
    DomBridge *bridge = JS_GetContextOpaque(context);
    return bridge == NULL ? JS_NULL
                          : JS_DupValue(context, bridge->current_script);
}

static JSValue js_script_force_async(JSContext *context,
                                     JSValueConst this_value,
                                     int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *node = argc > 0
        ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    ScriptElementState *state = js_rt_script_element_state_find(bridge, node);
    return JS_NewBool(context, state != NULL && state->programmatic
                               && state->html && state->force_async);
}

static JSValue js_script_async_assigned(JSContext *context,
                                        JSValueConst this_value,
                                        int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *node = argc > 0
        ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    ScriptElementState *state = js_rt_script_element_state_find(bridge, node);
    if (state != NULL && state->programmatic && state->html) {
        state->force_async = false;
    }
    return JS_UNDEFINED;
}

/* HTMLOrSVGElement.nonce: (handle) reads [[CryptographicNonce]];
   (handle, value) sets it without touching the content attribute and
   returns false when the element cannot hold a slot, so the caller falls
   back to the attribute. */
JS_RT_GUARDED_NATIVE(static, js_element_nonce)(JSContext *context, JSValueConst this_value,
                                int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *node = argc > 0
        ? js_rt_bridge_node_arg(context, bridge, argv[0]) : NULL;
    if (JS_HasException(context)) return JS_EXCEPTION;
    size_t length = 0;
    if (argc < 2) {
        const char *nonce = document_element_nonce(node, &length);
        return JS_NewStringLen(context, nonce == NULL ? "" : nonce, length);
    }
    const char *value = JS_ToCStringLen(context, &length, argv[1]);
    if (value == NULL) return JS_EXCEPTION;
    bool stored = bridge != NULL && document_element_set_nonce(
        bridge->document, node, value, length);
    JS_FreeCString(context, value);
    return JS_NewBool(context, stored);
}

static JSValue js_post_message_impl(JSContext *context,
                                    int argc, JSValueConst *argv,
                                    bool keyed)
{
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || argc < 3) {
        return JS_ThrowTypeError(context, "frame messaging is not configured");
    }
    int64_t target = 0;
    if (JS_ToInt64(context, &target, argv[0]) < 0) return JS_EXCEPTION;
    size_t json_length = 0, origin_length = 0, task_kind_length = 0;
    const char *json = JS_ToCStringLen(context, &json_length, argv[1]);
    const char *origin = json != NULL
        ? JS_ToCStringLen(context, &origin_length, argv[2]) : NULL;
    const char *task_kind = origin != NULL && argc >= 4
        ? JS_ToCStringLen(context, &task_kind_length, argv[3]) : NULL;
    int64_t task_sequence = 0;
    bool task_valid = origin != NULL && (argc < 4 || (task_kind != NULL
        && (argc < 5 || JS_ToInt64(context, &task_sequence, argv[4]) == 0)));
    if (json == NULL || origin == NULL || !task_valid) {
        if (json != NULL) JS_FreeCString(context, json);
        if (origin != NULL) JS_FreeCString(context, origin);
        if (task_kind != NULL) JS_FreeCString(context, task_kind);
        return JS_EXCEPTION;
    }
    if (task_sequence < 0) {
        JS_FreeCString(context, task_kind);
        JS_FreeCString(context, origin);
        JS_FreeCString(context, json);
        return JS_ThrowRangeError(
            context, "message task sequence must be non-negative");
    }
    bool valid = json_length <= SCRIPT_FRAME_MESSAGE_BYTE_LIMIT
        && origin_length <= 2048;
    /* All coercions (which may run JS) are complete. The navigation callback
       copies these bytes before it returns, without calling page script. */
    const uint8_t *key_bytes = NULL;
    size_t key_length = 0;
    JSValue key_buffer = JS_UNDEFINED;
    if (keyed && valid) {
        if (argc < 6) {
            JS_ThrowTypeError(context, "missing private message data");
        } else {
            size_t offset = 0, element = 0, storage = 0;
            /* The private caller provides a Uint8Array. Validate the view
               bounds without invoking any author-defined property hooks. */
            key_buffer = JS_GetTypedArrayBuffer(
                context, argv[5], &offset, &key_length, &element);
            if (!JS_IsException(key_buffer)) {
                const uint8_t *data = JS_GetArrayBuffer(
                    context, &storage, key_buffer);
                if (data != NULL && element == 1 && offset <= storage
                    && key_length <= storage - offset) {
                    key_bytes = data + offset;
                } else if (!JS_HasException(context)) {
                    JS_ThrowTypeError(context, "invalid private message data");
                }
            }
        }
        if (key_bytes == NULL) {
            JS_FreeValue(context, key_buffer);
            if (task_kind != NULL) JS_FreeCString(context, task_kind);
            JS_FreeCString(context, origin);
            JS_FreeCString(context, json);
            return JS_EXCEPTION;
        }
        valid = key_length != 0
            && key_length <= SCRIPT_FRAME_MESSAGE_BYTE_LIMIT - json_length
            && memchr(json, '\0', json_length) == NULL
            && memchr(origin, '\0', origin_length) == NULL;
    }
    /* A WindowProxy may outlive a detached iframe's browsing context.
       postMessage to that discarded target is a silent no-op in browsers;
       absence of our optional navigation bridge must not leak as an author
       exception. */
    bool queued = valid && (bridge->post_message == NULL
        || bridge->post_message(
            bridge->post_message_opaque, bridge->host, (long) target,
            json, origin, task_kind == NULL ? "unknown" : task_kind,
            (uint64_t) task_sequence, key_bytes, key_length));
    JS_FreeValue(context, key_buffer);
    if (task_kind != NULL) JS_FreeCString(context, task_kind);
    JS_FreeCString(context, origin);
    JS_FreeCString(context, json);
    if (!queued) return JS_ThrowInternalError(context,
                                               "message queue rejected postMessage");
    return JS_UNDEFINED;
}

static JSValue js_post_message(JSContext *context, JSValueConst this_value,
                               int argc, JSValueConst *argv)
{
    (void) this_value;
    return js_post_message_impl(context, argc, argv, false);
}

static JSValue js_post_key_message(JSContext *context, JSValueConst this_value,
                                   int argc, JSValueConst *argv)
{
    (void) this_value;
    return js_post_message_impl(context, argc, argv, true);
}

/* FNV-1a over a URL up to its fragment; 0 means "none". */
static uint64_t js_rt_popunder_hash(const char *url)
{
    if (url == NULL || url[0] == '\0') return 0;
    uint64_t hash = UINT64_C(14695981039346656037);
    for (const char *at = url; *at != '\0' && *at != '#'; at++) {
        hash ^= (unsigned char) *at;
        hash *= UINT64_C(1099511628211);
    }
    return hash == 0 ? 1 : hash;
}

/* The popunder guard compares sites (scheme and registrable domain). */
static uint64_t js_rt_popunder_site(const char *url)
{
    char site[TILEFINCH_ORIGIN_SERIALIZED_LIMIT];
    return url != NULL && tilefinch_url_site_key(url, site, sizeof(site))
        ? js_rt_popunder_hash(site) : 0;
}

/* Popunder guard. Tilefinch opens no auxiliary windows, so a page that
   answers a user activation by opening the content in a new window and
   sending this (opener) document elsewhere would replace the page the user
   asked for with that other destination. While the activation that asked
   for the window is transient, a script navigation of the top-level
   document is refused when its site is none of: the document's, the
   requested window's, and the activated hyperlink's destination's. The
   hyperlink, when there is one, is followed instead: it is what the user
   pressed. Unless the page cancelled the click, the browser follows it as
   the click's default action, so the guard leaves it to that one load
   (script_runtime_note_link_default). Runs at both ends of the pattern,
   since pages call window.open() and assign location in either order. */
static void js_rt_bridge_filter_popunder(DomBridge *bridge)
{
    if (bridge == NULL || !bridge->navigation_requested
        || bridge->new_window_expires_ms == 0 || bridge->host == NULL
        || bridge->host->document_scope != SCRIPT_DOCUMENT_SCOPE_TOP_LEVEL
        || bridge->document_url == NULL) return;
    if (js_rt_bridge_elapsed_ms(bridge) >= bridge->new_window_expires_ms) {
        bridge->new_window_expires_ms = 0;
        return;
    }
    uint64_t target = js_rt_popunder_site(bridge->navigation_url);
    if (target == 0 || target == js_rt_popunder_site(bridge->document_url)
        || target == bridge->new_window_site
        || target == js_rt_popunder_site(bridge->activation_link_url))
        return;
    bool follow_link = bridge->activation_link_url != NULL
        && !bridge->activation_link_default
        && js_rt_popunder_hash(bridge->activation_link_url)
               != js_rt_popunder_hash(bridge->document_url);
#if !defined(TILEFINCH_NO_TRACE)
    if (getenv("TILEFINCH_TRACE_NAVIGATION_REQUESTS") != NULL) {
        fprintf(stderr,
                "tilefinch-script-navigation: refused=popunder url=\"%s\" "
                "follow=\"%s\"\n", bridge->navigation_url,
                follow_link ? bridge->activation_link_url : "");
    }
#endif
    bridge->navigation_requested = false;
    bridge->navigation_replace = false;
    bridge->navigation_user_activated = false;
    bridge->navigation_url[0] = '\0';
    if (!follow_link) return;
    snprintf(bridge->navigation_url, sizeof(bridge->navigation_url), "%s",
             bridge->activation_link_url);
    bridge->navigation_requested = true;
    bridge->navigation_user_activated = true;
    bridge->navigation_follows_link = true;
}

/* window.open() returns null even when the host offers a separate window.
   During a user activation,
   a request for an HTTP(S) document arms the popunder guard. A blank
   window, which the page would fill itself, does not: pages commonly fall
   back to navigating in place when such a window fails to open. */
static JSValue js_note_new_window(JSContext *context,
                                  JSValueConst this_value,
                                  int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || argc < 1
        || !js_rt_bridge_user_activation_is_active(bridge))
        return JS_UNDEFINED;
    size_t length = 0;
    const char *url = JS_ToCStringLen(context, &length, argv[0]);
    if (url == NULL) return JS_EXCEPTION;
    char resolved[TILEFINCH_URL_SERIALIZED_LIMIT];
    const char *base = js_rt_bridge_calculated_base_url(bridge);
    bool document = length > 0 && length < sizeof(resolved) && base != NULL
        && tilefinch_url_resolve(base, url, resolved, sizeof(resolved))
        && (strncmp(resolved, "https://", 8) == 0
            || strncmp(resolved, "http://", 7) == 0);
    JS_FreeCString(context, url);
    if (!document) return JS_UNDEFINED;
    bridge->new_window_site = js_rt_popunder_site(resolved);
    bridge->new_window_expires_ms = bridge->user_activation_expires_ms;
    js_rt_bridge_filter_popunder(bridge);
#ifdef TILEFINCH_WINDOW_ACTIONS
    if (argc > 1 && JS_IsBool(argv[1]) && JS_ToBool(context, argv[1])
        && bridge->host && bridge->host->offer_new_windows
        && bridge->host->document_scope == SCRIPT_DOCUMENT_SCOPE_TOP_LEVEL
        && !bridge->window_offer) {
        size_t bytes = strlen(resolved) + 1;
        bridge->window_offer = budget_malloc(bridge->budget, bytes);
        if (bridge->window_offer) {
            memcpy(bridge->window_offer, resolved, bytes);
            js_rt_bridge_consume_user_activation(bridge);
        }
    }
#endif
    return JS_UNDEFINED;
}

static JSValue js_request_navigation(JSContext *context,
                                     JSValueConst this_value,
                                     int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || argc < 1)
        return JS_ThrowTypeError(context, "navigation URL is required");
    if (JS_IsNumber(argv[0])) {
        /* A step into another document. The owner resolves the address. */
        int32_t delta = 0;
        ScriptHistoryTarget target = {0};
        if (bridge->history_callback == NULL || bridge->history_lookup == NULL
            || bridge->host == NULL
            || bridge->host->document_scope != SCRIPT_DOCUMENT_SCOPE_TOP_LEVEL
            || JS_ToInt32(context, &delta, argv[0]) < 0
            || bridge->history_lookup(bridge->history_opaque, delta, &target)
                   != SCRIPT_HISTORY_OTHER_DOCUMENT) return JS_FALSE;
        bridge->navigation_url[0] = '\0';
        bridge->navigation_delta = delta;
        bridge->navigation_requested = true;
        bridge->navigation_follows_link = false;
        bridge->navigation_replace = bridge->navigation_reload = false;
        bridge->navigation_user_activated =
            js_rt_bridge_user_activation_is_active(bridge);
        return JS_TRUE;
    }
    size_t length = 0;
    const char *url = JS_ToCStringLen(context, &length, argv[0]);
    if (url == NULL) return JS_EXCEPTION;
    bool valid = length > 0 && length < sizeof(bridge->navigation_url)
                 && (strncmp(url, "https://", 8) == 0
                     || strncmp(url, "http://", 7) == 0);
    if (!valid) {
        JS_RT_XHR_COUNT(bridge->host, navigation_refused);
        JS_FreeCString(context, url);
        return JS_ThrowTypeError(context, "invalid navigation URL");
    }
    snprintf(bridge->navigation_url, sizeof(bridge->navigation_url), "%s",
             url);
    bridge->navigation_requested = true;
    bridge->navigation_delta = 0;
    bridge->navigation_follows_link = false;
    JS_RT_XHR_COUNT(bridge->host, navigation_accepted);
    bridge->navigation_replace = argc > 1
                                 && JS_ToBool(context, argv[1]) > 0;
    bridge->navigation_reload = argc > 2
                                && JS_ToBool(context, argv[2]) > 0;
    /* Snapshot at the request boundary. The host may not consume this until
       a later turn, after the transient activation itself has expired. */
    bridge->navigation_user_activated =
        js_rt_bridge_user_activation_is_active(bridge);
#if !defined(TILEFINCH_NO_TRACE)
    if (getenv("TILEFINCH_TRACE_NAVIGATION_REQUESTS") != NULL) {
        fprintf(stderr,
                "tilefinch-script-navigation: replace=%d url=\"%s\"\n",
                bridge->navigation_replace ? 1 : 0,
                bridge->navigation_url);
    }
#endif
    JS_FreeCString(context, url);
    js_rt_bridge_filter_popunder(bridge);
    return JS_UNDEFINED;
}

/* __tilefinchNavigateFrame(handle, kind, url, body, contentType, mute):
   leaves a frame's navigation for the page's owner. Null when no page owns
   this realm: nothing then loads the frame but the bootstrap itself. */
static JSValue js_navigate_frame(JSContext *context, JSValueConst this_value,
                                 int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    int64_t handle = 0;
    int32_t kind = 0;
    if (bridge == NULL || !bridge->frames_owned) return JS_NULL;
    if (argc < 2) return JS_FALSE;
    if (JS_ToInt64(context, &handle, argv[0]) < 0
        || JS_ToInt32(context, &kind, argv[1]) < 0)
        return JS_EXCEPTION;
    if ((handle <= 0 && handle != SCRIPT_FRAME_SELF)
        /* A frame sends itself to addresses. Markup in memory would take the
           origin of the page around it. */
        || (handle == SCRIPT_FRAME_SELF && kind != SCRIPT_FRAME_GET
            && kind != SCRIPT_FRAME_FORM && kind != SCRIPT_FRAME_POST))
        return JS_FALSE;
    size_t length = 0;
    const char *url = argc > 2 ? JS_ToCString(context, argv[2]) : "";
    if (url == NULL) return JS_EXCEPTION;
    /* Coerce all string arguments before borrowing any ArrayBuffer pointer so
       a throwing or mutating toString() cannot detach the buffer underneath. */
    const char *type = argc > 4 ? JS_ToCString(context, argv[4]) : "";
    if (type == NULL) {
        if (argc > 2) JS_FreeCString(context, url);
        return JS_EXCEPTION;
    }
    /* A form with a file in it is bytes. */
    bool binary = argc > 3 && JS_IsObject(argv[3]);
    const char *body = NULL;
    bool readable = true;
    if (argc > 3 && !JS_IsUndefined(argv[3])) {
        if (binary) {
            body = (const char *) JS_GetArrayBuffer(context, &length, argv[3]);
            if (body == NULL && (length != 0 || JS_HasException(context)))
                readable = false;
        } else {
            body = JS_ToCStringLen(context, &length, argv[3]);
            if (body == NULL) readable = false;
        }
    }
    ScriptFrameNavigation *navigation = !readable ? NULL
        : script_frame_navigation_create(
              bridge->budget, (ScriptFrameNavigationKind) kind, url,
              handle == SCRIPT_FRAME_SELF ? bridge->document_url : NULL,
              type, body, length);
    if (argc > 2) JS_FreeCString(context, url);
    if (body != NULL && !binary) JS_FreeCString(context, body);
    if (argc > 4) JS_FreeCString(context, type);
    if (!readable)
        return JS_HasException(context)
            ? JS_EXCEPTION
            : JS_ThrowTypeError(context, "invalid frame navigation body");
    if (navigation == NULL) return JS_ThrowOutOfMemory(context);
    navigation->mute = argc > 5 && JS_ToBool(context, argv[5]) > 0;
    navigation->reload = argc > 6 && JS_ToBool(context, argv[6]) > 0;
    script_runtime_queue_frame_navigation(bridge->host, (long) handle,
                                          navigation);
    return JS_TRUE;
}

static JSValue js_user_activation_state(JSContext *context,
                                        JSValueConst this_value,
                                        int argc, JSValueConst *argv)
{
    (void) this_value;
    (void) argc;
    (void) argv;
    DomBridge *bridge = JS_GetContextOpaque(context);
    unsigned state = 0;
    if (js_rt_bridge_user_activation_is_active(bridge)) state |= 1u;
    if (bridge != NULL && bridge->user_activation_has_been_active) state |= 2u;
    return JS_NewInt32(context, (int32_t) state);
}

#ifdef TILEFINCH_LOCAL_PAYLOADS
ScriptLocalPayload *script_runtime_take_local(ScriptRuntime *runtime, bool audio)
{
    if (!runtime) return NULL;
    ScriptLocalPayload **slot = audio ? &runtime->bridge.local_sound : &runtime->bridge.local_file;
    ScriptLocalPayload *result = *slot;
    *slot = NULL;
    return result;
}

static ScriptLocalPayload *local_bytes(JSContext *ctx, DomBridge *bridge, JSValueConst buffer)
{
    size_t length = 0;
    uint8_t *bytes = JS_GetArrayBuffer(ctx, &length, buffer);
    if (!bytes && JS_HasException(ctx)) return NULL;
    if (length > 1024u * 1024u) return NULL;
    ScriptLocalPayload *p = budget_malloc(bridge->budget, sizeof(*p) + length);
    if (p) {
        p->length = length;
        p->filename[0] = 0;
        if (length) memcpy(p->bytes, bytes, length);
    }
    return p;
}

static JSValue js_local_file(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv)
{
    (void)self;
    DomBridge *b = JS_GetContextOpaque(ctx);
    int64_t handle;
    size_t slot;
    if (!b || !b->host || b->host->document_scope != SCRIPT_DOCUMENT_SCOPE_TOP_LEVEL ||
        b->local_file || argc < 1 || !js_rt_bridge_user_activation_is_active(b)) return JS_FALSE;
    if (JS_ToInt64(ctx, &handle, argv[0]) < 0) return JS_EXCEPTION;
    if (!js_rt_bridge_node_slot_for_handle(b, handle, &slot)) return JS_FALSE;
    lxb_dom_node_t *node = b->nodes[slot];
    ScriptLocalPayload *p = NULL;
    if (argc == 1 && node && node->local_name == LXB_TAG_INPUT &&
        bridge_node_is_connected(node)) {
        p = budget_calloc(b->budget, 1, sizeof(*p));
    } else if (argc == 3 && node && node->local_name == LXB_TAG_A && JS_IsString(argv[1])) {
        size_t length;
        const char *name = JS_ToCStringLen(ctx, &length, argv[1]);
        if (!name) return JS_EXCEPTION;
        p = local_bytes(ctx, b, argv[2]);
        if (p) {
            const bool use_name = length && length < sizeof(p->filename) &&
                strlen(name) == length && !strpbrk(name, "/\\:\r\n") && name[0] != '.';
            strcpy(p->filename, use_name ? name : "download.bin");
        }
        JS_FreeCString(ctx, name);
    }
    if (!p) return JS_HasException(ctx) ? JS_EXCEPTION : JS_FALSE;
    js_rt_bridge_consume_user_activation(b);
    p->handle = handle;
    b->local_file = p;
    return JS_TRUE;
}
#endif

JS_RT_GUARDED_NATIVE(static, js_request_media)(JSContext *context,
                                               JSValueConst this_value,
                                               int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    int64_t handle = 0;
    int32_t command = -1;
    size_t slot = 0;
    if (bridge == NULL || argc < 2) return JS_FALSE;
#ifdef TILEFINCH_HOST_VIEWS
    if (bridge->execution_policy.media_disabled) return JS_NULL;
#endif
    if (JS_ToInt64(context, &handle, argv[0]) < 0
        || JS_ToInt32(context, &command, argv[1]) < 0) {
        return JS_EXCEPTION;
    }
    if (command < SCRIPT_MEDIA_COMMAND_LOAD
        || command > SCRIPT_MEDIA_COMMAND_SEEK
        || !js_rt_bridge_node_slot_for_handle(bridge, handle, &slot)) {
        return JS_FALSE;
    }
    lxb_dom_node_t *node = bridge->nodes[slot];
    if (node == NULL
        || (node->local_name != LXB_TAG_VIDEO
            && node->local_name != LXB_TAG_AUDIO)) {
        return JS_FALSE;
    }
    ScriptMediaRequest request = {
        .command = (ScriptMediaCommand) command,
        .node_handle = handle,
        .audio_only = node->local_name == LXB_TAG_AUDIO,
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE
    };
    size_t title_length = 0;
    const char *title = document_attribute(node, "title", &title_length);
    if (title != NULL) {
        if (title_length >= sizeof(request.title)) {
            title_length = sizeof(request.title) - 1u;
            /* Cut at a character boundary, never inside a UTF-8
               sequence: back off while the first dropped byte continues
               one. */
            while (title_length > 0
                   && ((unsigned char) title[title_length] & 0xC0u)
                          == 0x80u)
                title_length--;
        }
        memcpy(request.title, title, title_length);
        request.title[title_length] = '\0';
    }
    TilefinchCorsSettings cors_settings = document_cors_settings(node);
    if (cors_settings != TILEFINCH_CORS_SETTINGS_NONE) {
        request.mode = TILEFINCH_REQUEST_MODE_CORS;
        request.credentials =
            tilefinch_cors_settings_credentials(cors_settings, true);
    }
    if (argc >= 3) {
        size_t length = 0;
        const char *source = JS_ToCStringLen(context, &length, argv[2]);
        if (source == NULL) return JS_EXCEPTION;
        bool valid = length == 0
            || (length < sizeof(request.source)
                && (strncmp(source, "https://", 8) == 0
                    || strncmp(source, "http://", 7) == 0
#ifdef TILEFINCH_LOCAL_PAYLOADS
                    || (request.audio_only && argc >= 5 && !strncmp(source, "blob:", 5))
#endif
                    ));
        if (valid) memcpy(request.source, source, length + 1u);
        JS_FreeCString(context, source);
        /* null denotes an unsupported source; false below is a policy refusal. */
        if (!valid) return JS_NULL;
    }
    if ((command == SCRIPT_MEDIA_COMMAND_LOAD
         || command == SCRIPT_MEDIA_COMMAND_PLAY
         || command == SCRIPT_MEDIA_COMMAND_SEEK)
        && request.source[0] == '\0') return JS_FALSE;
    /* Native PSP network media takeover (Media Engine + fullscreen video/audio
       + stopping Web Audio and microphone capture) requires user activation;
       trusted local-app blob: audio payloads remain allowed. */
    if (command == SCRIPT_MEDIA_COMMAND_PLAY
#ifdef TILEFINCH_LOCAL_PAYLOADS
        && (!bridge->allow_blob_audio
            || strncmp(request.source, "blob:", 5) != 0)
#endif
        && !js_rt_bridge_user_activation_is_active(bridge)) {
        return JS_FALSE;
    }
    if (command == SCRIPT_MEDIA_COMMAND_SEEK) {
        if (argc < 4) return JS_FALSE;
        if (JS_ToFloat64(context, &request.value, argv[3]) < 0)
            return JS_EXCEPTION;
        if (!(request.value >= 0)) return JS_FALSE;
    }
    /* Re-validate handle->slot after JS coercions (argv[2]/argv[3]) before
       allocating or pinning the slot. */
    if (!js_rt_bridge_node_slot_for_handle(bridge, handle, &slot)
        || bridge->nodes[slot] == NULL
        || (bridge->nodes[slot]->local_name != LXB_TAG_VIDEO
            && bridge->nodes[slot]->local_name != LXB_TAG_AUDIO)) {
        return JS_FALSE;
    }
    /* A seek on the same resource can follow a play/pause/load in the
       same event. Keep only the last position, sharing the request URL. */
    bool same_seek = command == SCRIPT_MEDIA_COMMAND_SEEK
        && bridge->media_node_handle == handle && bridge->media_source
        && bridge->media_mode == request.mode
        && bridge->media_credentials == request.credentials
        && strcmp(bridge->media_source, request.source) == 0;
    if (bridge->media_requested && command == SCRIPT_MEDIA_COMMAND_SEEK && !same_seek)
        return JS_FALSE;
    if (same_seek && bridge->media_requested) {
        /* Local payloads are transferred once, along with the first command. */
        if (!strncmp(request.source, "blob:", 5)) return JS_FALSE;
        bridge->media_value = request.value;
        bridge->media_followup_seek = bridge->media_command != SCRIPT_MEDIA_COMMAND_SEEK;
        return JS_TRUE;
    }
    char *source_copy = NULL;
    if (request.source[0] != '\0') {
        source_copy = js_rt_dynamic_copy_text(
            bridge->budget, request.source);
        if (source_copy == NULL) {
            return JS_ThrowOutOfMemory(context);
        }
    }
#ifdef TILEFINCH_LOCAL_PAYLOADS
    ScriptLocalPayload *sound = NULL;
    if (!strncmp(request.source, "blob:", 5)) {
        sound = local_bytes(context, bridge, argv[4]);
        if (!sound) {
            budget_free(bridge->budget, source_copy);
            return JS_HasException(context) ? JS_EXCEPTION : JS_FALSE;
        }
        sound->handle = handle;
    }
    budget_free(bridge->budget, bridge->local_sound);
    bridge->local_sound = sound;
#endif
    /* A seek continues playback only on the same authorized resource.
       Seeking an idle player must never grant playback permission. */
    int64_t displaced = bridge->media_node_handle;
    bridge->media_repeatable = command == SCRIPT_MEDIA_COMMAND_PLAY
        ? strncmp(request.source, "blob:", 5) != 0
        : same_seek && bridge->media_repeatable;
    bridge->media_followup_seek = false;
    bridge->media_release_after_request = false;
    budget_free(bridge->budget, bridge->media_source);
    bridge->media_command = request.command;
    bridge->media_audio_only = request.audio_only;
    bridge->media_node_handle = request.node_handle;
    bridge->media_value = request.value;
    bridge->media_mode = request.mode;
    bridge->media_credentials = request.credentials;
    bridge->media_source = source_copy;
    memcpy(bridge->media_title, request.title, sizeof(bridge->media_title));
    bridge->media_requested = true;
    if (js_rt_bridge_node_slot_for_handle(bridge, handle, &slot)) {
        bridge_pin_node_slot(bridge, slot);
    }
    if (displaced && displaced != handle) bridge_release_native_node_pin(bridge, displaced);
    return JS_TRUE;
}

static JSValue js_request_scroll(JSContext *context, JSValueConst this_value,
                                 int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    double requested = 0;
    if (bridge == NULL || argc < 1 || JS_ToFloat64(context, &requested,
                                                   argv[0]) < 0) {
        return JS_ThrowTypeError(context, "scroll position is required");
    }
    /* Return the position the native viewport can actually represent.  The
       JavaScript scroll properties and geometry bridge must observe that
       accepted position in this task, before navigation consumes the queued
       history update.  The navigation-side clamp remains as a defensive
       boundary for callers that do not originate in JavaScript. */
    if (!(requested >= 0)) requested = 0; /* Also makes NaN become zero. */
    if (requested > INT_MAX) requested = INT_MAX;
    int next = (int) requested;
    /* Positive requests observe geometry, just like a root size read.
       Refresh a dirty extent as well as a truncated one: a page can grow
       or shrink and call scrollTo in the same callback. Zero needs no
       measurement on a full layout. The resulting geometry can be adopted
       by the relayout that publishes the mutation. This forced layout is
       deliberate (CSSOM View clamps to the current scrolling area, and
       Chromium updates layout for every scrollTo but (0, 0)): the
       accepted position is returned and read back as scrollY in this task,
       so deferring it would publish an unclamped position. */
    if (next != 0) js_rt_bridge_note_parser_writes_for_layout(bridge);
    if (js_rt_bridge_layout_truncated(bridge)
        || (next > 0 && bridge->relayout_dirty != NULL
            && *bridge->relayout_dirty))
        (void) js_rt_bridge_flush_synchronous_layout(bridge, NULL);
    const LayoutDocument *layout = js_rt_bridge_layout(bridge);
    if (layout == NULL && js_rt_bridge_layout_truncated(bridge)
        && bridge->layout_region_end > 0)
        layout = bridge->layout;
    if (layout != NULL) {
        int maximum = layout->height > bridge->viewport_height
            ? layout->height - bridge->viewport_height : 0;
        if (next > maximum) next = maximum;
    }
    bridge->page_scroll_y = next;
    bridge->scroll_y = next;
    bridge->scroll_requested = true;
    return JS_NewInt32(context, next);
}

/* __tilefinchGeometry's fields, in definition order. */
enum {
    GEOMETRY_x, GEOMETRY_y, GEOMETRY_retained, GEOMETRY_authoritative,
    GEOMETRY_width, GEOMETRY_height, GEOMETRY_clientWidth,
    GEOMETRY_clientHeight, GEOMETRY_scrollWidth, GEOMETRY_scrollHeight,
    GEOMETRY_scrollLeft, GEOMETRY_scrollTop, GEOMETRY_FIELD_COUNT,
    GEOMETRY_clipLeft = GEOMETRY_FIELD_COUNT, GEOMETRY_clipTop,
    GEOMETRY_clipRight, GEOMETRY_clipBottom, GEOMETRY_inRoot,
    GEOMETRY_OBSERVER_FIELD_COUNT
};
static const char *const geometry_field_names[GEOMETRY_FIELD_COUNT] = {
    "x", "y", "retained", "authoritative", "width", "height",
    "clientWidth", "clientHeight", "scrollWidth", "scrollHeight",
    "scrollLeft", "scrollTop",
};

/* Range boundaries count UTF-16 code units; retained commands borrow
   UTF-8 slices of the text node. Do not split a supplementary glyph. */
size_t js_rt_text_boundary(const char *text, size_t length,
                                  uint32_t units, bool end)
{
    size_t offset = 0;
    while (units && offset < length) {
        unsigned code;
        size_t step = font_utf8_next(text + offset, length - offset, &code);
        if (!step) break;
        if (code > 0xffff && units == 1) return end ? offset + step : offset;
        units -= code > 0xffff ? 2u : 1u;
        offset += step;
    }
    return offset;
}

static JSValue range_text_rects(JSContext *ctx, const LayoutDocument *layout,
                                lxb_dom_node_t *node, uint32_t from, uint32_t to,
                                int dx, int dy, int scroll, uint32_t resume)
{
    if (!layout || !node || node->type != LXB_DOM_NODE_TYPE_TEXT || from > to)
        return JS_NULL;
    size_t length = 0;
    const char *data = document_text_data(node, &length);
    if (!data || !length) return JS_NULL;
    const LayoutNodeBox *owner = NULL;
    for (lxb_dom_node_t *p = node->parent; p && !owner; p = p->parent)
        owner = layout_box_for_node(layout, p);
    if (!owner) return JS_NULL;
    size_t begin = js_rt_text_boundary(data, length, from, false);
    size_t end = from == to ? begin : js_rt_text_boundary(data, length, to, true);
    JSValue result = JS_NewArray(ctx);
    if (JS_IsException(result)) return result;
    uint32_t at = 0;
    size_t first = owner->command_start;
    if (resume > first) first = resume;
    for (size_t i = first; i < owner->command_end && i < layout->count; i++) {
        /* One trailing command index, not a partial rectangle. Resume the
           same text node without growing the native result or rescanning. */
        if (at == 4 * 256) {
            if (js_rt_define_index(ctx, result, at, JS_NewUint32(ctx, (uint32_t)i)) < 0) {
                JS_FreeValue(ctx, result);
                return JS_EXCEPTION;
            }
            break;
        }
        const DrawCommand *cmd = &layout->commands[i];
        if (cmd->type != DRAW_TEXT || !cmd->text_length ||
            draw_command_is_text_shadow(cmd) || cmd->width < 0) continue;
        uintptr_t offset = (uintptr_t)cmd->text - (uintptr_t)data;
        if (offset > length || cmd->text_length > length - offset) continue;
        size_t last = offset + cmd->text_length;
        if (begin == end ? begin < offset || begin > last
                         : begin >= last || end <= offset) continue;
        int left = layout_text_prefix_width(
            layout, cmd, begin > offset ? begin - offset : 0, true, NULL);
        int right = begin == end ? left
            : layout_text_prefix_width(layout, cmd, end - offset, true, NULL);
        if (right < left) right = left;
        int shift = draw_command_text_rtl(cmd) ? cmd->width - right : left;
        bool fixed = layout->command_flags &&
            (layout->command_flags[i] & LAYOUT_COMMAND_FIXED);
        /* The font's own height, as an inline box reports, not the line's. */
        const FontFace *face = draw_command_text_face(layout, cmd).face;
        int size = draw_command_text_font_size_fixed(cmd);
        int top = 0, height = cmd->height, ascent = 0, content = 0;
        int baseline = font_line_baseline_at_size(face, size, height);
        if (baseline >= 0
            && font_content_area_at_size(face, size, &ascent, &content)) {
            top = baseline - ascent;
            height = content;
        }
        double rect[] = { (double)cmd->x + dx + shift,
                          (double)cmd->y + top + (fixed ? scroll + (double)dy : dy),
                          right - left, height };
        for (unsigned j = 0; j < 4; j++) {
            if (js_rt_define_index(ctx, result, at++, JS_NewFloat64(ctx, rect[j])) < 0) {
                JS_FreeValue(ctx, result);
                return JS_EXCEPTION;
            }
        }
        if (begin == end) break;
    }
    return result;
}

/* (handle, x, y): the shape or image map area at a point of the element's
   box, for elementFromPoint, which has just read that box. */
JS_RT_GUARDED_NATIVE(static, js_shape_at)(JSContext *context,
                                          JSValueConst this_value,
                                          int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    int32_t x = 0, y = 0;
    if (argc < 3 || JS_ToInt32(context, &x, argv[1]) < 0
        || JS_ToInt32(context, &y, argv[2]) < 0) {
        return js_rt_throw_type_error_if_clear(context, "missing scroll arguments");
    }
    lxb_dom_node_t *node = js_rt_bridge_node_arg(context, bridge, argv[0]);
    if (JS_HasException(context)) return JS_EXCEPTION;
    const LayoutDocument *layout = js_rt_bridge_layout(bridge);
    if (layout == NULL || bridge->stylesheet == NULL
        || !layout_node_has_shapes(node)) return JS_NewInt32(context, 0);
    node = images_shape_at(bridge->document, (Stylesheet *) bridge->stylesheet, layout,
                           node, x, y);
    return JS_NewInt64(context, node == NULL ? 0
        : (int64_t) js_rt_bridge_register_node(bridge, node));
}

JS_RT_GUARDED_NATIVE(static, js_element_geometry)(JSContext *context,
                                                  JSValueConst this_value,
                                                  int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    /* Optional private modes: -6 checks pending focus, -5 measures a
       text range, -4 adds client fragments,
       -1 is pre-transform layout
       geometry; -2 is an observer root; non-negative is an observer
       target with a root handle (0 denotes the viewport). */
    int32_t mode = -3;
    if (argc > 2 && JS_IsNumber(argv[2])
        && JS_ToInt32(context, &mode, argv[2]) < 0) return JS_EXCEPTION;
    /* Only the browser's queued intersection sample can wait. Never
       substitute an old box for a synchronous geometry read. */
    if (mode == -6)
        return JS_NewBool(context, !tilefinch_input_reference
            && bridge && bridge->layout && bridge->relayout_dirty
            && *bridge->relayout_dirty && bridge->mutations
            && (bridge->mutations->effects & SCRIPT_MUTATION_EFFECT_FOCUS_MARKER));
    bool observe = mode >= 0;
    bool untransformed = mode == -1;
    bool fragments_requested = mode == -4;
    /* Coerce all JS margin arguments before resolving DOM nodes or flushing
       layout so user valueOf() callbacks cannot invalidate retained layout
       or node pointers mid-query. */
    LayoutObserverMargin margins = {0};
    bool has_margins = observe && argc >= 8;
    if (has_margins) {
        for (unsigned side = 0; side < 4; side++) {
            int32_t value = 0;
            if (JS_ToInt32(context, &value, argv[3 + side]) < 0)
                return JS_EXCEPTION;
            margins.values[side] = value;
        }
        uint32_t mask = 0;
        if (JS_ToUint32(context, &mask, argv[7]) < 0) return JS_EXCEPTION;
        margins.percent_mask = mask;
    }
    lxb_dom_node_t *node = bridge == NULL || argc < 1 ? NULL
                           : js_rt_bridge_node_arg(context, bridge, argv[0]);
    if (JS_HasException(context)) return JS_EXCEPTION;
    if (bridge != NULL && bridge->result != NULL) {
        bridge->result->geometry_queries++;
    }
    size_t node_name_length = 0;
    const char *node_name = node == NULL ? NULL
                            : document_element_name(node, &node_name_length);
    bool document_root = node_name != NULL && node_name_length == 4
                         && strncasecmp(node_name, "html", 4) == 0;
    bool viewport_root = document_root
                         || (node_name != NULL && node_name_length == 4
                             && strncasecmp(node_name, "body", 4) == 0);
    js_rt_bridge_note_parser_writes_for_layout(bridge);
    bool dirty = bridge != NULL && bridge->relayout_dirty != NULL
        && *bridge->relayout_dirty;
    /* Script never reads a truncated layout (js_rt_bridge_layout): a
       provisional one is completed first, like a dirty one, unless this
       box is one its proven region makes the complete layout's own
       (js_rt_bridge_proven_box), answered below as the complete layout
       would. The page root's extent is never proven. */
    bool proven = bridge != NULL && !dirty && !viewport_root
        && js_rt_bridge_proven_box(bridge, node) != NULL;
    if (bridge != NULL && !proven
        && (bridge->layout == NULL
            || js_rt_bridge_layout_truncated(bridge) || dirty)) {
        if (js_rt_bridge_flush_synchronous_layout(bridge, node)) {
            if (bridge->result != NULL)
                bridge->result->geometry_synchronous_layouts++;
            if (!js_rt_notify_style_flushed(context)) return JS_EXCEPTION;
            /* A watcher may reach author-overridden script properties.
               Re-resolve the handle after that JavaScript boundary. */
            node = argc < 1 ? NULL
                : js_rt_bridge_node_arg(context, bridge, argv[0]);
            if (JS_HasException(context)) return JS_EXCEPTION;
        }
    }
    const LayoutDocument *layout = js_rt_bridge_layout(bridge);
    const LayoutNodeBox *box = node == NULL || layout == NULL
                               ? NULL
                               : layout_box_for_node(layout, node);
    /* Still truncated: the box was proven (no completion needed), or the
       complete build was refused (memory). A proven box is answered
       exactly. Anything else
       is unknown, and is not reported where script would act on it (the
       pre-layout 300x65 at the top made every lazy loader fire at once):
       the complete layout places it at or below the region, or nowhere,
       so it reads as an empty box at the region's end. The page root
       reads the published extent the reader scrolls (and navigation
       clamps to). */
    const LayoutDocument *extent = layout;
    bool unknown = false;
    int unknown_y = 0;
    if (layout == NULL && js_rt_bridge_layout_truncated(bridge)
        && bridge->layout_region_end > 0) {
        extent = bridge->layout;
        box = viewport_root ? NULL : js_rt_bridge_proven_box(bridge, node);
        if (box != NULL) {
            layout = bridge->layout;
        } else if (node != NULL && !viewport_root) {
            unknown = true;
            unknown_y = bridge->layout_region_end;
        }
    }
    if (box == NULL && document_manual_shadow_excludes(node)) {
        /* A manual slot excludes the light subtree from the box tree.
           Don't synthesize its authored width/height in the JS fallback. */
        unknown = true;
        unknown_y = 0;
    }
#ifndef TILEFINCH_NO_TRACE
    if (getenv("TILEFINCH_TRACE_GEOMETRY") != NULL) {
        size_t name_length = 0, id_length = 0;
        const char *name = node == NULL ? NULL
            : document_element_name(node, &name_length);
        const char *id = node == NULL ? NULL
            : document_attribute(node, "id", &id_length);
        fprintf(stderr,
                "geometry-query node=%.*s id=%.*s retained=%d box=%d,%d,%dx%d\n",
                (int) name_length, name == NULL ? "" : name,
                (int) id_length, id == NULL ? "" : id,
                box != NULL, box == NULL ? 0 : box->x,
                box == NULL ? 0 : box->y,
                box == NULL ? 0 : box->width,
                box == NULL ? 0 : box->height);
    }
#endif
    const LayoutInlineFragment *fragment =
        node != NULL && layout != NULL && (box == NULL || fragments_requested)
        ? layout_inline_fragment_first(layout, node) : NULL;
    LayoutNodeBox inline_box;
    if (fragment != NULL) {
        int left = fragment->x, top = fragment->y;
        int right = left + fragment->width, bottom = top + fragment->height;
        const LayoutInlineFragment *part = fragment;
        inline_box = (LayoutNodeBox) {
            .command_end = part->command, .cssom_geometry_authoritative = true
        };
        for (; part != NULL; part = layout_inline_fragment_next(layout, part)) {
            if (part->x < left) left = part->x;
            if (part->y < top) top = part->y;
            if (part->x + part->width > right) right = part->x + part->width;
            if (part->y + part->height > bottom) bottom = part->y + part->height;
            inline_box.command_start = part->command;
        }
        inline_box.x = left;
        inline_box.y = top;
        inline_box.width = right - left;
        inline_box.height = bottom - top;
        box = &inline_box;
    }
    /* Hidden with an ancestor: known to have no box, so nothing is guessed
       from its own authored size (a lazy loader took such pictures for
       visible ones). */
    bool undisplayed = box == NULL && !unknown && !viewport_root
        && node != NULL && layout != NULL
        && node->type == LXB_DOM_NODE_TYPE_ELEMENT
        && js_rt_bridge_node_undisplayed(bridge, node);
    if (undisplayed) unknown = true;
    int x = box == NULL ? 0 : box->x;
    int y = box == NULL ? unknown_y : box->y;
    LayoutScrollPlacement placement;
    bool in_root = false;
    if (observe && node != NULL && layout != NULL) {
        lxb_dom_node_t *root = mode == 0 ? NULL
            : js_rt_bridge_node_arg(context, bridge, argv[2]);
        if (JS_HasException(context)) return JS_EXCEPTION;
        bool found = layout_node_observer_placement(layout, node, root,
                                                    has_margins ? &margins : NULL,
                                                    &placement);
        in_root = mode == 0 || (root != NULL && found);
        x += placement.dx;
        y += placement.dy;
    } else if (!untransformed && layout != NULL && node != NULL && box != NULL
               && (layout->fixed_count != 0 || layout->empty_fixed_count != 0
                   || (box->cssom_geometry_authoritative
                       && box->positioned_ancestor_distance != 0))) {
        if (layout_node_scroll_placement(layout, NULL, node, &placement)) {
            x += placement.dx;
            y += placement.dy;
        }
    } else for (lxb_dom_node_t *parent =
             untransformed ? NULL : document_flat_parent(node);
         parent != NULL; parent = document_flat_parent(parent)) {
        if (bridge != NULL && bridge->result != NULL) {
            bridge->result->geometry_ancestor_visits++;
        }
        const LayoutNodeBox *ancestor = layout == NULL ? NULL
            : layout_box_for_node(layout, parent);
        if (ancestor != NULL) {
            x -= ancestor->scroll_x;
            y -= ancestor->scroll_y;
        }
    }
    int fixed_dy = 0;
    bool fixed_geometry = false;
    int viewport_dy = 0;
    if (bridge != NULL
        && layout_fixed_box_offset(layout, node, box, bridge->viewport_height,
                            untransformed ? 0 : bridge->page_scroll_y,
                            &fixed_geometry,
                            &fixed_dy)) {
        viewport_dy = fixed_dy;
    } else if (!untransformed && bridge != NULL
               && !layout_node_unpinned(layout, node)) {
        viewport_dy = -bridge->page_scroll_y;
        if (!fixed_geometry && layout != NULL && layout->sticky_count != 0) {
            layout_apply_node_sticky(layout, node, bridge->page_scroll_y,
                                     bridge->viewport_height, &x, &viewport_dy);
        }
    }
    y += viewport_dy;
    if (undisplayed) x = y = 0;
    if (mode == -5 && argc >= 5 && bridge) {
        uint32_t from, to, resume = 0;
        if (argc > 5) {
            if (!JS_IsNumber(argv[5])) return JS_NULL;
            if (JS_ToUint32(context, &resume, argv[5]) < 0) return JS_EXCEPTION;
        }
        if (!JS_IsNumber(argv[3]) || !JS_IsNumber(argv[4])) return JS_NULL;
        if (JS_ToUint32(context, &from, argv[3]) < 0 ||
            JS_ToUint32(context, &to, argv[4]) < 0) return JS_EXCEPTION;
        return range_text_rects(context, layout, node, from, to,
                                x - (box ? box->x : 0), y - (box ? box->y : 0),
                                bridge->page_scroll_y, resume);
    }
    LayoutNodeBox layout_box;
    if (untransformed && box != NULL && box != &inline_box) {
        layout_box_untransformed(layout, box, &layout_box);
        box = &layout_box;
        x = box->x;
        y = box->y + viewport_dy;
    }
    /* Every value is computed before anything is stored: defining entries
       on a caller-supplied array (a Proxy passes JS_IsArray) can run
       script. */
    int values[GEOMETRY_OBSERVER_FIELD_COUNT];
#define SET_GEOMETRY(name, value) (values[GEOMETRY_##name] = (value))
    SET_GEOMETRY(x, x);
    SET_GEOMETRY(y, y);
    SET_GEOMETRY(retained,
                 box != NULL || (undisplayed && !fragments_requested));
    /* 2: under a display:none ancestor, so no size is derived from what it
       contains either. */
    SET_GEOMETRY(
        authoritative,
        undisplayed ? 2 : unknown || (fragments_requested && box == NULL
                    && layout_inline_fragments_complete(layout))
        || (box != NULL
            && (box->cssom_geometry_authoritative || fixed_geometry)));
    if (box != NULL
        && (box->cssom_geometry_authoritative || fixed_geometry)
        && bridge != NULL && bridge->result != NULL) {
        bridge->result->geometry_retained_fast_paths++;
    }
    int fallback_width = unknown ? 0
                         : bridge == NULL || layout == NULL
                         ? (viewport_root && bridge != NULL
                            ? bridge->viewport_width : 300) : 0;
    int fallback_height = unknown ? 0
                          : bridge == NULL || layout == NULL
                          ? (viewport_root && bridge != NULL
                             ? bridge->viewport_height : 65) : 0;
    ElementScrollIntent *intent = box == NULL
        ? js_rt_bridge_scroll_intent_wanted(bridge, node) : NULL;
    bool clipped_root = mode == -2 && box != NULL
        && (box->clips_x || box->clips_y);
    if (clipped_root) {
        SET_GEOMETRY(x, x + box->clip_inset_left);
        SET_GEOMETRY(y, y + box->clip_inset_top);
    }
    SET_GEOMETRY(width, box == NULL ? fallback_width
                         : (clipped_root ? box->client_width : box->width));
    SET_GEOMETRY(height, box == NULL ? fallback_height
                          : (clipped_root ? box->client_height : box->height));
    /* CSSOM View defines the root element's client box as the layout
       viewport.  A retained layout box for <html> is an implementation
       detail and may legitimately have no content box of its own. */
    SET_GEOMETRY(clientWidth, document_root && bridge != NULL
                                ? bridge->viewport_width
                                : (box == NULL ? fallback_width
                                               : box->client_width));
    SET_GEOMETRY(clientHeight, document_root && bridge != NULL
                                 ? bridge->viewport_height
                                 : (box == NULL ? fallback_height
                                                : box->client_height));
    /* The root element's scrolling area is the document's: at least the
       viewport, and as large as the laid-out page. Its own retained box
       has no content extent (pages read documentElement.scrollHeight to
       find the page length; it was 0). */
    int scroll_width = box == NULL ? fallback_width : box->content_width;
    int scroll_height = box == NULL ? fallback_height : box->content_height;
    if (document_root && bridge != NULL) {
        int page_width = extent == NULL ? 0
            : (extent->scroll_width > extent->width
               ? extent->scroll_width : extent->width);
        int page_height = extent == NULL ? 0 : extent->height;
        scroll_width = page_width > bridge->viewport_width
            ? page_width : bridge->viewport_width;
        scroll_height = page_height > bridge->viewport_height
            ? page_height : bridge->viewport_height;
    }
    SET_GEOMETRY(scrollWidth, scroll_width);
    SET_GEOMETRY(scrollHeight, scroll_height);
    SET_GEOMETRY(scrollLeft, box == NULL
                               ? (intent == NULL ? 0 : intent->scroll_x)
                               : box->scroll_x);
    SET_GEOMETRY(scrollTop, box == NULL
                              ? (intent == NULL ? 0 : intent->scroll_y)
                              : box->scroll_y);
    if (observe) {
        SET_GEOMETRY(clipLeft, in_root ? placement.clip_left : 0);
        SET_GEOMETRY(clipTop, in_root ? placement.clip_top + viewport_dy : 0);
        SET_GEOMETRY(clipRight, in_root ? placement.clip_right : 0);
        SET_GEOMETRY(clipBottom, in_root ? placement.clip_bottom + viewport_dy : 0);
        /* A browser page owes its first observation after layout, not a
           synthetic invisible entry before any geometry has published.
           The runtime can also run without a layout owner (unit/worker
           contexts); those still get their initial notification. */
        SET_GEOMETRY(inRoot, layout == NULL && !unknown && bridge != NULL
                     && bridge->expect_navigation_layout ? -1
                     : in_root && !undisplayed);
    }
#undef SET_GEOMETRY
    /* getBoundingClientRect passes its own array to refill, indexed in
       geometry_field_names order, sparing an object and twelve named properties per
       call; every other caller takes the object. */
    bool refill = false;
    if (!fragments_requested && argc > 1) {
        if (!js_rt_is_array(context, argv[1], &refill)) return JS_EXCEPTION;
    }
    /* Fragment publication walks retained layout storage. Use a fresh
       native array, not a script-supplied proxy that can replace layout. */
    JSValue result = fragments_requested ? JS_NewArray(context)
        : refill ? JS_DupValue(context, argv[1]) : JS_NewObject(context);
    if (JS_IsException(result)) return result;
    if (!refill && bridge != NULL && bridge->result != NULL)
        bridge->result->geometry_result_objects++;
    int count = observe && refill ? GEOMETRY_OBSERVER_FIELD_COUNT
                                  : GEOMETRY_FIELD_COUNT;
    for (int i = 0; i < count; i++) {
        JSValue value = JS_NewInt32(context, values[i]);
        if ((refill || fragments_requested
             ? js_rt_define_index(context, result, (uint32_t) i, value)
             : js_rt_define_field(context, result, geometry_field_names[i],
                                  value)) < 0) {
            JS_FreeValue(context, result);
            return JS_EXCEPTION;
        }
    }
    if (fragments_requested && fragment != NULL) {
        int dx = x - inline_box.x, dy = y - inline_box.y;
        uint32_t at = GEOMETRY_FIELD_COUNT;
        for (const LayoutInlineFragment *part = fragment; part != NULL;
             part = layout_inline_fragment_next(layout, part)) {
            if (js_rt_define_index(context, result, at++,
                                   JS_NewInt32(context, part->x + dx)) < 0
                || js_rt_define_index(context, result, at++,
                                      JS_NewInt32(context, part->y + dy)) < 0
                || js_rt_define_index(context, result, at++,
                                      JS_NewInt32(context, part->width)) < 0
                || js_rt_define_index(context, result, at++,
                                      JS_NewInt32(context, part->height)) < 0) {
                JS_FreeValue(context, result);
                return JS_EXCEPTION;
            }
        }
    }
    return result;
}

JS_RT_GUARDED_NATIVE(static, js_set_element_scroll)(JSContext *context,
                                     JSValueConst this_value,
                                     int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    lxb_dom_node_t *node = bridge == NULL || argc < 3 ? NULL
                           : js_rt_bridge_node_arg(context, bridge, argv[0]);
    if (JS_HasException(context)) return JS_EXCEPTION;
    int32_t x = 0, y = 0;
    if (node == NULL)
        return JS_ThrowTypeError(context, "invalid element scroll");
    if (JS_ToInt32(context, &x, argv[1]) < 0
        || JS_ToInt32(context, &y, argv[2]) < 0)
        return JS_EXCEPTION;
    js_rt_bridge_scroll_element(bridge, node, x, y,
                                argc > 3 && JS_ToBool(context, argv[3]) > 0);
    return JS_TRUE;
}

static bool frame_realm_prepare(JSContext *caller, ScriptRuntime *host,
                                size_t slot)
{
    if (host->frame_realms[slot].intrinsic_state == 2) return true;
    JSContext *realm = host->frame_realms[slot].context;
    if (realm == NULL || host->frame_realms[slot].intrinsic_state != 0) {
        JS_ThrowTypeError(caller, "frame realm unavailable");
        return false;
    }
    host->frame_realms[slot].intrinsic_state = 1;
    /* Same order as JS_NewContext, on the original raw global object. These
       native initializers do not execute author code. A partial failure is
       terminal: retrying would replace prototypes under retained values. */
    if (JS_AddIntrinsicDate(realm) || JS_AddIntrinsicStringNormalize(realm)
        || JS_AddIntrinsicRegExp(realm) || JS_AddIntrinsicJSON(realm)
        || JS_AddIntrinsicProxy(realm) || JS_AddIntrinsicMapSet(realm)
        || JS_AddIntrinsicTypedArrays(realm) || JS_AddIntrinsicPromise(realm)
        || JS_AddIntrinsicWeakRef(realm)) {
        host->frame_realms[slot].intrinsic_state = 3;
        JS_RetireContext(realm);
        JS_Throw(caller, JS_GetException(realm));
        return false;
    }
    /* The new ArrayBuffer and string intrinsics exist now and no author
       code has run in this realm since they were created. */
    if (!js_wasm_guard_buffer_transfer(realm)
        || !js_collation_install(realm)) {
        host->frame_realms[slot].intrinsic_state = 3;
        JS_RetireContext(realm);
        JS_Throw(caller, JS_GetException(realm));
        return false;
    }
    host->frame_realms[slot].intrinsic_state = 2;
    if (host->interface_snapshot) JS_SnapshotInterfaces(realm);
    return true;
}

/* What a frame realm's global inherits from: every name the embedding
   page's global has, read through that global with its own receiver. It is
   an ordinary exotic object, not a Proxy, so a name neither global has is
   unresolvable: `missing` throws a ReferenceError, `typeof missing` is
   "undefined" and `"missing" in window` is false. An assignment still
   creates the frame's own binding. */
static JSClassID frame_fallback_class_id;

static int frame_fallback_get_own_property(JSContext *context,
                                           JSPropertyDescriptor *descriptor,
                                           JSValueConst object, JSAtom atom)
{
    (void) object;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || bridge->host == NULL
        || bridge->host->context == NULL) return 0;
    JSValue page = JS_GetGlobalObject(bridge->host->context);
    int present = JS_HasProperty(context, page, atom);
    if (present > 0 && descriptor != NULL) {
        JSValue value = JS_GetProperty(context, page, atom);
        if (JS_IsException(value)) present = -1;
        else {
            descriptor->flags = JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE;
            descriptor->value = value;
            descriptor->getter = JS_UNDEFINED;
            descriptor->setter = JS_UNDEFINED;
        }
    }
    JS_FreeValue(context, page);
    return present;
}

static JSClassExoticMethods frame_fallback_exotic = {
    .get_own_property = frame_fallback_get_own_property,
};

static JSClassDef frame_fallback_class = {
    .class_name = "Object",
    .exotic = &frame_fallback_exotic,
};

static bool frame_realm_inherit_page_global(JSContext *realm, JSValueConst global)
{
    JSRuntime *runtime = JS_GetRuntime(realm);
    if (frame_fallback_class_id == 0) JS_NewClassID(&frame_fallback_class_id);
    if (!JS_IsRegisteredClass(runtime, frame_fallback_class_id)
        && JS_NewClass(runtime, frame_fallback_class_id,
                       &frame_fallback_class) < 0) return false;
    JSValue fallback = JS_NewObjectProtoClass(realm, JS_NULL,
                                              frame_fallback_class_id);
    if (JS_IsException(fallback)) return false;
    int set = JS_SetPrototype(realm, global, fallback);
    JS_FreeValue(realm, fallback);
    return set >= 0;
}

/* A frame window owns the interface objects and members a top-level window
   does. Its realm defines only the ECMAScript intrinsics and the frame's
   own window bindings; every other browser name is the page's, reached
   through frame_realm_inherit_page_global. The WindowProxy reports those
   names as its own, taken from the page window as author code starts, so
   Object.getOwnPropertyNames(frame) lists them and their descriptors read
   the page's same objects (nothing is copied per frame). Names a page
   script later adds to its own window are not the frame's. */
bool js_rt_capture_frame_page_names(ScriptRuntime *host, JSValueConst global)
{
    JSPropertyEnum *names = NULL;
    uint32_t count = 0;
    if (JS_GetOwnPropertyNames(host->context, &names, &count, global,
                               JS_GPN_STRING_MASK) < 0) return false;
    static const char private_prefix[] = "__tilefinch";
    uint32_t kept = 0;
    for (uint32_t i = 0; i < count; i++) {
        const char *name = JS_AtomToCString(host->context, names[i].atom);
        bool private_name = name == NULL
            || strncmp(name, private_prefix, sizeof(private_prefix) - 1u) == 0;
        if (name != NULL) JS_FreeCString(host->context, name);
        else {
            JSValue exception = JS_GetException(host->context);
            JS_FreeValue(host->context, exception);
        }
        if (private_name) JS_FreeAtom(host->context, names[i].atom);
        else names[kept++] = names[i];
    }
    host->frame_page_names = names;
    host->frame_page_name_count = kept;
    return true;
}

/* Whether atom is a page window name the frame global inherits: one of the
   captured names that the page window still owns and the realm does not. */
static int frame_scope_inherits(ScriptRuntime *host, JSContext *realm,
                                JSValueConst realm_global,
                                JSValueConst page_global, uint32_t index)
{
    JSAtom atom = host->frame_page_names[index].atom;
    int own = JS_GetOwnProperty(realm, NULL, realm_global, atom);
    if (own != 0) return own < 0 ? -1 : 0;
    return JS_GetOwnProperty(host->context, NULL, page_global, atom);
}

/* frameScope(scope, true, true): the WindowProxy's own keys, the realm
   global's followed by the inherited page names. frameScope(scope, true,
   key): whether key is an inherited page name. */
static JSValue frame_scope_keys(JSContext *context, ScriptRuntime *host,
                                size_t slot, JSValueConst query)
{
    JSAtom query_atom = JS_ATOM_NULL;
    if (!JS_IsBool(query)) {
        query_atom = JS_ValueToAtom(context, query);
        if (query_atom == JS_ATOM_NULL) return JS_EXCEPTION;
    }
    if (host->frame_realms[slot].context == NULL) {
        if (query_atom != JS_ATOM_NULL) JS_FreeAtom(context, query_atom);
        return JS_IsBool(query) ? JS_NewArray(context) : JS_FALSE;
    }
    JSContext *realm = JS_DupContext(host->frame_realms[slot].context);
    JSValue realm_global = JS_DupValue(realm, host->frame_realms[slot].global);
    JSValue page_global = JS_GetGlobalObject(host->context);
    JSValue result = JS_UNDEFINED;
    if (!JS_IsBool(query)) {
        int found = 0;
        for (uint32_t i = 0; found == 0 && i < host->frame_page_name_count;
             i++) {
            if (host->frame_page_names[i].atom != query_atom) continue;
            found = frame_scope_inherits(host, realm, realm_global,
                                         page_global, i);
            if (found == 0) break;
        }
        JS_FreeAtom(context, query_atom);
        JS_FreeValue(host->context, page_global);
        JS_FreeValue(realm, realm_global);
        JS_FreeContext(realm);
        return found < 0 ? JS_EXCEPTION : JS_NewBool(context, found > 0);
    }
    JSPropertyEnum *own = NULL;
    uint32_t own_count = 0;
    if (JS_GetOwnPropertyNames(realm, &own, &own_count, realm_global,
                               JS_GPN_STRING_MASK | JS_GPN_SYMBOL_MASK) < 0) {
        JSValue exception = JS_GetException(realm);
        JS_FreeValue(host->context, page_global);
        JS_FreeValue(realm, realm_global);
        JS_FreeContext(realm);
        return JS_Throw(context, exception);
    }
    result = JS_NewArray(context);
    uint32_t length = 0;
    for (uint32_t i = 0; !JS_IsException(result) && i < own_count; i++) {
        if (js_rt_define_index(context, result, length++,
                               JS_AtomToValue(context, own[i].atom)) < 0) {
            JS_FreeValue(context, result);
            result = JS_EXCEPTION;
        }
    }
    JS_FreePropertyEnum(realm, own, own_count);
    for (uint32_t i = 0; !JS_IsException(result)
                         && i < host->frame_page_name_count; i++) {
        int inherited = frame_scope_inherits(host, realm, realm_global,
                                             page_global, i);
        if (inherited < 0
            || (inherited > 0
                && js_rt_define_index(
                       context, result, length++,
                       JS_AtomToValue(context,
                                      host->frame_page_names[i].atom)) < 0)) {
            JS_FreeValue(context, result);
            result = JS_EXCEPTION;
        }
    }
    JS_FreeValue(host->context, page_global);
    JS_FreeValue(realm, realm_global);
    JS_FreeContext(realm);
    return result;
}

static JSValue js_frame_scope(JSContext *context, JSValueConst this_value,
                             int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || bridge->host == NULL)
        return JS_ThrowInternalError(context, "frame runtime unavailable");
    ScriptRuntime *host = bridge->host;
    for (size_t i = 0; i < SCRIPT_FRAME_REALM_LIMIT; i++) {
        if (argc != 0) {
            if (!JS_IsObject(argv[0]) || !host->frame_realms[i].context
                || JS_VALUE_GET_PTR(argv[0]) !=
                   JS_VALUE_GET_PTR(host->frame_realms[i].global)) continue;
            if (argc > 1 && JS_ToBool(context, argv[1])) {
                if (!frame_realm_prepare(context, host, i))
                    return JS_EXCEPTION;
                return argc > 2 ? frame_scope_keys(context, host, i, argv[2])
                                : JS_UNDEFINED;
            }
#if defined(TILEFINCH_QUICKJS_DYNAMIC_CODE_POLICY)
            JS_RetireContext(host->frame_realms[i].context);
#endif
            JS_FreeValue(host->frame_realms[i].context,
                         host->frame_realms[i].global);
            JS_FreeContext(host->frame_realms[i].context);
            host->frame_realms[i].context = NULL;
            host->frame_realms[i].global = JS_UNDEFINED;
            host->frame_realms[i].intrinsic_state = 0;
            host->frame_realms[i].frame_handle = 0;
            return JS_UNDEFINED;
        }
        if (host->frame_realms[i].context != NULL) continue;
        JSContext *realm =
            JS_NewContextRaw(host->runtime);
        if (realm == NULL) return JS_ThrowOutOfMemory(context);
        /* BaseObjects defines eval/globalThis and autoinit properties that
           cannot be installed over the Window bindings. Install this core
           before exposing the global; defer the remaining intrinsic groups. */
        if (JS_AddIntrinsicBaseObjects(realm) || JS_AddIntrinsicEval(realm)) {
            JSValue exception = JS_GetException(realm);
            JS_FreeContext(realm);
            return JS_Throw(context, exception);
        }
        JS_SetContextOpaque(realm, bridge);
#if defined(TILEFINCH_QUICKJS_DYNAMIC_CODE_POLICY)
        JS_SetDynamicCodeEnabled(realm, bridge->dynamic_code_allowed);
        JS_SetHostGetCodeForEval(
            realm, js_runtime_host_get_code_for_eval, NULL);
#endif
        JSValue global = JS_GetGlobalObject(realm);
        if (!frame_realm_inherit_page_global(realm, global)
            || !js_rt_legacy_define_frame_window_members(realm, global)) {
            JSValue exception = JS_GetException(realm);
            JS_FreeValue(realm, global);
            JS_FreeContext(realm);
            return JS_Throw(context, exception);
        }
        host->frame_realms[i].context = realm;
        host->frame_realms[i].global = JS_DupValue(realm, global);
        host->frame_realms[i].dynamic_code_allowed =
            bridge->dynamic_code_allowed;
        host->frame_realms[i].frame_handle = 0;
        return global;
    }
    if (argc > 1 && JS_ToBool(context, argv[1]))
        return JS_ThrowTypeError(context, "frame realm is retired");
    return argc != 0 ? JS_UNDEFINED
        : JS_ThrowRangeError(context, "frame realm quota exceeded");
}

/* __tilefinchBindFrameRealm(scope, proxy, handle): the frame's WindowProxy
   becomes the realm's top-level this (its own eval and Function see it), and
   the frame element stays addressable while the realm lives. The realm's
   own eval is the frame's window.eval for every caller: a parent's
   contentWindow.eval(source) is an indirect eval in the frame realm under
   the frame's dynamic-code policy, as in other browsers. */
static JSValue js_bind_frame_realm(JSContext *context,
                                   JSValueConst this_value,
                                   int argc, JSValueConst *argv)
{
    (void) this_value;
    if (argc < 2 || !JS_IsObject(argv[0]) || !JS_IsObject(argv[1]))
        return JS_ThrowTypeError(context,
                                 "frame realm binding requires scope and proxy");
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || bridge->host == NULL)
        return JS_ThrowInternalError(context, "frame runtime unavailable");
#ifdef JS_RT_TEST_INSTRUMENTS
    if (bridge->host->refused_frame_setups != 0) {
        bridge->host->refused_frame_setups--;
        return JS_ThrowInternalError(context, "frame setup refused");
    }
#endif
    int64_t frame_handle = 0;
    if (argc > 2 && JS_ToInt64(context, &frame_handle, argv[2]) < 0)
        return JS_EXCEPTION;
    for (size_t i = 0; i < SCRIPT_FRAME_REALM_LIMIT; i++) {
        if (bridge->host->frame_realms[i].context != NULL
            && JS_VALUE_GET_PTR(bridge->host->frame_realms[i].global)
                   == JS_VALUE_GET_PTR(argv[0])) {
#if defined(TILEFINCH_QUICKJS_DYNAMIC_CODE_POLICY)
            JS_SetGlobalThis(bridge->host->frame_realms[i].context, argv[1]);
#endif
            bridge->host->frame_realms[i].frame_handle = (long) frame_handle;
            js_rt_bridge_keep_node_handle(bridge, frame_handle);
            break;
        }
    }
    return JS_UNDEFINED;
}

#ifdef JS_RT_TEST_INSTRUMENTS
/* __tilefinchRefuseFrameSetups(count), host and validation realms only:
   the next count frame realm setups fail in js_bind_frame_realm, after the
   realm is published for its caller to retire. */
static JSValue js_refuse_frame_setups(JSContext *context,
                                      JSValueConst this_value,
                                      int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    uint32_t count = 0;
    if (bridge == NULL || bridge->host == NULL || argc < 1
        || JS_ToUint32(context, &count, argv[0]) < 0)
        return JS_ThrowTypeError(context, "frame setup refusal unavailable");
    bridge->host->refused_frame_setups = count;
    return JS_UNDEFINED;
}
#endif

static JSValue js_storage_get(JSContext *context, JSValueConst this_value,
                              int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge->session == NULL || bridge->opaque_origin || argc < 2) {
        return JS_NULL;
    }
    bool local = JS_ToBool(context, argv[0]) > 0;
    size_t key_length = 0;
    const char *key = JS_ToCStringLen(context, &key_length, argv[1]);
    if (key == NULL) return JS_EXCEPTION;
    const char *value = NULL;
    size_t length = 0;
    bool found = browser_session_storage_get_scoped(
        bridge->session, bridge->document_url, local, bridge->session_storage_scope,
        key, key_length,
        &value, &length);
    JS_FreeCString(context, key);
    return found ? JS_NewStringLen(context, value, length) : JS_NULL;
}

static JSValue js_storage_available(JSContext *context,
                                    JSValueConst this_value,
                                    int argc, JSValueConst *argv)
{
    (void) this_value;
    (void) argc;
    (void) argv;
    DomBridge *bridge = JS_GetContextOpaque(context);
    return JS_NewBool(context, bridge != NULL && bridge->session != NULL
                               && !bridge->opaque_origin
                               && browser_session_site_data_allowed(
                                      bridge->session));
}

static JSValue js_storage_estimate(JSContext *context,
                                   JSValueConst this_value,
                                   int argc, JSValueConst *argv)
{
    (void) this_value;
    (void) argc;
    (void) argv;
    DomBridge *bridge = JS_GetContextOpaque(context);
    BrowserSiteDataUsage usage = {0};
    if (bridge == NULL || bridge->session == NULL || bridge->opaque_origin
        || !browser_session_site_data_usage(
               bridge->session, bridge->document_url, &usage)) {
        return JS_NULL;
    }
    BrowserSiteStorageInfo site = {0};
    size_t used = usage.storage_bytes > SIZE_MAX - usage.opfs_bytes
        ? SIZE_MAX : usage.storage_bytes + usage.opfs_bytes;
    size_t quota = browser_session_site_storage_info_for(
                       bridge->session, bridge->document_url, &site)
        ? site.limit_bytes : BROWSER_SITE_STORAGE_INITIAL_BYTES;
    if (quota < used) quota = used;
    JSValue values = JS_NewArray(context);
    if (JS_IsException(values)) return values;
    if (js_rt_define_index(
            context, values, 0,
            JS_NewInt64(context, (int64_t) used)) < 0
        || js_rt_define_index(
               context, values, 1,
               JS_NewInt64(context, (int64_t) quota)) < 0) {
        JS_FreeValue(context, values);
        return JS_EXCEPTION;
    }
    return values;
}

static JSValue js_heap_memory_snapshot(JSContext *context,
                                       JSValueConst this_value,
                                       int argc, JSValueConst *argv)
{
    (void) this_value;
    (void) argc;
    (void) argv;
    DomBridge *bridge = JS_GetContextOpaque(context);
    ScriptRuntime *runtime = bridge == NULL ? NULL : bridge->host;
    if (runtime == NULL || runtime->quickjs_pool == NULL) return JS_NULL;
    size_t limit = runtime->base_memory_limit;
    if (runtime->boot_window_active) {
        limit = runtime->boot_window_bytes > SIZE_MAX - limit
            ? SIZE_MAX : limit + runtime->boot_window_bytes;
    }
    size_t used = budget_quickjs_pool_js_malloc_current(
        runtime->quickjs_pool);
    size_t total = budget_quickjs_pool_reserved_current(
        runtime->quickjs_pool);
    if (total < used) total = used;
    if (limit < total) limit = total;
    JSValue values = JS_NewArray(context);
    if (JS_IsException(values)) return values;
    if (js_rt_define_index(
            context, values, 0,
            JS_NewInt64(context, (int64_t) limit)) < 0
        || js_rt_define_index(
               context, values, 1,
               JS_NewInt64(context, (int64_t) total)) < 0
        || js_rt_define_index(
               context, values, 2,
               JS_NewInt64(context, (int64_t) used)) < 0) {
        JS_FreeValue(context, values);
        return JS_EXCEPTION;
    }
    return values;
}

/* Whether a Blob of argv[0] bytes fits the heap the realm can obtain,
   collecting once before saying no. The bootstrap refuses one that does
   not with a RangeError before allocating, so the page gets an error it
   can catch instead of an allocation refusal, which the memory stop rule
   would judge. Blobs have no cap of their own. */
JSValue js_rt_blob_fits(JSContext *context, JSValueConst this_value,
                            int argc, JSValueConst *argv)
{
    (void) this_value;
    double size = 0.0;
    if (argc < 1) return JS_ThrowTypeError(context, "size required");
    if (JS_ToFloat64(context, &size, argv[0]) < 0)
        return JS_EXCEPTION;
    DomBridge *bridge = JS_GetContextOpaque(context);
    ScriptRuntime *runtime = bridge == NULL ? NULL : bridge->host;
    if (runtime == NULL || !(size > 0.0)) return JS_TRUE;
    if (size <= (double) script_runtime_heap_obtainable(runtime))
        return JS_TRUE;
    (void) script_runtime_collect_and_trim(runtime);
    return JS_NewBool(
        context, size <= (double) script_runtime_heap_obtainable(runtime));
}

/* For strings, the UTF-16 length is a lower bound on the UTF-8 byte
   count, including surrogate pairs. Never read an object's length. */
int js_rt_string_exceeds_bytes(JSContext *context, JSValueConst string,
                                   uint32_t maximum)
{
    JSValue length = JS_GetPropertyStr(context, string, "length");
    uint32_t units;
    if (JS_IsException(length)) return -1;
    int result = JS_ToUint32(context, &units, length);
    JS_FreeValue(context, length);
    return result < 0 ? -1 : units > maximum;
}

static JSValue js_storage_set(JSContext *context, JSValueConst this_value,
                              int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (argc < 3) return JS_FALSE;
    if (bridge->session == NULL) return JS_TRUE;
    if (bridge->opaque_origin) return JS_FALSE;
    bool local = JS_ToBool(context, argv[0]) > 0;
    /* Storage.setItem already coerced both arguments, in order. Don't
       allocate up to three bytes per unit for a value no tier can take.
       The native store still checks the exact encoded lengths below. */
    if (JS_IsString(argv[1]) && JS_IsString(argv[2])) {
        int over = js_rt_string_exceeds_bytes(context, argv[1], BROWSER_STORAGE_KEY_LIMIT - 1u);
        if (!over) over = js_rt_string_exceeds_bytes(
            context, argv[2], BROWSER_SITE_STORAGE_STICK_VALUE_BYTES);
        if (over) return over < 0 ? JS_EXCEPTION : JS_FALSE;
    }
    size_t key_length = 0;
    const char *key = JS_ToCStringLen(context, &key_length, argv[1]);
    if (key == NULL) return JS_EXCEPTION;
    size_t value_length = 0;
    const char *value = JS_ToCStringLen(context, &value_length, argv[2]);
    if (value == NULL) {
        JS_FreeCString(context, key);
        return JS_EXCEPTION;
    }
    bool stored = browser_session_storage_set_scoped(
        bridge->session, bridge->document_url, local, bridge->session_storage_scope,
        key, key_length, value, value_length);
    JS_FreeCString(context, value);
    JS_FreeCString(context, key);
    return JS_NewBool(context, stored);
}

static JSValue js_storage_length(JSContext *context,
                                 JSValueConst this_value,
                                 int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge->session == NULL || bridge->opaque_origin || argc < 1) {
        return JS_NewInt32(context, 0);
    }
    size_t length = browser_session_storage_length_scoped(
        bridge->session, bridge->document_url,
        JS_ToBool(context, argv[0]) > 0, bridge->session_storage_scope);
    return JS_NewInt64(context, (int64_t) length);
}

static JSValue js_storage_key(JSContext *context, JSValueConst this_value,
                              int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge->session == NULL || bridge->opaque_origin || argc < 2) {
        return JS_NULL;
    }
    int64_t index = -1;
    if (JS_ToInt64(context, &index, argv[1]) < 0) return JS_EXCEPTION;
    const char *key = NULL;
    size_t key_length = 0;
    bool found = index >= 0 && (uint64_t) index <= SIZE_MAX
        && browser_session_storage_key_scoped(
        bridge->session, bridge->document_url,
        JS_ToBool(context, argv[0]) > 0, bridge->session_storage_scope,
        (size_t) index, &key, &key_length);
    return found ? JS_NewStringLen(context, key, key_length) : JS_NULL;
}

static JSValue js_storage_remove(JSContext *context,
                                 JSValueConst this_value,
                                 int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge->session == NULL || bridge->opaque_origin || argc < 2) {
        return JS_TRUE;
    }
    bool local = JS_ToBool(context, argv[0]) > 0;
    size_t key_length = 0;
    const char *key = JS_ToCStringLen(context, &key_length, argv[1]);
    if (key == NULL) return JS_EXCEPTION;
    /* False when the Memory Stick refused to record it: the item stays. */
    bool removed = browser_session_storage_remove_scoped(
        bridge->session, bridge->document_url, local, bridge->session_storage_scope,
        key, key_length);
    JS_FreeCString(context, key);
    return JS_NewBool(context, removed);
}

static JSValue js_storage_clear(JSContext *context, JSValueConst this_value,
                                int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge->session == NULL || bridge->opaque_origin || argc < 1)
        return JS_TRUE;
    /* False when some item could not be removed; those stay. */
    return JS_NewBool(context, browser_session_storage_clear_scoped(
        bridge->session, bridge->document_url,
        JS_ToBool(context, argv[0]) > 0, bridge->session_storage_scope));
}

static JSValue js_cookie_get(JSContext *context, JSValueConst this_value,
                             int argc, JSValueConst *argv)
{
    (void) this_value; (void) argc; (void) argv;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || bridge->session == NULL || bridge->opaque_origin) {
        return JS_NewString(context, "");
    }
    TilefinchRequestContext request = {
        .target_url = bridge->document_url,
        .initiator_url = bridge->document_url,
        .top_level_url = bridge->top_level_url != NULL
            && bridge->top_level_url[0] != '\0'
            ? bridge->top_level_url : bridge->document_url,
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_SAME_ORIGIN,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_OTHER
    };
    char *cookies = NULL;
    (void) browser_session_cookie_get_copy(
        bridge->session, &request, &cookies);
    JSValue text = JS_NewString(context, cookies == NULL ? "" : cookies);
    budget_free(bridge->session->budget, cookies);
    return text;
}

static JSValue js_cookie_set(JSContext *context, JSValueConst this_value,
                             int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge->session == NULL || bridge->opaque_origin || argc < 1) {
        return JS_FALSE;
    }
    const char *cookie = JS_ToCString(context, argv[0]);
    if (cookie == NULL) return JS_EXCEPTION;
    if (tilefinch_trace_cookie()) {
        const char *equals = strchr(cookie, '=');
        size_t name_length = equals == NULL ? 0 : (size_t) (equals - cookie);
        const char *attributes = strchr(cookie, ';');
        fprintf(stderr, "page-cookie-set name=%.*s value-bytes=%zu expires=%d max-age=%d path=%d domain=%d\n",
                (int) name_length, cookie,
                equals == NULL ? 0 : (attributes == NULL
                  ? strlen(equals + 1) : (size_t) (attributes - equals - 1)),
                attributes != NULL && (strstr(attributes, "expires=") != NULL
                                       || strstr(attributes, "Expires=") != NULL),
                attributes != NULL && (strstr(attributes, "max-age=") != NULL
                                       || strstr(attributes, "Max-Age=") != NULL),
                attributes != NULL && (strstr(attributes, "path=") != NULL
                                       || strstr(attributes, "Path=") != NULL),
                attributes != NULL && (strstr(attributes, "domain=") != NULL
                                       || strstr(attributes, "Domain=") != NULL));
    }
    TilefinchRequestContext request = {
        .target_url = bridge->document_url,
        .initiator_url = bridge->document_url,
        .top_level_url = bridge->top_level_url,
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_SAME_ORIGIN,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_OTHER
    };
    bool stored = browser_session_cookie_set_context(
        bridge->session, &request, cookie);
    JS_FreeCString(context, cookie);
    return JS_NewBool(context, stored);
}

static JSValue js_console_log(JSContext *context, JSValueConst this_value,
                              int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
#ifdef JS_RT_TEST_INSTRUMENTS
    /* Host and validation realms only: a test page reads what the console
       received, the browser's own warnings included, by defining
       __tilefinchTestConsoleSink(level, ...values). Replacing console.warn
       shows a page only its own calls, as in browsers. */
    if (bridge != NULL && bridge->host != NULL && bridge->host->test_probes) {
        JSValue global = JS_GetGlobalObject(context);
        JSValue sink = JS_GetPropertyStr(context, global,
                                         "__tilefinchTestConsoleSink");
        JS_FreeValue(context, global);
        if (JS_IsFunction(context, sink)) {
            JSValue sunk = JS_Call(context, sink, JS_UNDEFINED, argc, argv);
            JS_FreeValue(context, sink);
            if (JS_IsException(sunk)) return sunk;
            JS_FreeValue(context, sunk);
        } else {
            JS_FreeValue(context, sink);
        }
    }
#endif
#ifdef TILEFINCH_LIBRARY_BRIDGE
    if (bridge == NULL) return JS_UNDEFINED;
    /* A packaged app's report callback is rate limited, not capped: errors
       keep reaching the host for the life of the document. */
    const TilefinchAppConfig *app = tf_active_app();
    if (app && app->report) {
        tf_app_console(context, argc, argv);
        if (!tilefinch_trace_console()) return JS_UNDEFINED;
    }
    if (bridge->console_messages >= 64) return JS_UNDEFINED;
#else
    if (bridge == NULL || bridge->console_messages >= 64) return JS_UNDEFINED;
#endif
    if (!tilefinch_trace_console()) return JS_UNDEFINED;
    bridge->console_messages++;
    const char *level = argc > 0 ? JS_ToCString(context, argv[0]) : NULL;
    fprintf(stderr, "page-console[%s]", level == NULL ? "log" : level);
    if (level != NULL) JS_FreeCString(context, level);
    else if (argc > 0 && JS_HasException(context))
        JS_FreeValue(context, JS_GetException(context));
    for (int i = 1; i < argc; i++) {
        const char *value = JS_ToCString(context, argv[i]);
        fprintf(stderr, " %s", value == NULL ? "<unprintable>" : value);
        if (value != NULL) JS_FreeCString(context, value);
        else if (JS_HasException(context))
            JS_FreeValue(context, JS_GetException(context));
        if (JS_IsObject(argv[i])) {
            JSValue stack = JS_GetPropertyStr(context, argv[i], "stack");
            if (JS_IsString(stack)) {
                const char *trace = JS_ToCString(context, stack);
                if (trace != NULL) {
                    if (trace[0] != '\0') fprintf(stderr, "\n%s", trace);
                    JS_FreeCString(context, trace);
                }
            }
            JS_FreeValue(context, stack);
        }
        /* What could not be printed is not the page's error. */
        if (JS_HasException(context))
            JS_FreeValue(context, JS_GetException(context));
    }
    fputc('\n', stderr);
    return JS_UNDEFINED;
}

/* __tilefinchParseURL(input, base) is new URL(input, base): null, or an
   array of the serialization, the offsets of WebUrlParts in order, and
   whether the scheme is special. __tilefinchParseURL(url, value, part) is
   the setter of the WebUrlPart. */
static JSValue js_parse_url(JSContext *context, JSValueConst this_value,
                            int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || argc < 1) return JS_NULL;
    size_t input_length = 0, other_length = 0;
    int32_t part = -1;
    if (argc > 2 && !JS_IsUndefined(argv[2])) {
        if (JS_ToInt32(context, &part, argv[2]) < 0) return JS_EXCEPTION;
        if (part < 0 || part >= WEB_URL_PART_COUNT)
            return JS_ThrowRangeError(context, "invalid URL part");
    }
    const char *input = JS_ToCStringLen(context, &input_length, argv[0]);
    if (input == NULL) return JS_EXCEPTION;
    const char *other = NULL;
    if (argc > 1 && !JS_IsUndefined(argv[1])) {
        other = JS_ToCStringLen(context, &other_length, argv[1]);
        if (other == NULL) {
            JS_FreeCString(context, input);
            return JS_EXCEPTION;
        }
    }
    WebUrlText base = {.budget = bridge->budget},
        url = {.budget = bridge->budget};
    WebUrlParts base_parts, parts;
    bool ok;
    if (part >= 0) {
        ok = other != NULL
            && web_url_parse(&base, input, input_length, NULL, NULL,
                             &base_parts)
            && web_url_replace(&url, base.data, &base_parts,
                               (WebUrlPart) part, other, other_length, &parts);
    } else {
        ok = (other == NULL
              || web_url_parse(&base, other, other_length, NULL, NULL,
                               &base_parts))
            && web_url_parse(&url, input, input_length, base.data,
                             &base_parts, &parts);
    }
    JS_FreeCString(context, input);
    if (other != NULL) JS_FreeCString(context, other);
    JSValue result = JS_NULL;
    if (ok) {
        const size_t offsets[] = {
            parts.protocol_end, parts.username_end, parts.host_start,
            parts.host_end, parts.path_start, parts.search_start,
            parts.hash_start, parts.special
        };
        result = JS_NewArray(context);
        bool made = !JS_IsException(result)
            && js_rt_define_index(
                   context, result, 0,
                   JS_NewStringLen(context, url.data, url.length)) >= 0;
        for (uint32_t i = 0;
             made && i < sizeof(offsets) / sizeof(offsets[0]); i++)
            made = js_rt_define_index(
                context, result, i + 1u,
                JS_NewInt64(context, (int64_t) offsets[i])) >= 0;
        if (!made) {
            JS_FreeValue(context, result);
            result = JS_EXCEPTION;
        }
    } else if (base.failed || url.failed) {
        result = JS_ThrowOutOfMemory(context);
    }
    web_url_text_free(&base);
    web_url_text_free(&url);
    return result;
}

const char *js_rt_bridge_calculated_base_url(DomBridge *bridge)
{
    if (bridge == NULL || bridge->document == NULL
        || bridge->document_url == NULL) return NULL;
    if (bridge->document_base_dirty) {
        if (!document_base_url(
                bridge->document, bridge->document_url,
                bridge->calculated_base_url,
                sizeof(bridge->calculated_base_url))) return NULL;
        bridge->document_base_dirty = false;
    }
    return bridge->calculated_base_url;
}

/* Parser-time scripts run before native history commits. Keep their edits
   on the candidate realm; a failed navigation cannot edit its incumbent. */
typedef struct ScriptHistoryPending {
    struct ScriptHistoryPending *next;
    ScriptHistoryAction action;
    uint32_t position;
    int scroll_y;
    char url[];
} ScriptHistoryPending;

void script_runtime_relocate_history_opaque(ScriptRuntime *runtime, void *opaque)
{
    if (runtime && runtime->bridge.history_opaque)
        runtime->bridge.history_opaque = opaque;
}

void script_runtime_bind_history(ScriptRuntime *runtime,
                                 ScriptHistoryCallback callback,
                                 ScriptHistoryLookup lookup, void *opaque)
{
    if (!runtime) return;
    DomBridge *bridge = &runtime->bridge;
    bridge->history_callback = callback;
    bridge->history_lookup = lookup;
    bridge->history_opaque = opaque;
    if (lookup && !callback) return; /* Read-only until publication. */
    while (bridge->pending_history) {
        ScriptHistoryPending *item = bridge->pending_history;
        bridge->pending_history = item->next;
        if (callback && !callback(opaque, item->action, item->position, item->url,
                                  &item->scroll_y))
            callback = NULL;
        budget_free(bridge->budget, item);
    }
}

static bool bridge_history_edit(DomBridge *bridge, ScriptHistoryAction action,
                                uint32_t position, const char *url)
{
    bridge->history_edited = true;
    if (bridge->history_callback) {
        int y = bridge->page_scroll_y;
        if (!bridge->history_callback(bridge->history_opaque, action, position, url, &y))
            return false;
        if (action == SCRIPT_HISTORY_MOVE) {
            bridge->page_scroll_y = bridge->scroll_y = y;
            bridge->scroll_requested = true;
        }
        return true;
    }
    /* Validate the restored cursor before the first staged edit changes
       document_url. A replace can change the URL but not the neighbours. */
    if (bridge->history_lookup && !bridge->pending_history) {
        ScriptHistoryTarget owner = {0};
        if (bridge->history_lookup(bridge->history_opaque, 0, &owner) != 1 ||
            !owner.url || strcmp(owner.url, bridge->document_url))
            bridge->history_lookup = NULL;
    }
    ScriptHistoryPending **slot = &bridge->pending_history, **last = NULL;
    unsigned count = 0;
    bool has_move = false;
    while (*slot) {
        if (++count > 64) return false;
        has_move |= (*slot)->action == SCRIPT_HISTORY_MOVE;
        last = slot;
        slot = &(*slot)->next;
    }
    /* A parser may push and replace many times before publication. Fold
       edits of the same pending position; a pure run of pushes retains
       the newest 64, just like the live window. Never discard an edit
       that a queued relative traversal may still depend on. */
    ScriptHistoryPending *replaced = NULL;
    if (action == SCRIPT_HISTORY_REPLACE && last
        && (*last)->action != SCRIPT_HISTORY_MOVE && (*last)->position == position) {
        replaced = *last;
        action = replaced->action;
        slot = last;
    } else if (count == 64 && (action != SCRIPT_HISTORY_PUSH || has_move)) {
        return false;
    }
    size_t n = strlen(url) + 1;
    ScriptHistoryPending *item = budget_malloc_category(
        bridge->budget, BUDGET_CATEGORY_NAVIGATION, sizeof(*item) + n);
    if (!item) return false;
    item->next = NULL;
    item->action = action;
    item->position = position;
    item->scroll_y = replaced ? replaced->scroll_y : bridge->page_scroll_y;
    memcpy(item->url, url, n);
    if (replaced) budget_free(bridge->budget, replaced);
    else if (count == 64) {
        ScriptHistoryPending *oldest = bridge->pending_history;
        bridge->pending_history = oldest->next;
        budget_free(bridge->budget, oldest);
    }
    *slot = item;
    return true;
}

static bool bridge_update_document_url(DomBridge *bridge, const char *url,
                                       int action, uint32_t position)
{
    if (bridge == NULL || bridge->document_url == NULL || url == NULL) {
        return false;
    }
    char normalized[TILEFINCH_URL_SERIALIZED_LIMIT];
    if (!tilefinch_url_normalize(url, normalized, sizeof(normalized))
        || !tilefinch_url_same_origin(bridge->document_url, normalized)) {
        return false;
    }
    /* Observe the first connected <base href> against the old fallback URL
       before changing location. An unchanged authoritative element keeps its
       frozen URL; a document with no base will recalculate from the new URL
       after the dirty bit below is set. */
    if (js_rt_bridge_calculated_base_url(bridge) == NULL) return false;
    if (action >= 0 && !bridge_history_edit(bridge, (ScriptHistoryAction)action,
                                            position, normalized)) return false;
    /* pushState/replaceState to another URL: the page may now show another
       video, so declarations the old URL's markup made are forgotten. */
    if (strcmp(bridge->document_url, normalized) != 0)
        media_declared_video_cache_destroy(bridge->document);
    memcpy(bridge->document_url, normalized, strlen(normalized) + 1);
    bridge->document_base_dirty = true;
    bridge->document_url_revision++;
    if (bridge->document_url_revision == 0u)
        bridge->document_url_revision = 1u;
    return true;
}

bool js_rt_bridge_set_document_url(DomBridge *bridge, const char *url)
{
    return bridge_update_document_url(bridge, url, -1, 0);
}

static JSValue js_current_document_url(JSContext *context,
                                       JSValueConst this_value,
                                       int argc, JSValueConst *argv)
{
    (void) this_value; (void) argc; (void) argv;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || bridge->document_url == NULL) {
        return JS_ThrowInternalError(context,
                                     "document URL is unavailable");
    }
    return JS_NewString(context, bridge->document_url);
}

static JSValue js_secure_context(JSContext *context,
                                 JSValueConst this_value,
                                 int argc, JSValueConst *argv)
{
    (void) this_value; (void) argc; (void) argv;
    DomBridge *bridge = JS_GetContextOpaque(context);
    /* Bind the answer to the native document identity.  Page script can
       replace or poison Location accessors, but it cannot promote an
       untrustworthy transport into a secure context. */
    return JS_NewBool(context, js_rt_bridge_is_secure_context(bridge));
}

/* Lower-case an ASCII DNS name into output; false for anything a host
   parser would reject or rewrite (non-ASCII, ports, paths, credentials,
   spaces) or an over-long name. *numeric reports an all-digit IPv4 form. */
static bool document_domain_ascii_host(const char *text, size_t length,
                                       char output[254], bool *numeric)
{
    if (length == 0 || length > 253) return false;
    *numeric = true;
    for (size_t at = 0; at < length; at++) {
        unsigned char byte = (unsigned char) text[at];
        if (byte >= 'A' && byte <= 'Z') byte = (unsigned char) (byte + 32);
        if (!((byte >= 'a' && byte <= 'z') || (byte >= '0' && byte <= '9')
              || byte == '-' || byte == '.')) return false;
        if (byte != '.' && (byte < '0' || byte > '9')) *numeric = false;
        output[at] = (char) byte;
    }
    output[length] = '\0';
    return true;
}

/* HTML's document.domain setter checks: (value, current host) is valid when
   the value equals the host, or is a dot-boundary suffix of a DNS host and
   not a public suffix. IP hosts (including IPv6, which never passes the
   ASCII check) and opaque origins are refused. The setter itself is a no-op
   (origin-keyed agent clusters), so this only decides whether it throws. */
static JSValue js_document_domain_valid(JSContext *context,
                                        JSValueConst this_value,
                                        int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (argc < 2 || bridge == NULL || bridge->opaque_origin) return JS_FALSE;
    size_t value_length = 0, host_length = 0;
    const char *value = JS_ToCStringLen(context, &value_length, argv[0]);
    if (value == NULL) return JS_EXCEPTION;
    const char *host_text = JS_ToCStringLen(context, &host_length, argv[1]);
    if (host_text == NULL) {
        JS_FreeCString(context, value);
        return JS_EXCEPTION;
    }
    char wanted[254], host[254];
    bool wanted_numeric = true, host_numeric = true;
    bool same = value_length == host_length
        && memcmp(value, host_text, value_length) == 0;
    bool valid = !same && document_domain_ascii_host(value, value_length, wanted,
                                            &wanted_numeric)
        && document_domain_ascii_host(host_text, host_length, host,
                                      &host_numeric);
    JS_FreeCString(context, value);
    JS_FreeCString(context, host_text);
    if (same) return JS_TRUE;
    bool public_suffix = true;
    valid = valid && !wanted_numeric && !host_numeric
        && value_length < host_length
        && host[host_length - value_length - 1] == '.'
        && strcmp(host + host_length - value_length, wanted) == 0
        && tilefinch_public_suffix_classify(wanted, &public_suffix)
        && !public_suffix;
    return JS_NewBool(context, valid);
}

static JSValue js_quirks_mode(JSContext *context, JSValueConst this_value,
                              int argc, JSValueConst *argv)
{
    (void) this_value; (void) argc; (void) argv;
    DomBridge *bridge = JS_GetContextOpaque(context);
    return JS_NewBool(context, bridge != NULL && bridge->document != NULL
        && bridge->document->html != NULL
        && lxb_dom_interface_document(bridge->document->html)->compat_mode
               == LXB_DOM_DOCUMENT_CMODE_QUIRKS);
}

static JSValue js_document_url_revision(JSContext *context,
                                        JSValueConst this_value,
                                        int argc, JSValueConst *argv)
{
    (void) this_value; (void) argc; (void) argv;
    DomBridge *bridge = JS_GetContextOpaque(context);
    return bridge == NULL
        ? JS_ThrowInternalError(context, "document URL is unavailable")
        : JS_NewUint32(context, bridge->document_url_revision);
}

static JSValue js_document_base_uri(JSContext *context,
                                    JSValueConst this_value,
                                    int argc, JSValueConst *argv)
{
    (void) this_value; (void) argc; (void) argv;
    DomBridge *bridge = JS_GetContextOpaque(context);
    const char *base = js_rt_bridge_calculated_base_url(bridge);
    return base == NULL ? JS_ThrowInternalError(
                              context, "could not calculate document base URL")
                        : JS_NewString(context, base);
}

static JSValue js_history_target(JSContext *ctx, JSValueConst self,
                                 int argc, JSValueConst *argv)
{
    (void) self;
    DomBridge *bridge = JS_GetContextOpaque(ctx);
    if (!bridge) return JS_UNDEFINED;
    int pushes = 0;
    if (!bridge->history_callback || !bridge->history_lookup) {
        /* During parsing only the Navigation API's metadata lookup may
           consult a restored cursor. Mutations still stage locally. */
        if (!argc) {
            if (!bridge->history_length) return JS_UNDEFINED;
            for (const ScriptHistoryPending *item = bridge->pending_history;
                 item; item = item->next)
                pushes += item->action == SCRIPT_HISTORY_PUSH;
            unsigned length = pushes && bridge->history_lookup
                ? bridge->history_lookup(bridge->history_opaque, 0, NULL)
                : bridge->history_length;
            length += pushes;
            return JS_NewUint32(ctx, length > 64u ? 64u : length);
        }
        if (argc < 2 || !JS_IsBool(argv[1]) || JS_ToBool(ctx, argv[1])
            || !bridge->history_lookup) return JS_UNDEFINED;
        ScriptHistoryTarget owner = {0};
        if (!bridge->document_url ||
            bridge->history_lookup(bridge->history_opaque, 0, &owner) != 1)
            return JS_NULL;
        const char *url = owner.url;
        for (const ScriptHistoryPending *edit = bridge->pending_history;
             edit; edit = edit->next) {
            if (edit->action == SCRIPT_HISTORY_MOVE) return JS_UNDEFINED;
            pushes += edit->action == SCRIPT_HISTORY_PUSH;
            if (edit->position != owner.position + (uint32_t) pushes)
                return JS_NULL;
            url = edit->url;
        }
        if (!url || strcmp(url, bridge->document_url)) return JS_NULL;
    }
    if (!argc) return JS_NewUint32(ctx,
        bridge->history_lookup(bridge->history_opaque, 0, NULL));
    int32_t delta;
    if (!JS_IsNumber(argv[0]) || JS_ToInt32(ctx, &delta, argv[0]) < 0
        || delta < -63 || delta > 63) return JS_NULL;
    /* JS owns the staged snapshots. Only look behind them, relative to
       the still-unmoved native cursor, never into its old forward list. */
    delta += pushes;
    if (pushes && delta > 0) return JS_NULL;
    ScriptHistoryTarget target = {0};
    if (bridge->history_lookup(bridge->history_opaque, delta, &target)
            == SCRIPT_HISTORY_OTHER_DOCUMENT) return JS_TRUE;
    if (!target.url) return JS_NULL;
    if (argc > 1 && JS_ToBool(ctx, argv[1]))
        return target.state ? JS_NewString(ctx, target.state) : JS_NULL;
    if (!delta) return JS_NewUint32(ctx, target.position);
    JSValue pair = JS_NewArray(ctx);
    if (JS_IsException(pair)) return pair;
    JSValue url = JS_NewString(ctx, target.url);
    if (JS_IsException(url) || js_rt_define_index(ctx, pair, 0, url) < 0
        || js_rt_define_index(ctx, pair, 1, JS_NewUint32(ctx, target.position)) < 0) {
        JS_FreeValue(ctx, pair);
        return JS_EXCEPTION;
    }
    return pair;
}

static JSValue js_set_document_url(JSContext *context,
                                   JSValueConst this_value,
                                   int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || argc < 1) return JS_FALSE;
    if (JS_IsBool(argv[0])) {
        /* history.scrollRestoration, for a reload. */
        bridge->scroll_restoration_manual = JS_ToBool(context, argv[0]) > 0;
        return JS_TRUE;
    }
    const char *url = JS_ToCString(context, argv[0]);
    if (url == NULL) return JS_EXCEPTION;
    uint32_t action = 0, position = 0;
    int previous_y = bridge->page_scroll_y;
    bool updated = (argc == 3 || argc == 4) && JS_IsNumber(argv[1]) && JS_IsNumber(argv[2])
        && JS_ToUint32(context, &action, argv[1]) == 0 && action <= SCRIPT_HISTORY_MOVE
        && JS_ToUint32(context, &position, argv[2]) == 0
        && bridge_update_document_url(bridge, url, (int)action, position);
    JS_FreeCString(context, url);
    if (!updated) return JS_FALSE;
    if (action == SCRIPT_HISTORY_MOVE && argc == 4 && JS_IsBool(argv[3])
        && JS_ToBool(context, argv[3]))
        bridge->page_scroll_y = bridge->scroll_y = previous_y;
    return action == SCRIPT_HISTORY_MOVE ? JS_NewInt32(context, bridge->page_scroll_y) : JS_TRUE;
}


static JSValue js_replay_math_random(JSContext *context,
                                     JSValueConst this_value,
                                     int argc, JSValueConst *argv)
{
    (void) this_value; (void) argc; (void) argv;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || !bridge->deterministic_entropy)
        return JS_ThrowInternalError(context, "deterministic entropy disabled");
    uint64_t random = js_rt_replay_random_next(&bridge->entropy_state);
    /* IEEE-754 binary64 can represent every 53-bit integer exactly. The
       contract discards the low 11 bits, then scales the upper 53 by 2^-53,
       producing a stable value in [0, 1) without host-endian dependence. */
    return JS_NewFloat64(context, (double) (random >> 11) *
                         (1.0 / 9007199254740992.0));
}

/* A refused task checkpoint is host control flow, not an author-catchable
   API error. Set the flag after throwing: Bellard's throw clears it first. */
JSValue js_rt_throw_task_interruption(JSContext *context, const char *message)
{
    JSValue exception = JS_ThrowInternalError(context, "%s", message);
    JS_SetUncatchableException(context, true);
    return exception;
}

/* Short callbacks can finish before VM polls. The bootstrap checks the
   single task-entry boundary so native work still observes cancellation. */
static JSValue js_callback_checkpoint(JSContext *context,
                                      JSValueConst this_value,
                                      int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || bridge->host == NULL)
        return JS_ThrowInternalError(context, "callback runtime unavailable");
    if (js_rt_runtime_callback_checkpoint(bridge->host))
        return JS_UNDEFINED;
    char task[97] = {0};
    if (argc > 0 && JS_IsString(argv[0])) {
        size_t length = 0;
        const char *value = JS_ToCStringLen(context, &length, argv[0]);
        if (value != NULL) {
            if (length >= sizeof(task)) length = sizeof(task) - 1u;
            memcpy(task, value, length);
            task[length] = '\0';
            JS_FreeCString(context, value);
        } else {
            JSValue secondary = JS_GetException(context);
            JS_FreeValue(context, secondary);
        }
    }
    char message[160];
    snprintf(message, sizeof(message),
             "callback interrupted at task boundary%s%s",
             task[0] == '\0' ? "" : ": ", task);
    return js_rt_throw_task_interruption(context, message);
}

static JSValue js_microtask_job(JSContext *context, int argc,
                                JSValueConst *argv)
{
    (void) argc;
    return JS_Call(context, argv[0], JS_UNDEFINED, 0, NULL);
}

static JSValue js_enqueue_microtask(JSContext *context,
                                   JSValueConst this_value, int argc,
                                   JSValueConst *argv)
{
    (void) this_value;
    if (argc != 1 || !JS_IsFunction(context, argv[0]))
        return JS_ThrowTypeError(context, "callback required");
    /* Use the ordinary Budget-owned job queue, without creating an author
       Promise or consulting its constructor/@@species. The bootstrap wrapper
       reports callback exceptions as uncaught errors, not rejections. */
    if (JS_EnqueueJob(context, js_microtask_job, 1, argv) < 0)
        return JS_EXCEPTION;
    return JS_UNDEFINED;
}

JSValue js_rt_queue_checkpoint_continuation(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || bridge->host == NULL)
        return JS_ThrowInternalError(context, "script runtime is unavailable");
    if (argc != 1 || !JS_IsFunction(context, argv[0]))
        return JS_ThrowTypeError(context, "callback required");
    ScriptRuntime *runtime = bridge->host;
    if (runtime->checkpoint_continuation_count
            >= SCRIPT_CHECKPOINT_CONTINUATION_LIMIT) {
        return JS_ThrowRangeError(
            context, "checkpoint continuation limit reached");
    }
    size_t tail = ((size_t) runtime->checkpoint_continuation_head
                   + runtime->checkpoint_continuation_count)
                % SCRIPT_CHECKPOINT_CONTINUATION_LIMIT;
    runtime->checkpoint_continuations[tail] =
        JS_DupValue(context, argv[0]);
    runtime->checkpoint_continuation_count++;
    return JS_UNDEFINED;
}

/* Event-handler attributes are script, but they are not eval().  Compile the
   exact attribute body through this host-only path so CSP's unsafe-eval gate
   can remain closed while script-src's unsafe-inline decision is still
   honoured.  The bootstrap calls this lazily on first dispatch and retains a
   bounded number of compiled handlers.

   HTML runs the body with the element, its form owner (form-associated
   elements only) and the document on the scope chain ahead of the global
   object, so `onload="media='all'"` assigns the link's media.  Arguments 1..3
   are those scope objects, outermost first (document, form, element); each
   non-object is skipped.  With scopes present the body is compiled inside one
   sloppy enclosing function,

       (function(){with(this[0])with(this[1])return function(event){BODY}})

   which is called once with the array of scope objects as `this`.  `this` is
   a keyword, never an identifier lookup, so no helper name is visible to (or
   shadowable by) the handler body or the scope objects, and the handler's
   own `this` stays the dispatch receiver.  `with` lives only in the
   enclosing function, so a body that opts into strict mode stays valid. */
/* A compile's exception is the heap's refusal: QuickJS's out-of-memory
   InternalError (its own message property, which no page code sets), or
   null when even that could not be allocated. A compile runs none of the
   handler's code, so neither comes from the page. */
static bool inline_handler_compile_refused(JSContext *context,
                                           JSValueConst error)
{
    if (JS_IsNull(error)) return true;
    if (!JS_IsError(context, error)) return false;
    JSPropertyDescriptor descriptor;
    JSAtom atom = JS_NewAtom(context, "message");
    bool refused = false;
    if (atom != JS_ATOM_NULL
        && JS_GetOwnProperty(context, &descriptor, error, atom) > 0) {
        size_t length = 0;
        const char *message = JS_IsString(descriptor.value)
            ? JS_ToCStringLen(context, &length, descriptor.value) : NULL;
        refused = message != NULL && length == 13u
            && memcmp(message, "out of memory", 13u) == 0;
        if (message != NULL) JS_FreeCString(context, message);
        JS_FreeValue(context, descriptor.value);
        JS_FreeValue(context, descriptor.getter);
        JS_FreeValue(context, descriptor.setter);
    }
    if (atom != JS_ATOM_NULL) JS_FreeAtom(context, atom);
    return refused;
}

static JSValue js_compile_inline_event_handler(JSContext *context,
                                               JSValueConst this_value,
                                               int argc,
                                               JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || bridge->host == NULL || bridge->document == NULL
        || argc < 1) {
        return JS_ThrowInternalError(context,
                                     "inline handler runtime unavailable");
    }
    if (!tilefinch_csp_allows_script_attribute(
            &bridge->document->content_security_policy)) {
#ifndef TILEFINCH_NO_TRACE
        /* Site-census ledger: an inline event handler the page's CSP
           refused (the policy query at realm creation is not a refusal). */
        if (tilefinch_trace_census())
            puts("census-csp-refusal what=event-handler-attribute url=\"\"");
#endif
        return JS_NULL;
    }

    enum { INLINE_HANDLER_SCOPE_LIMIT = 3 };
    JSValueConst scopes[INLINE_HANDLER_SCOPE_LIMIT];
    size_t scope_count = 0;
    for (int i = 1; i < argc && i <= INLINE_HANDLER_SCOPE_LIMIT; i++)
        if (JS_IsObject(argv[i])) scopes[scope_count++] = argv[i];

    size_t source_length = 0;
    const char *source = JS_ToCStringLen(context, &source_length, argv[0]);
    if (source == NULL) return JS_EXCEPTION;
    enum { INLINE_HANDLER_SOURCE_LIMIT = 64 * 1024 };
    if (source_length > INLINE_HANDLER_SOURCE_LIMIT) {
        JS_FreeCString(context, source);
        return JS_ThrowRangeError(context,
                                  "inline event handler exceeds bounded size");
    }

    static const char scope_prefix[] = "function(){";
    static const char scope_with[] = "with(this[0])";
    static const char scope_return[] = "return ";
    static const char prefix[] = "function(event){\n";
    static const char suffix[] = "\n}";
    size_t scope_text = scope_count == 0 ? 0u
        : sizeof(scope_prefix) - 1u + scope_count * (sizeof(scope_with) - 1u)
            + sizeof(scope_return) - 1u + 1u;
    size_t length = 1u + scope_text + sizeof(prefix) - 1u + source_length
        + sizeof(suffix) - 1u + 1u;
    char *program = budget_malloc(bridge->host->budget, length + 1u);
    if (program == NULL) {
        JS_FreeCString(context, source);
        return JS_ThrowOutOfMemory(context);
    }
    size_t used = 0;
    program[used++] = '(';
    if (scope_count > 0) {
        memcpy(program + used, scope_prefix, sizeof(scope_prefix) - 1u);
        used += sizeof(scope_prefix) - 1u;
        for (size_t i = 0; i < scope_count; i++) {
            memcpy(program + used, scope_with, sizeof(scope_with) - 1u);
            program[used + 10u] = (char) ('0' + i);
            used += sizeof(scope_with) - 1u;
        }
        memcpy(program + used, scope_return, sizeof(scope_return) - 1u);
        used += sizeof(scope_return) - 1u;
    }
    memcpy(program + used, prefix, sizeof(prefix) - 1u);
    used += sizeof(prefix) - 1u;
    memcpy(program + used, source, source_length);
    used += source_length;
    memcpy(program + used, suffix, sizeof(suffix) - 1u);
    used += sizeof(suffix) - 1u;
    if (scope_count > 0) program[used++] = '}';
    program[used++] = ')';
    program[used] = '\0';
    JS_FreeCString(context, source);
#ifdef TILEFINCH_TEST_FAULTS
    TilefinchTestFaults *faults = tilefinch_test_faults();
    unsigned refuse = faults->inline_handler_refuse_allocation;
    faults->inline_handler_refuse_allocation = 0;
    if (refuse != 0) JS_TestRefuseAllocation(refuse);
#endif
    JSValue function = JS_Eval(context, program, length,
                               "<inline-event-handler>",
                               JS_EVAL_TYPE_GLOBAL);
#ifdef TILEFINCH_TEST_FAULTS
    if (refuse != 0) JS_TestRefuseAllocation(0);
#endif
    budget_free(bridge->host->budget, program);
    if (JS_IsException(function)) {
        /* The heap refused the compile: the browser's refusal, not an
           error in the page's handler, so it is not reported to the
           page. The handler stays uncompiled and is compiled again at its
           next dispatch. */
        JSValue error = JS_GetException(context);
        if (inline_handler_compile_refused(context, error)) {
            JS_FreeValue(context, error);
            return JS_NULL;
        }
        return JS_Throw(context, error);
    }
    if (scope_count == 0) return function;
    JSValue chain = JS_NewArray(context);
    for (size_t i = 0; i < scope_count && !JS_IsException(chain); i++)
        if (js_rt_define_index(context, chain, (uint32_t) i,
                                 JS_DupValue(context, scopes[i])) < 0) {
            JS_FreeValue(context, chain);
            chain = JS_EXCEPTION;
        }
    JSValue handler = JS_IsException(chain) ? JS_EXCEPTION
        : JS_Call(context, function, chain, 0, NULL);
    JS_FreeValue(context, chain);
    JS_FreeValue(context, function);
    return handler;
}

#ifdef TILEFINCH_SCRIPT_SPLIT
/* The bridge natives the script split times (script_split.h): a plain C
   wrapper per native, so calls keep the engine's direct native path (the
   profiler's trampoline, when on, wraps the wrapper). */
#define SCRIPT_SPLIT_NATIVE(function, kind)                                  \
    static JSValue split_##function(JSContext *context,                      \
                                    JSValueConst this_value, int argc,       \
                                    JSValueConst *argv)                      \
    {                                                                        \
        unsigned token = script_split_enter(kind);                           \
        JSValue value = function(context, this_value, argc, argv);           \
        script_split_leave(token);                                           \
        return value;                                                        \
    }
SCRIPT_SPLIT_NATIVE(js_computed_style_get, SCRIPT_SPLIT_STYLE)
SCRIPT_SPLIT_NATIVE(js_computed_style_read, SCRIPT_SPLIT_STYLE)
SCRIPT_SPLIT_NATIVE(js_computed_style_values, SCRIPT_SPLIT_STYLE)
SCRIPT_SPLIT_NATIVE(js_transition_snapshot, SCRIPT_SPLIT_STYLE)
SCRIPT_SPLIT_NATIVE(js_dom_query, SCRIPT_SPLIT_QUERY)
SCRIPT_SPLIT_NATIVE(js_dom_query_all, SCRIPT_SPLIT_QUERY)
SCRIPT_SPLIT_NATIVE(js_dom_closest, SCRIPT_SPLIT_QUERY)
SCRIPT_SPLIT_NATIVE(js_dom_matches, SCRIPT_SPLIT_QUERY)
SCRIPT_SPLIT_NATIVE(js_dom_query_selector_method, SCRIPT_SPLIT_QUERY)
SCRIPT_SPLIT_NATIVE(js_dom_query_selector_all_method, SCRIPT_SPLIT_QUERY)
SCRIPT_SPLIT_NATIVE(js_dom_set_attribute, SCRIPT_SPLIT_MUTATE)
SCRIPT_SPLIT_NATIVE(js_dom_remove_attribute, SCRIPT_SPLIT_MUTATE)
SCRIPT_SPLIT_NATIVE(js_dom_insert_before, SCRIPT_SPLIT_MUTATE)
SCRIPT_SPLIT_NATIVE(js_dom_append, SCRIPT_SPLIT_MUTATE)
SCRIPT_SPLIT_NATIVE(js_dom_remove, SCRIPT_SPLIT_MUTATE)
SCRIPT_SPLIT_NATIVE(js_style_set, SCRIPT_SPLIT_MUTATE)
SCRIPT_SPLIT_NATIVE(js_dom_set_inner_html, SCRIPT_SPLIT_MUTATE)
#undef SCRIPT_SPLIT_NATIVE
static JSCFunction *script_split_native(JSCFunction *function)
{
    static const struct {
        JSCFunction *function;
        JSCFunction *wrapper;
    } natives[] = {
        { js_computed_style_get, split_js_computed_style_get },
        { js_computed_style_read, split_js_computed_style_read },
        { js_computed_style_values, split_js_computed_style_values },
        { js_transition_snapshot, split_js_transition_snapshot },
        { js_dom_query, split_js_dom_query },
        { js_dom_query_all, split_js_dom_query_all },
        { js_dom_closest, split_js_dom_closest },
        { js_dom_matches, split_js_dom_matches },
        { js_dom_query_selector_method, split_js_dom_query_selector_method },
        { js_dom_query_selector_all_method,
          split_js_dom_query_selector_all_method },
        { js_dom_set_attribute, split_js_dom_set_attribute },
        { js_dom_remove_attribute, split_js_dom_remove_attribute },
        { js_dom_insert_before, split_js_dom_insert_before },
        { js_dom_append, split_js_dom_append },
        { js_dom_remove, split_js_dom_remove },
        { js_style_set, split_js_style_set },
        { js_dom_set_inner_html, split_js_dom_set_inner_html },
    };
    for (size_t i = 0; i < sizeof(natives) / sizeof(natives[0]); i++)
        if (natives[i].function == function) return natives[i].wrapper;
    return function;
}
#endif

bool js_rt_install_native(JSContext *context, JSValue target,
                          const JsRtNative *native)
{
    JSCFunction *function = native->function;
#ifdef TILEFINCH_SCRIPT_SPLIT
    function = script_split_native(function);
#endif
    JSValue value = (native->flags & JS_RT_NATIVE_UNPROFILED)
        ? JS_NewCFunction(context, function, native->name, native->arguments)
        : js_rt_script_profile_native_value(
              context, function, native->name, native->arguments);
    if (JS_IsException(value)) return false;
    /* The host's natives do the browser's work whoever calls them: a
       global they set or an interface they read is the browser's, not what
       the calling page made of it (the interface snapshot). */
    JS_MarkBrowserNative(context, value);
    int flags = 0;
    if (native->flags & JS_RT_NATIVE_TEST_OVERRIDABLE) {
        DomBridge *bridge = JS_GetContextOpaque(context);
        if (bridge != NULL && bridge->allow_test_network_primitive_overrides)
            flags = JS_PROP_CONFIGURABLE | JS_PROP_WRITABLE;
    }
    if (flags == 0 && (native->flags & JS_RT_NATIVE_TRANSIENT))
        flags = JS_PROP_CONFIGURABLE;
    /* Only TRUE counts: lazy modules install their bridges after author
       code ran, and a page-owned non-configurable name answers FALSE. The
       module would then capture the page's value as its bridge. */
    if (JS_DefinePropertyValueStr(
            context, target, native->name, value, flags) <= 0)
        return false;
    /* A test's replacement of an overridable native must reach the
       bootstrap, which the interface snapshot would otherwise keep from
       it. (A no-op when the target is not the global object.) */
    if (flags & JS_PROP_WRITABLE) JS_LeaveGlobalToPage(context, native->name);
    return true;
}

bool js_rt_install_natives(JSContext *context, JSValue target,
                           const JsRtNative *natives, size_t count)
{
    for (size_t i = 0; i < count; i++) {
#if TILEFINCH_LAB_ENVIRONMENT
        if ((natives[i].flags & JS_RT_NATIVE_COMPRESSION_STREAMS)
            && tilefinch_lab_getenv("TILEFINCH_DISABLE_COMPRESSION_STREAMS")
                   != NULL)
            continue;
#endif
        if (!js_rt_install_native(context, target, &natives[i])) return false;
    }
    return true;
}

static bool js_rt_install_named_function(JSContext *context, JSValue global,
                                   const char *property_name,
                                   const char *function_name,
                                   JSCFunction *function, int arguments)
{
#ifdef TILEFINCH_SCRIPT_SPLIT
    function = script_split_native(function);
#endif
    JSValue value = JS_NewCFunction(context, function, function_name,
                                    arguments);
    return !JS_IsException(value)
           && JS_SetPropertyStr(context, global, property_name, value) >= 0;
}

#if defined(__PSP__) && defined(TILEFINCH_PSP_VALIDATION_LOG)
#include "../validation_phase_internal.h"

static JSValue js_validation_render_history(JSContext *context,
    JSValueConst this_value, int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (!bridge || argc != 1 || !JS_IsBool(argv[0])) return JS_FALSE;
    return JS_NewBool(context, script_runtime_webgl_validation_history(
        bridge->host, JS_ToBool(context, argv[0]) != 0));
}

static ValidationPhaseClock js_validation_phase_clock(void)
{
    ValidationPhaseClock clock = {0};
    SceKernelThreadRunStatus status = {.size = sizeof(status)};
    clock.wall_begin_us = (uint64_t) sceKernelGetSystemTimeWide();
    int result = sceKernelReferThreadRunStatus(sceKernelGetThreadId(), &status);
    clock.wall_end_us = (uint64_t) sceKernelGetSystemTimeWide();
    clock.valid = result >= 0;
    if (clock.valid)
        clock.cpu_us = ((uint64_t) status.runClocks.hi << 32) | status.runClocks.low;
    return clock;
}

void js_rt_validation_cpu_enter(ScriptRuntime *runtime, unsigned phase)
{
    if (runtime != NULL && runtime->validation_cpu.enabled)
        validation_cpu_enter(&runtime->validation_cpu, phase, js_validation_phase_clock());
}

void js_rt_validation_cpu_leave(ScriptRuntime *runtime, unsigned phase)
{
    if (runtime != NULL && runtime->validation_cpu.enabled)
        validation_cpu_leave(&runtime->validation_cpu, phase, js_validation_phase_clock());
}

/* Numeric validation protocol: configure, begin-frame, enter, leave,
   end-frame. It is deliberately not a shipping browser API. Only configure
   allocates; per-frame counts arrive in one fixed typed-array copy. */
static JSValue js_validation_phase(JSContext *context,
    JSValueConst this_value, int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    ScriptRuntime *runtime = bridge == NULL ? NULL : bridge->host;
    uint32_t op, id;
    if (runtime == NULL || argc < 2 || !JS_IsNumber(argv[0])
        || !JS_IsNumber(argv[1])) return JS_FALSE;
    if (JS_ToUint32(context, &op, argv[0]) < 0
        || JS_ToUint32(context, &id, argv[1]) < 0) return JS_EXCEPTION;
    if (op == 0u) {
        if (id < 1u || id > 3u
            || (runtime->validation_phases && runtime->validation_phases->active))
            return JS_FALSE;
        if (!runtime->validation_phases)
            runtime->validation_phases = budget_calloc_category(runtime->budget,
                BUDGET_CATEGORY_JAVASCRIPT, 1u, sizeof(ValidationPhaseCapture));
        if (!runtime->validation_phases) return JS_FALSE;
        memset(runtime->validation_phases, 0, sizeof(*runtime->validation_phases));
        runtime->validation_phases->mode = id;
        return JS_TRUE;
    }
    ValidationPhaseCapture *capture = runtime->validation_phases;
    if (!capture) return JS_FALSE;
    ValidationPhaseClock clock = {0};
    if (capture->mode != 2u && (op == 1u || op == 4u
            || (capture->mode == 3u && (op == 2u || op == 3u))))
        clock = js_validation_phase_clock();
    bool okay = false;
    if (op == 1u) okay = validation_phase_begin(capture, id, clock);
    else if (op == 2u) okay = validation_phase_enter(capture, id, clock);
    else if (op == 3u) okay = validation_phase_leave(capture, id, clock);
    else if (op == 4u && argc == 4 && JS_IsNumber(argv[2])) {
        uint32_t checksum_b;
        if (JS_ToUint32(context, &checksum_b, argv[2]) < 0) return JS_EXCEPTION;
        size_t offset = 0, length = 0, element = 0;
        JSValue buffer = JS_GetTypedArrayBuffer(context, argv[3], &offset, &length, &element);
        if (JS_IsException(buffer)) return buffer;
        size_t capacity = 0;
        uint8_t *bytes = JS_GetArrayBuffer(context, &capacity, buffer);
        if (bytes == NULL && JS_HasException(context)) {
            JS_FreeValue(context, buffer);
            return JS_EXCEPTION;
        }
        if (bytes && element == sizeof(uint32_t) && offset % sizeof(uint32_t) == 0u
            && offset <= capacity && length <= capacity - offset
            && length % sizeof(uint32_t) == 0u
            && length / sizeof(uint32_t) <= VALIDATION_PHASE_COUNTER_LIMIT)
            okay = validation_phase_end(capture, clock, id, checksum_b,
                (const uint32_t *) (bytes + offset), length / sizeof(uint32_t));
        else validation_phase_fail(capture);
        JS_FreeValue(context, buffer);
    } else validation_phase_fail(capture);
    return JS_NewBool(context, okay);
}

#endif

#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
/* Whole-buffer validation hashes avoid thousands of JS/native Math.imul
   crossings in the intrusive parity proof. Views and writes remain bounded;
   no strings, temporary objects, source coercion or allocation occur here. */
static JSValue js_validation_hash_bytes(JSContext *context,
    JSValueConst this_value, int argc, JSValueConst *argv)
{
    (void) this_value;
    uint32_t count;
    if (argc != 3 || !JS_IsNumber(argv[1])) return JS_FALSE;
    if (JS_ToUint32(context, &count, argv[1]) < 0) return JS_EXCEPTION;
    if (count > 512u * 1024u) return JS_FALSE;
    size_t in_offset = 0, in_length = 0, in_element = 0;
    size_t out_offset = 0, out_length = 0, out_element = 0;
    JSValue input = JS_GetTypedArrayBuffer(context, argv[0],
        &in_offset, &in_length, &in_element);
    if (JS_IsException(input)) return input;
    JSValue output = JS_GetTypedArrayBuffer(context, argv[2],
        &out_offset, &out_length, &out_element);
    if (JS_IsException(output)) {JS_FreeValue(context, input); return output;}
    size_t in_capacity = 0, out_capacity = 0;
    uint8_t *in = JS_GetArrayBuffer(context, &in_capacity, input);
    if (in == NULL && JS_HasException(context)) {
        JS_FreeValue(context, output);
        JS_FreeValue(context, input);
        return JS_EXCEPTION;
    }
    uint8_t *out = JS_GetArrayBuffer(context, &out_capacity, output);
    if (out == NULL && JS_HasException(context)) {
        JS_FreeValue(context, output);
        JS_FreeValue(context, input);
        return JS_EXCEPTION;
    }
    bool okay = in && out && in_offset <= in_capacity
        && in_length <= in_capacity - in_offset && count <= in_length
        && out_offset <= out_capacity && out_length <= out_capacity - out_offset
        && out_element == sizeof(uint32_t) && out_length >= 2u * sizeof(uint32_t);
    if (okay) {
        uint32_t hashes[2] = {UINT32_C(2166136261), UINT32_C(0x9e3779b9)};
        for (uint32_t at = 0; at < count; at++) {
            hashes[0] = (hashes[0] ^ in[in_offset + at]) * UINT32_C(16777619);
            hashes[1] = (hashes[1] ^ in[in_offset + at]) * UINT32_C(2246822519);
        }
        memcpy(out + out_offset, hashes, sizeof(hashes));
    }
    JS_FreeValue(context, output); JS_FreeValue(context, input);
    return JS_NewBool(context, okay);
}
#endif

#if defined(__PSP__) && defined(TILEFINCH_PSP_VALIDATION_LOG)
/* Two samples around a bounded validation kernel separate CPU work from
   mixer/supervisor preemption. Never polled inside ordinary gameplay. */
static JSValue js_validation_thread_cpu_us(JSContext *context,
    JSValueConst this_value, int argc, JSValueConst *argv)
{
    (void) this_value; (void) argc; (void) argv;
    SceKernelThreadRunStatus status = {.size = sizeof(status)};
    if (sceKernelReferThreadRunStatus(sceKernelGetThreadId(), &status) < 0)
        return JS_ThrowInternalError(context, "CPU clock unavailable");
    uint64_t us = ((uint64_t) status.runClocks.hi << 32) | status.runClocks.low;
    return JS_NewFloat64(context, (double) us);
}
#endif

/* hardening.js captures this and deletes it. With no argument it is the
   claim of the lazy module loading now: that module's LazyBootstrapFeature
   the first time in its load, -1 after (and when none loads), so only the
   module's own first statement gets its hook publisher. With a feature, it
   is whether that feature is still loading. */
static JSValue js_runtime_lazy_loading(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    ScriptRuntime *host = bridge == NULL ? NULL : bridge->host;
    if (argc == 0 || JS_IsUndefined(argv[0])) {
        if (host == NULL || host->lazy_loading_feature == 0
            || host->lazy_hook_claimed) return JS_NewInt32(context, -1);
        host->lazy_hook_claimed = true;
        return JS_NewInt32(context, host->lazy_loading_feature - 1);
    }
    int32_t feature = -1;
    if (JS_ToInt32(context, &feature, argv[0]) != 0) return JS_EXCEPTION;
    return JS_NewBool(context, host != NULL && feature >= 0
        && feature < LAZY_BOOTSTRAP_COUNT
        && host->lazy_bootstrap_state[feature] == 1);
}

/* The ensure natives: each loads its feature's module and answers true,
   or throws. A function argument (the caller's step that builds the
   module's objects, such as its factory call) runs after the module, in
   the same marking window (js_runtime_platform_window_open), so interfaces
   it creates are marked as the module's own; its result is returned. */
static JSValue runtime_ensure_lazy_bootstrap(
    JSContext *context, LazyBootstrapFeature feature, int argc,
    JSValueConst *argv, const char *failure)
{
    DomBridge *bridge = JS_GetContextOpaque(context);
    ScriptRuntime *runtime = bridge == NULL ? NULL : bridge->host;
    if (runtime == NULL) return JS_ThrowInternalError(context, "%s", failure);
    bool has_callback = argc > 0 && JS_IsFunction(context, argv[0]);
    /* A warm query does not define any interfaces. Reopening the marking
       window would snapshot and rescan them on every such call (including
       Canvas dimension accesses). Keep the window for first use and for
       callbacks that can install additional browser objects. */
    if (!has_callback && runtime->lazy_bootstrap_state[feature] == 2)
        return JS_TRUE;
    bool window = js_runtime_platform_window_open(runtime);
    bool loaded = js_runtime_load_lazy_bootstrap(runtime, feature);
    JSValue result = JS_TRUE;
    if (loaded && has_callback)
        result = JS_Call(context, argv[0], JS_UNDEFINED, 0, NULL);
    js_runtime_platform_window_close(runtime, window, loaded);
    if (!loaded) return JS_ThrowInternalError(context, "%s", failure);
    return result;
}

#define RUNTIME_ENSURE_NATIVE(name, feature, failure)                      \
    static JSValue js_runtime_ensure_##name##_bootstrap(                   \
        JSContext *context, JSValueConst this_value, int argc,             \
        JSValueConst *argv)                                                \
    {                                                                      \
        (void) this_value;                                                 \
        return runtime_ensure_lazy_bootstrap(context, feature, argc, argv, \
                                             failure);                     \
    }
RUNTIME_ENSURE_NATIVE(shadow, LAZY_BOOTSTRAP_SHADOW,
                      "Shadow DOM ownership could not be initialized")
RUNTIME_ENSURE_NATIVE(documents, LAZY_BOOTSTRAP_DOCUMENTS,
                      "Secondary documents could not be initialized")
RUNTIME_ENSURE_NATIVE(forms, LAZY_BOOTSTRAP_FORMS,
                      "Form collections could not be initialized")
RUNTIME_ENSURE_NATIVE(navigation, LAZY_BOOTSTRAP_NAVIGATION,
                      "Navigation could not be initialized")
RUNTIME_ENSURE_NATIVE(traversal, LAZY_BOOTSTRAP_TRAVERSAL,
                      "DOM traversal could not be initialized")
RUNTIME_ENSURE_NATIVE(rule, LAZY_BOOTSTRAP_CSSOM_RULES,
                      "CSSOM rules could not be initialized")
RUNTIME_ENSURE_NATIVE(frame_clone, LAZY_BOOTSTRAP_FRAME_CLONE,
                      "Window messaging could not be initialized")
RUNTIME_ENSURE_NATIVE(frame_content, LAZY_BOOTSTRAP_FRAME_CONTENT,
                      "Frame content could not be initialized")
RUNTIME_ENSURE_NATIVE(style_values, LAZY_BOOTSTRAP_STYLE_VALUES,
                      "Style values could not be initialized")
RUNTIME_ENSURE_NATIVE(geometry, LAZY_BOOTSTRAP_GEOMETRY,
                      "Layout-less geometry could not be initialized")
RUNTIME_ENSURE_NATIVE(validation, LAZY_BOOTSTRAP_VALIDATION,
                      "Constraint validation could not be initialized")
RUNTIME_ENSURE_NATIVE(detached_documents, LAZY_BOOTSTRAP_DETACHED_DOCUMENTS,
                      "Detached documents could not be initialized")
RUNTIME_ENSURE_NATIVE(dom_attributes, LAZY_BOOTSTRAP_DOM_ATTRIBUTES,
                      "DOM attribute namespaces could not be initialized")
RUNTIME_ENSURE_NATIVE(subtle_crypto, LAZY_BOOTSTRAP_SUBTLE_CRYPTO,
                      "SubtleCrypto could not be initialized")
#ifndef TILEFINCH_LIBRARY
RUNTIME_ENSURE_NATIVE(multiplayer, LAZY_BOOTSTRAP_MULTIPLAYER,
                      "Multiplayer could not be initialized")
#endif
RUNTIME_ENSURE_NATIVE(gpu, LAZY_BOOTSTRAP_GPU,
                      "WebGPU could not be initialized")
RUNTIME_ENSURE_NATIVE(event_source, LAZY_BOOTSTRAP_EVENT_SOURCE,
                      "EventSource could not be initialized")
RUNTIME_ENSURE_NATIVE(file_reader, LAZY_BOOTSTRAP_FILE_READER,
                      "FileReader could not be initialized")
RUNTIME_ENSURE_NATIVE(websocket, LAZY_BOOTSTRAP_WEBSOCKET,
                      "WebSocket could not be initialized")
RUNTIME_ENSURE_NATIVE(range, LAZY_BOOTSTRAP_RANGE,
                      "Range could not be initialized")
RUNTIME_ENSURE_NATIVE(canvas, LAZY_BOOTSTRAP_CANVAS,
                      "Canvas support could not be initialized")
RUNTIME_ENSURE_NATIVE(motion, LAZY_BOOTSTRAP_MOTION,
                      "Motion support could not be initialized")
#ifndef TILEFINCH_DISABLE_WEBGL
RUNTIME_ENSURE_NATIVE(webgl, LAZY_BOOTSTRAP_WEBGL,
                      "WebGL support could not be initialized")
#endif
#undef RUNTIME_ENSURE_NATIVE

/* The realm's native entry points, in install order. Install order is the
   global's own-property order, so rows are appended where the native
   belongs in that order, not grouped by owner. Flags carry each native's
   descriptor policy (js_runtime_internal.h); a native without flags is
   frozen (neither writable nor configurable), which is also why the
   bootstrap's protected-hook list leaves natives out. The ensure natives
   of the features whose eager consumer loads them are TRANSIENT, and
   hardening.js deletes them before page script; Canvas, Motion and WebGL
   stay, as eager code calls them by name. */
static const JsRtNative runtime_entry_natives[] = {
    { "__tilefinchEnsureShadowBootstrap",
      js_runtime_ensure_shadow_bootstrap, 0,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEnsureCanvasBootstrap",
      js_runtime_ensure_canvas_bootstrap, 0, JS_RT_NATIVE_UNPROFILED },
    { "__tilefinchEnsureMotionBootstrap",
      js_runtime_ensure_motion_bootstrap, 0, JS_RT_NATIVE_UNPROFILED },
#ifndef TILEFINCH_DISABLE_WEBGL
    { "__tilefinchEnsureWebGLBootstrap",
      js_runtime_ensure_webgl_bootstrap, 0, JS_RT_NATIVE_UNPROFILED },
#endif
    { "__tilefinchEnsureDocumentsBootstrap",
      js_runtime_ensure_documents_bootstrap, 0,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEnsureFormsBootstrap",
      js_runtime_ensure_forms_bootstrap, 0,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEnsureNavigationBootstrap",
      js_runtime_ensure_navigation_bootstrap, 0, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEnsureTraversalBootstrap",
      js_runtime_ensure_traversal_bootstrap, 0,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEnsureRuleBootstrap",
      js_runtime_ensure_rule_bootstrap, 0,
      JS_RT_NATIVE_UNPROFILED | JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEnsureFrameCloneBootstrap",
      js_runtime_ensure_frame_clone_bootstrap, 0,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEnsureFrameContentBootstrap",
      js_runtime_ensure_frame_content_bootstrap, 0,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEnsureStyleValuesBootstrap",
      js_runtime_ensure_style_values_bootstrap, 0,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEnsureGeometryBootstrap",
      js_runtime_ensure_geometry_bootstrap, 0,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEnsureValidationBootstrap",
      js_runtime_ensure_validation_bootstrap, 0,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEnsureDetachedDocumentsBootstrap",
      js_runtime_ensure_detached_documents_bootstrap, 0,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEnsureDOMAttributesBootstrap",
      js_runtime_ensure_dom_attributes_bootstrap, 0,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEnsureSubtleCryptoBootstrap",
      js_runtime_ensure_subtle_crypto_bootstrap, 0,
      JS_RT_NATIVE_TRANSIENT },
#ifndef TILEFINCH_LIBRARY
    { "__tilefinchEnsureMultiplayerBootstrap",
      js_runtime_ensure_multiplayer_bootstrap, 0,
      JS_RT_NATIVE_TRANSIENT },
#endif
    { "__tilefinchEnsureGPUBootstrap",
      js_runtime_ensure_gpu_bootstrap, 0,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEnsureEventSourceBootstrap",
      js_runtime_ensure_event_source_bootstrap, 0,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEnsureFileReaderBootstrap",
      js_runtime_ensure_file_reader_bootstrap, 0,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEnsureWebSocketBootstrap",
      js_runtime_ensure_websocket_bootstrap, 0,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEnsureRangeBootstrap",
      js_runtime_ensure_range_bootstrap, 0,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchLazyLoading", js_runtime_lazy_loading, 0,
      JS_RT_NATIVE_TRANSIENT | JS_RT_NATIVE_UNPROFILED },
};

/* dom.js marks native layers with this and removes it before page script.
   A private lazy interface instead supplies its new prototype followed by
   the operations whose Web IDL argument counts need marking. */
static JSValue js_runtime_mark_platform_layer(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv)
{
    (void) this_value;
    if (argc == 1) JS_MarkPlatformLayer(context, argv[0]);
    if (argc > 1) {
        JS_MarkPlatformInterface(context, argv[0], 0);
        for (int i = 1; i < argc; i++)
            (void) JS_SetRequiredArguments(context, argv[i]);
    }
    return JS_UNDEFINED;
}

static const JsRtNative runtime_natives_first[] = {
    { "__tilefinchMarkPlatformLayer", js_runtime_mark_platform_layer, 1,
      JS_RT_NATIVE_TRANSIENT | JS_RT_NATIVE_UNPROFILED },
    { "__tilefinchCssSupports", js_css_supports, 2, 0 },
    { "__tilefinchQuirksMode", js_quirks_mode, 0, 0 },
    { "__tilefinchSelectorSyntaxValid", js_selector_syntax_valid, 1, 0 },
    { "__tilefinchFontShorthandValid", js_font_shorthand_valid, 1, 0 },
    { "__tilefinchCssFontFaces", js_css_font_faces, 0, 0 },
    { "__tilefinchCompileInlineEventHandler",
      js_compile_inline_event_handler, 4, 0 },
#ifndef TILEFINCH_DISABLE_WASM
    { "__tilefinchWasmAvailable", js_wasm_available, 0, 0 },
    { "__tilefinchWasmInstantiate", js_wasm_instantiate, 2, 0 },
    { "__tilefinchWasmCompile", js_wasm_compile, 1, 0 },
    { "__tilefinchWasmValidate", js_wasm_validate, 1, 0 },
    { "__tilefinchWasmModuleInfo", js_wasm_module_info, 3, 0 },
    { "__tilefinchWasmMemoryGrow", js_wasm_memory_grow, 2, 0 },
    { "__tilefinchWasmGlobalGet", js_wasm_global_get, 2, 0 },
    { "__tilefinchWasmGlobalSet", js_wasm_global_set, 3, 0 },
    { "__tilefinchWasmDetachBuffer", js_wasm_detach_buffer, 1, 0 },
    { "__tilefinchWasmSnapshotSource", js_wasm_snapshot_source, 1, 0 },
#endif
    { "__tilefinchCompressionRun",
      js_rt_compression_run, 3, JS_RT_NATIVE_COMPRESSION_STREAMS },
    { "__tilefinchBody", js_dom_body, 0, 0 },
    { "__tilefinchDocumentElement", js_dom_document_element, 0, 0 },
    { "__tilefinchQuery", js_dom_query, 1, 0 },
    { "__tilefinchQueryAll", js_dom_query_all, 2, 0 },
    /* dom.js captures and deletes both. */
    { "__tilefinchRegisterShadowRoot", js_dom_register_shadow_root, 1,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchAssignSlot", js_dom_assign_slot, 1,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchConstructedSheetText",
      js_dom_constructed_sheet_text, 2, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchSheetDisabled",
      js_dom_sheet_disabled, 3, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchSheetRevision",
      js_dom_sheet_revision, 1, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchCssStatementEnds",
      js_css_statement_ends, 1, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchSetAdoptedSheets",
      js_dom_set_adopted_sheets, 2, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchMatches", js_dom_matches, 2, 0 },
    { "__tilefinchClosest", js_dom_closest, 2, 0 },
    { "__tilefinchMakeFastGetter", js_dom_make_fast_getter, 3, 0 },
    { "__tilefinchMakeFastMethod", js_dom_make_fast_method, 4, 0 },
    { "__tilefinchRelation", js_dom_relation, 2, 0 },
    { "__tilefinchComparePosition", js_dom_compare_position, 2, 0 },
    { "__tilefinchIsAncestor", js_dom_is_ancestor, 2, 0 },
    { "__tilefinchAncestorHandles", js_dom_ancestor_handles, 2, 0 },
    { "__tilefinchSelectorsTestAttribute",
      js_dom_selectors_test_attribute, 1, 0 },
    { "__tilefinchNextAncestorEntry", js_dom_next_ancestor_entry, 3, 0 },
    { "__tilefinchIsConnected", js_dom_is_connected, 1, 0 },
    { "__tilefinchRootNode", js_dom_root_node, 2, 0 },
    { "__tilefinchShadowRelevant", js_dom_shadow_relevant, 1, 0 },
    { "__tilefinchPreInsertClear", js_dom_pre_insert_clear, 5, 0 },
    { "__tilefinchNodeOwner", js_dom_node_owner, 2, 0 },
    { "__tilefinchChildren", js_dom_children, 1, 0 },
    { "__tilefinchChildNodes", js_dom_child_nodes, 1, 0 },
    { "__tilefinchLiveNodeList", js_rt_dom_live_node_list, 4, 0 },
    { "__tilefinchDocumentChildNodes", js_dom_document_child_nodes, 0, 0 },
    { "__tilefinchTagName", js_dom_tag_name, 1, 0 },
    { "__tilefinchNodeIdentity", js_dom_node_identity, 3, 0 },
    { "__tilefinchParseColor", js_dom_parse_color, 1, 0 },
    { "__tilefinchCommitCanvasSurface", js_canvas_commit_surface, 8, 0 },
    { "__tilefinchCanvasImageSource", js_canvas_image_source, 1, 0 },
#ifndef TILEFINCH_DISABLE_WEBGL
    { "__tilefinchWebGLRender", js_webgl_render, 8, 0 },
    { "__tilefinchWebGLIndexMaximum", js_webgl_index_maximum, 4, 0 },
    { "__tilefinchWebGLPremultiplyUpload", js_webgl_premultiply_upload, 3, 0 },
    { "__tilefinchWebGLFiniteFloat32", js_webgl_finite_float32, 2, 0 },
    { "__tilefinchWebGLCombineMatrix4", js_webgl_combine_matrix4, 3, 0 },
    { "__tilefinchWebGLReadPixels", js_webgl_read_pixels, 7, 0 },
    { "__tilefinchWebGLSnapshot", js_webgl_snapshot, 1, 0 },
    { "__tilefinchWebGLReleaseSurface", js_webgl_release_surface, 1, 0 },
    { "__tilefinchWebGLPublishFrame", js_webgl_publish_frame, 1, 0 },
#endif
    { "__tilefinchSetFullscreen", js_dom_set_fullscreen, 2, 0 },
    { "__tilefinchPageControlsNotice", js_dom_page_controls_notice, 1, 0 },
    { "__tilefinchCanvasRasterRect", js_canvas_raster_rect, 13, 0 },
    { "__tilefinchCanvasRasterRectBatch", js_canvas_raster_rect_batch, 4, 0 },
    { "__tilefinchCanvasMeasureText", js_canvas_measure_text, 5, 0 },
    { "__tilefinchCanvasRasterPath", js_canvas_raster_path, 21, 0 },
    { "__tilefinchCanvasRasterPaintBatch",
      js_canvas_raster_paint_batch, 4, 0 },
    { "__tilefinchCanvasRasterImage", js_canvas_raster_image, 20, 0 },
    { "__tilefinchCanvasRasterImageBatch",
      js_canvas_raster_image_batch, 5, 0 },
    { "__tilefinchNodeType", js_dom_node_type, 1, 0 },
    { "__tilefinchDescendants", js_dom_descendants, 2, 0 },
    { "__tilefinchCustomElementCandidates",
      js_dom_custom_element_candidates, 3, 0 },
    { "__tilefinchTraverse", js_dom_traverse, 4, 0 },
    { "__tilefinchDeclaredShadowRoots",
      js_dom_declared_shadow_roots, 0, 0 },
    { "__tilefinchObserveParserInsertions",
      js_dom_observe_parser_insertions, 1, 0 },
    { "__tilefinchNamedElementIds", js_dom_named_element_ids, 0, 0 },
    { "__tilefinchFrameHandles", js_dom_frame_handles, 1, 0 },
    { "__tilefinchContent", js_dom_content, 1, 0 },
    { "__tilefinchClone", js_dom_clone, 2, 0 },
    { "__tilefinchAttributes", js_dom_attributes, 1, 0 },
    { "__tilefinchCreate", js_dom_create, 2, 0 },
    { "__tilefinchCreateFragment", js_dom_create_fragment, 0, 0 },
    { "__tilefinchCreateText", js_dom_create_text, 1, 0 },
    { "__tilefinchCreateComment", js_dom_create_comment, 1, 0 },
    { "__tilefinchSetCustomState", js_dom_set_custom_state, 2, 0 },
    { "__tilefinchGetCustomState", js_dom_get_custom_state, 2, 0 },
    { "__tilefinchRetainNodeWrapper", js_dom_retain_node_wrapper, 1, 0 },
    { "__tilefinchKeepNodeHandle", js_dom_keep_node_handle, 1, 0 },
    { "__tilefinchMakeWrapper", js_dom_make_wrapper, 6, 0 },
    { "__tilefinchCacheFastProto", js_dom_cache_fast_proto, 2, 0 },
    { "__tilefinchWrapFast", js_dom_wrap_fast, 2, 0 },
    { "__tilefinchNodeWrapper", js_dom_node_wrapper, 1, 0 },
    { "__tilefinchNoteEventState", js_dom_note_event_state, 3, 0 },
    { "__tilefinchGrowEventTargets", js_dom_grow_event_targets, 1, 0 },
    { "__tilefinchGetText", js_dom_get_text, 1, 0 },
    { "__tilefinchSetText", js_dom_set_text, 2, 0 },
    { "__tilefinchGetInnerHTML", js_dom_get_inner_html, 1, 0 },
    { "__tilefinchSetInnerHTML", js_dom_set_inner_html, 2, 0 },
    { "__tilefinchGetAttribute", js_dom_get_attribute, 2, 0 },
    { "__tilefinchImageProperty", js_dom_image_property, 2, 0 },
};

/* js_fetch_cors_install() runs between the last two tables. */
static const JsRtNative runtime_natives_second[] = {
    { "__tilefinchSetAttribute", js_dom_set_attribute, 3, 0 },
    /* compat.js captures and deletes it (permissions.query()). */
    { "__tilefinchMediaCapturePermission", js_media_capture_permission, 0,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchSetControlValue", js_dom_set_control_value, 2, 0 },
    { "__tilefinchControlConstraints", js_dom_constraints, 1, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchControlChecked", js_dom_control_checked, 1,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchFormDirection", js_dom_form_direction, 1,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchSelectChoice", js_dom_select_choice, 2, 0 },
    { "__tilefinchParserFormOwner", js_dom_parser_form_owner, 1, 0 },
    { "__tilefinchHasParserFormOwners", js_dom_has_parser_form_owners, 0, 0 },
    { "__tilefinchDomVersion", js_dom_version, 0, 0 },
    { "__tilefinchRemoveAttribute", js_dom_remove_attribute, 2, 0 },
    { "__tilefinchStyleGet", js_style_get, 3, 0 },
    { "__tilefinchComputedStyleGet", js_computed_style_get, 2, 0 },
    { "__tilefinchComputedStyleRead", js_computed_style_read, 3, 0 },
    { "__tilefinchComputedStyleValues", js_computed_style_values, 2, 0 },
    { "__tilefinchRenderedText", js_dom_rendered_text, 1, 0 },
    { "__tilefinchComputedStyleSupport", js_computed_style_support, 1, 0 },
    { "__tilefinchTransitionSnapshot", js_transition_snapshot, 2, 0 },
    { "__tilefinchTransitionDiscover", js_transition_discover, 2, 0 },
    { "__tilefinchTimingFunction", js_timing_function, 1, 0 },
    { "__tilefinchAttributeChangeMayAffectHas",
      js_attribute_change_may_affect_has, 4, 0 },
    { "__tilefinchStyleReach", js_style_reach, 2, 0 },
    { "__tilefinchStyleSet", js_style_set, 4, 0 },
    { "__tilefinchAppend", js_dom_append, 2, 0 },
    { "__tilefinchPrepareDynamicSubtree",
      js_dom_prepare_dynamic_subtree, 3, 0 },
    { "__tilefinchInsertBefore", js_dom_insert_before, 3, 0 },
    { "__tilefinchRemove", js_dom_remove, 1, 0 },
    { "__tilefinchRecordEvent", js_dom_record_event, 0, 0 },
    { "__tilefinchRecordEventHandler", js_dom_record_event_handler, 0, 0 },
    { "__tilefinchStorageGet", js_storage_get, 2, 0 },
    { "__tilefinchStorageAvailable", js_storage_available, 0, 0 },
    { "__tilefinchStorageEstimate", js_storage_estimate, 0, 0 },
    { "__tilefinchHeapMemorySnapshot", js_heap_memory_snapshot, 0, 0 },
    { "__tilefinchStorageSet", js_storage_set, 3, 0 },
    { "__tilefinchStorageLength", js_storage_length, 1, 0 },
    { "__tilefinchStorageKey", js_storage_key, 2, 0 },
    { "__tilefinchStorageRemove", js_storage_remove, 2, 0 },
    { "__tilefinchStorageClear", js_storage_clear, 1, 0 },
    { "__tilefinchCookieGet", js_cookie_get, 0, 0 },
    { "__tilefinchCookieSet", js_cookie_set, 1, 0 },
    { "__tilefinchConsoleLog", js_console_log, 1, 0 },
    { "__tilefinchParseURL", js_parse_url, 3, 0 },
    { "__tilefinchDocumentBaseURI", js_document_base_uri, 0, 0 },
    { "__tilefinchCurrentDocumentURL", js_current_document_url, 0, 0 },
    { "__tilefinchSecureContext", js_secure_context, 0, 0 },
    { "__tilefinchDocumentDomainValid", js_document_domain_valid, 2, 0 },
    { "__tilefinchDocumentURLRevision", js_document_url_revision, 0, 0 },
    { "__tilefinchSetDocumentURL", js_set_document_url, 1, 0 },
    { "__tilefinchHistoryTarget", js_history_target, 0, 0 },
};

static const JsRtNative runtime_natives_third[] = {
    { "__tilefinchScriptForceAsync", js_script_force_async, 1, 0 },
    { "__tilefinchScriptAsyncAssigned", js_script_async_assigned, 1, 0 },
    { "__tilefinchElementNonce", js_element_nonce, 2, 0 },
    { "__tilefinchCryptoRandomFill", js_rt_crypto_random_fill, 1, 0 },
    { "__tilefinchMediaMatches", js_rt_media_matches, 6, 0 },
    { "__tilefinchDecodeUtf8Valid",
      js_rt_utf8_decode_valid, 2, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEncodingName", js_rt_encoding_name, 1, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchDecodeBytes", js_rt_decode_bytes, 3, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEncodeUtf8", js_rt_utf8_encode, 1, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchBodyByteLimit", js_rt_body_byte_limit, 1,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchBlobFits", js_rt_blob_fits, 1, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchBlobUtf8Chunk", js_rt_blob_utf8_chunk, 1, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchDetachArrayBuffer", js_rt_detach_array_buffer, 1, 0 },
    { "__tilefinchIsProxy", js_rt_is_proxy, 1, 0 },
    { "__tilefinchCryptoDigest", js_rt_crypto_digest, 3, 0 },
    { "__tilefinchCryptoKey", js_rt_crypto_key, 1, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchCryptoRun", js_rt_crypto_run, 6, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchReadDataURL", js_rt_data_url_read, 1,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchVerifyResourceIntegrity",
      js_rt_resource_integrity_verify, 2, 0 },
    { "__tilefinchBase64EncodeBytes", js_rt_base64_encode_bytes, 1, 0 },
    { "__tilefinchBase64EncodeLatin1", js_rt_base64_encode_latin1, 1, 0 },
    { "__tilefinchBase64DecodeString", js_rt_base64_decode_string, 1, 0 },
    { "__tilefinchPerformanceNow", js_performance_now, 1, 0 },
    { "__tilefinchPerformanceSample", js_performance_sample, 1, 0 },
    { "__tilefinchSchedulerNow", js_scheduler_now, 0, 0 },
    { "__tilefinchHeapRoom", js_may_grow, 1, 0 },
    { "__tilefinchCallbackCheckpoint", js_callback_checkpoint, 0, 0 },
    { "__tilefinchQueueCheckpointContinuation",
      js_rt_queue_checkpoint_continuation, 1, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchEnqueueMicrotask",
      js_enqueue_microtask, 1, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchDateNow", js_date_now, 1, 0 },
    { "__tilefinchPostMessage", js_post_message, 3, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchPostKeyMessage", js_post_key_message, 6,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchRequestNavigation", js_request_navigation, 2, 0 },
    { "__tilefinchNavigateFrame", js_navigate_frame, 2,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchNoteNewWindow", js_note_new_window, 1, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchUserActivationState",
      js_user_activation_state, 0, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchRequestMedia", js_request_media, 4, 0 },
#ifdef TILEFINCH_LOCAL_PAYLOADS
    { "__tilefinchLocalFile", js_local_file, 1, 0 },
#endif
    { "__tilefinchRequestScroll", js_request_scroll, 1, 0 },
    { "__tilefinchGeometry", js_element_geometry, 1, 0 },
    { "__tilefinchShapeAt", js_shape_at, 3, 0 },
    { "__tilefinchSetElementScroll", js_set_element_scroll, 4, 0 },
    { "__tilefinchBindFrameRealm", js_bind_frame_realm, 3,
      JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchFrameScope", js_frame_scope, 1, JS_RT_NATIVE_TRANSIENT },
    { "__tilefinchParserWrite",
      js_dom_parser_write, 1, JS_RT_NATIVE_TRANSIENT },
};

typedef struct {
    const char *property;
    const char *function_name;
    JSCFunction *function;
    uint8_t arguments;
} RuntimeNamedMethod;

/* Element and document query methods the bootstrap moves onto their
   prototypes; they keep their Web name, unlike the bridge natives. */
static const RuntimeNamedMethod runtime_named_methods[] = {
    { "__tilefinchDocumentQuerySelector",
      "querySelector", js_dom_query_selector_method, 1 },
    { "__tilefinchDocumentQuerySelectorAll",
      "querySelectorAll", js_dom_query_selector_all_method, 1 },
    { "__tilefinchDocumentGetElementById",
      "getElementById", js_dom_get_element_by_id_method, 1 },
    { "__tilefinchElementQuerySelector",
      "querySelector", js_dom_query_selector_method, 1 },
    { "__tilefinchElementQuerySelectorAll",
      "querySelectorAll", js_dom_query_selector_all_method, 1 },
    { "__tilefinchDocumentFragmentQuerySelector",
      "querySelector", js_dom_query_selector_method, 1 },
    { "__tilefinchDocumentFragmentQuerySelectorAll",
      "querySelectorAll", js_dom_query_selector_all_method, 1 },
};

static bool runtime_install_named_methods(JSContext *context, JSValue global)
{
    for (size_t i = 0; i < sizeof(runtime_named_methods)
                                / sizeof(runtime_named_methods[0]); i++) {
        const RuntimeNamedMethod *method = &runtime_named_methods[i];
        if (!js_rt_install_named_function(context, global, method->property,
                                    method->function_name, method->function,
                                    method->arguments))
            return false;
    }
    return true;
}

#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
static const JsRtNative runtime_validation_natives[] = {
#if defined(__PSP__) && defined(TILEFINCH_PSP_VALIDATION_LOG)
    { "__tilefinchValidationThreadCpuUs", js_validation_thread_cpu_us, 0, 0 },
    { "__tilefinchValidationPhase", js_validation_phase, 4, 0 },
    { "__tilefinchValidationRenderHistory",
      js_validation_render_history, 1, 0 },
#endif
    { "__tilefinchValidationHashBytes", js_validation_hash_bytes, 3, 0 },
    { "__tilefinchReleaseNodeWrapper", js_dom_release_node_wrapper, 2, 0 },
    { "__tilefinchRefuseFrameSetups", js_refuse_frame_setups, 1, 0 },
    { "__tilefinchUnresolvedPromiseOperations",
      js_rt_unresolved_promise_operations, 0, 0 },
};
#endif

/* The realm's globals before any bootstrap runs: the native tables, the
   host facts the bootstrap reads (__tilefinch* values), the deterministic
   Math.random, and `document` with its title and currentScript. The
   document object is consumed when it becomes the global. */
bool js_runtime_install_globals(ScriptRuntime *host, JSValue global,
                                    JSValue *js_document_slot,
                                    const ScriptRuntimeOptions *options,
                                    uint64_t performance_time_origin_ms)
{
    PocDocument *document = host->document;
    JSValue js_document = *js_document_slot;
    const int css_viewport_width = options->viewport.css_width;
    const int css_viewport_height = options->viewport.css_height;
    const int device_width = options->viewport.device_width;
    const int device_height = options->viewport.device_height;
    bool setup_ok = true;
    if (setup_ok)
        setup_ok = JS_RT_INSTALL_NATIVES(
            host->context, global, runtime_entry_natives);
    if (setup_ok) {
        setup_ok = JS_DefinePropertyValueStr(
            host->context, global,
            "__tilefinchCspAllowsInlineEventHandlers",
            JS_NewBool(
                host->context,
                tilefinch_csp_allows_script_attribute(
                    &document->content_security_policy)),
            0) >= 0;
    }
    if (setup_ok && host->bridge.deterministic_entropy) {
        JSValue math = JS_GetPropertyStr(host->context, global, "Math");
        JSValue random = JS_NewCFunction(host->context,
                                         js_replay_math_random,
                                         "random", 0);
        if (JS_IsException(math) || JS_IsException(random)) {
            setup_ok = false;
            if (!JS_IsException(random))
                JS_FreeValue(host->context, random);
        } else {
            /* JS_SetPropertyStr consumes random on success or failure. */
            setup_ok = JS_SetPropertyStr(host->context, math,
                                         "random", random) >= 0;
        }
        JS_FreeValue(host->context, math);
    }
    if (setup_ok) {
        setup_ok = js_rt_define_field(
            host->context, global, "__tilefinchLocationHref",
            JS_NewString(host->context, options->location_href == NULL
                                            ? host->document_url
                                            : options->location_href)) >= 0;
    }
    if (setup_ok) {
        const char *document_referrer = options->document_referrer == NULL
            ? "" : options->document_referrer;
        if (strlen(document_referrer) >= TILEFINCH_URL_SERIALIZED_LIMIT) {
            setup_ok = false;
        } else {
            setup_ok = js_rt_define_field(
                host->context, global, "__tilefinchDocumentReferrer",
                JS_NewString(host->context, document_referrer)) >= 0;
        }
    }
    if (setup_ok) {
        setup_ok = js_rt_define_field(
            host->context, global, "__tilefinchPerformanceTimeOrigin",
            JS_NewFloat64(
                host->context, (double) performance_time_origin_ms)) >= 0;
    }
    if (setup_ok) {
        /* The realm reports its top-level document's identity, the same one
           fetch_prepare_page_request() puts on that document's requests.
           Worker navigators mirror this value. */
        const char *site_user_agent =
            site_identity_user_agent_override(host->top_level_url);
        setup_ok = js_rt_define_field(
            host->context, global, "__tilefinchBrowserUserAgent",
            JS_NewString(host->context, site_user_agent != NULL
                ? site_user_agent : TILEFINCH_BROWSER_USER_AGENT)) >= 0;
    }
    if (setup_ok) {
        setup_ok = js_rt_define_field(
            host->context, global, "__tilefinchBrowserBrand",
            JS_NewString(host->context, TILEFINCH_BROWSER_BRAND)) >= 0
            && js_rt_define_field(
                host->context, global, "__tilefinchBrowserBrandVersion",
                JS_NewString(host->context,
                             TILEFINCH_BROWSER_BRAND_VERSION)) >= 0
            && js_rt_define_field(
                host->context, global, "__tilefinchBrowserFullVersion",
                JS_NewString(host->context,
                             TILEFINCH_BROWSER_FULL_VERSION)) >= 0;
    }
#if TILEFINCH_PLATFORM_IS_LIBRARY
    if (setup_ok) {
        JSValue profile = JS_NewObjectProto(host->context, JS_NULL);
        setup_ok = !JS_IsException(profile)
            && js_rt_define_field(host->context, profile, "platform",
                JS_NewString(host->context, TILEFINCH_PLATFORM_JS_NAME)) >= 0
            && js_rt_define_field(host->context, profile, "uaPlatform",
                JS_NewString(host->context, TILEFINCH_PLATFORM_NAME)) >= 0
            && js_rt_define_field(host->context, profile, "arch",
                JS_NewString(host->context, TILEFINCH_PLATFORM_ARCH)) >= 0
            && js_rt_define_field(host->context, profile, "bits",
                JS_NewString(host->context, TILEFINCH_PLATFORM_BITNESS)) >= 0
            && js_rt_define_field(host->context, profile, "formFactor",
                JS_NewString(host->context, TILEFINCH_PLATFORM_FORM_FACTOR)) >= 0
            && js_rt_define_field(host->context, profile, "model",
                JS_NewString(host->context, TILEFINCH_PLATFORM_MODEL)) >= 0
            && js_rt_define_field(host->context, profile, "ver",
                JS_NewString(host->context, TILEFINCH_PLATFORM_VERSION)) >= 0
            && js_rt_define_field(host->context, profile, "mobile",
                JS_NewBool(host->context, TILEFINCH_PLATFORM_MOBILE_JS)) >= 0
            && js_rt_define_field(host->context, profile, "cores",
                JS_NewInt32(host->context, 4)) >= 0
            && js_rt_define_field(host->context, profile, "mem",
                JS_NewFloat64(host->context, 4.0)) >= 0
            && js_rt_define_field(host->context, profile, "connectionType",
                JS_NewString(host->context, "unknown")) >= 0
            && js_rt_define_field(host->context, profile, "downlinkMax",
                JS_NewFloat64(host->context, INFINITY)) >= 0
            && js_rt_define_field(host->context, profile, "effectiveType",
                JS_NewString(host->context, "4g")) >= 0
            && js_rt_define_field(host->context, profile, "rtt",
                JS_NewInt32(host->context, 50)) >= 0
            && js_rt_define_field(host->context, profile, "downlink",
                JS_NewFloat64(host->context, 10.0)) >= 0;
        if (setup_ok) {
            setup_ok = js_rt_define_field(
                host->context, global, "__tilefinchPlatformProfile", profile) >= 0;
        } else {
            JS_FreeValue(host->context, profile);
        }
    }
    int32_t webgl_width = 0, webgl_height = 0;
    size_t webgl_pixels = 0, webgl_surface_bytes = 0;
    js_webgl_drawing_limits(&host->bridge, &webgl_width, &webgl_height,
                            &webgl_pixels, &webgl_surface_bytes);
    if (setup_ok && webgl_pixels > TILEFINCH_WEBGL_PIXEL_LIMIT) {
        int32_t max_w = webgl_width, max_h = webgl_height;
        size_t max_pixels = webgl_pixels;
        JSValue limits = JS_NewArray(host->context);
        setup_ok = !JS_IsException(limits)
            && JS_SetPropertyUint32(host->context, limits, 0,
                JS_NewInt32(host->context, max_w)) >= 0
            && JS_SetPropertyUint32(host->context, limits, 1,
                JS_NewInt32(host->context, max_h)) >= 0
            && JS_SetPropertyUint32(host->context, limits, 2,
                JS_NewFloat64(host->context, (double) max_pixels)) >= 0;
        if (setup_ok) {
            setup_ok = JS_SetPropertyStr(
                host->context, global, "__tilefinchWebGLDrawingLimits", limits) >= 0;
        } else {
            JS_FreeValue(host->context, limits);
        }
    }
#endif
#if TILEFINCH_LAB_ENVIRONMENT
    /* Lab knob; the bootstrap reads an absent flag as false. */
    if (setup_ok
        && tilefinch_lab_getenv("TILEFINCH_DIAGNOSTIC_MOBILE_SAFARI") != NULL) {
        host->diagnostic_mobile_safari = true;
        setup_ok = JS_SetPropertyStr(
            host->context, global, "__tilefinchDiagnosticMobileSafari",
            JS_TRUE) >= 0;
    }
#endif
    if (setup_ok) {
        setup_ok = js_lazy_webpack_install(host, global);
    }
    if (setup_ok) {
        setup_ok = JS_SetPropertyStr(
            host->context, global, "__tilefinchViewportWidth",
            JS_NewInt32(host->context, css_viewport_width)) >= 0
            && JS_SetPropertyStr(
                host->context, global, "__tilefinchViewportHeight",
                JS_NewInt32(host->context, css_viewport_height)) >= 0
            && JS_SetPropertyStr(
                host->context, global, "__tilefinchDeviceWidth",
                JS_NewInt32(host->context, device_width)) >= 0
            && JS_SetPropertyStr(
                host->context, global, "__tilefinchDeviceHeight",
                JS_NewInt32(host->context, device_height)) >= 0
            && JS_SetPropertyStr(
                host->context, global, "__tilefinchViewportScale",
                JS_NewFloat64(host->context,
                              (double) device_width
                              / (double) css_viewport_width)) >= 0;
    }
#ifdef JS_RT_TEST_INSTRUMENTS
    /* Host and validation realms only: the bootstrap then publishes its
       test-only probes. hardening.js deletes this flag; lazy modules get it
       back from js_runtime_load_lazy_bootstrap(). */
    if (setup_ok && host->test_probes) {
        setup_ok = JS_SetPropertyStr(
            host->context, global, "__tilefinchTestProbes", JS_TRUE) >= 0;
    }
#endif
    if (setup_ok) {
        setup_ok = JS_SetPropertyStr(
            host->context, global,
            "__tilefinchPointerMarkupInitiallyPresent",
            JS_NewBool(
                host->context,
                host->document != NULL
                    && host->document->pointer_event_attributes_present)) >= 0;
    }
    if (setup_ok) {
        /* Each table installs in row order; the module tables sit at
           their historical places, so the global's own-property order
           is unchanged. */
        setup_ok = JS_RT_INSTALL_NATIVES(
                       host->context, global, runtime_natives_first)
                   && JS_RT_INSTALL_NATIVES(
                       host->context, global, runtime_natives_second)
                   && js_fetch_cors_install(host->context, global)
                   && JS_RT_INSTALL_NATIVES(
                       host->context, global, runtime_natives_third)
                   && runtime_install_named_methods(host->context, global);
    }
    if (setup_ok) {
        setup_ok = js_rt_define_field(host->context, js_document, "title",
            JS_NewString(host->context, document->title == NULL ? "" : document->title)) >= 0;
        if (setup_ok) {
            JSAtom current_script_atom = JS_NewAtom(
                host->context, "currentScript");
            JSValue current_script_getter = JS_NewCFunction(
                host->context, js_document_current_script,
                "get currentScript", 0);
            if (current_script_atom == JS_ATOM_NULL
                || JS_IsException(current_script_getter)) {
                if (!JS_IsException(current_script_getter)) {
                    JS_FreeValue(host->context, current_script_getter);
                }
                setup_ok = false;
            } else if (JS_DefinePropertyGetSet(
                           host->context, js_document,
                           current_script_atom, current_script_getter,
                           JS_UNDEFINED,
                           JS_PROP_CONFIGURABLE | JS_PROP_ENUMERABLE) < 0) {
                /* No setter: author code cannot write the native execution
                   scope. Configurable so the bootstrap can move it to
                   Document.prototype, where WebIDL puts it (hardening.js). */
                setup_ok = false;
            }
            JS_FreeAtom(host->context, current_script_atom);
        }
        if (setup_ok) {
            int property_result = JS_SetPropertyStr(host->context, global, "document",
                                                    js_document);
            js_document = JS_UNDEFINED;
            setup_ok = property_result >= 0;
        }
    }

#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
    if (setup_ok)
        setup_ok = JS_RT_INSTALL_NATIVES(
            host->context, global, runtime_validation_natives);
#endif
    *js_document_slot = js_document;
    return setup_ok;
}

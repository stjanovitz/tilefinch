/* Tilefinch Community License 1.0 — see LICENSE, Part A. */
#include "../src/js_runtime_internal.h"
#include <pthread.h>
#include <string.h>

/* Check the JS length before converting or concatenating diagnostic text. */
static bool diagnostic_string_fits(JSContext *ctx, JSValueConst v)
{
    JSValue length = JS_GetPropertyStr(ctx, v, "length");
    bool fits = JS_VALUE_GET_TAG(length) == JS_TAG_INT && JS_VALUE_GET_INT(length) <= 1024;
    JS_FreeValue(ctx, length);
    return fits;
}

/* Don't enumerate or stringify objects: diagnostics must not run getters,
   format huge BigInts or allocate a full UTF-8 copy of a large string. */
void tf_app_console(JSContext *ctx, int argc, JSValueConst *argv)
{
    if (argc < 2 || JS_HasException(ctx)) return;
    TilefinchAppDiagnostic kind = TILEFINCH_APP_LOG;
    char line[512] = "";
    size_t used = 0;
    for (int i = 0; i < argc && i <= 16; ++i) {
        JSValueConst v = argv[i];
        const char *text = "[value]", *allocated = NULL;
        if (JS_IsString(v)) {
            if (diagnostic_string_fits(ctx, v))
                text = allocated = JS_ToCString(ctx, v);
            else if (JS_HasException(ctx)) goto failed;
            else text = "[long string]";
        } else if (JS_IsNumber(v) || JS_IsBool(v) || JS_IsNull(v) || JS_IsUndefined(v)) {
            text = allocated = JS_ToCString(ctx, v);
        }
        if (!text) goto failed;
        if (!i) {
            if (!strcmp(text, "warn")) kind = TILEFINCH_APP_WARNING;
            if (!strcmp(text, "error")) kind = TILEFINCH_APP_ERROR;
        } else {
            if (used && used < sizeof(line)-1) line[used++] = ' ';
            size_t n = strlen(text);
            if (n >= sizeof(line) - used) {
                n = sizeof(line) - used - 1;
                while (n && ((unsigned char)text[n] & 0xc0) == 0x80) --n;
            }
            memcpy(line + used, text, n);
            used += n;
            line[used] = 0;
        }
        if (allocated) JS_FreeCString(ctx, allocated);
        if (used == sizeof(line)-1) break;
    }
    tf_app_report(kind, line);
    return;
failed:
    JS_FreeValue(ctx, JS_GetException(ctx));
}

static JSValue app_console(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv)
{
    (void)self;
    tf_app_console(ctx, argc, argv);
    return JS_UNDEFINED;
}

/* Finds a property of an Error without running page code: 1 and a data
   value, 0 when absent, -1 when finding it could run page code (a getter,
   or a proxy or other exotic object on the prototype chain). */
static int plain_property(JSContext *ctx, JSValueConst error, JSAtom key, JSValue *value)
{
    *value = JS_UNDEFINED;
    JSValue probe = JS_NewObject(ctx);
    if (JS_IsException(probe)) return -1;
    JSClassID plain = JS_GetClassID(probe), error_class = JS_GetClassID(error);
    JS_FreeValue(ctx, probe);
    JSValue at = JS_DupValue(ctx, error);
    int found = -1;
    for (int depth = 0; depth < 64; ++depth) {
        JSClassID id = JS_GetClassID(at);
        if (JS_IsProxy(at) || (id != plain && id != error_class)) break;
        JSPropertyDescriptor d;
        int own = JS_GetOwnProperty(ctx, &d, at, key);
        if (own < 0) break;
        if (own) {
            bool data = !(d.flags & JS_PROP_GETSET);
            JS_FreeValue(ctx, d.getter);
            JS_FreeValue(ctx, d.setter);
            if (data) { *value = d.value; found = 1; }
            else JS_FreeValue(ctx, d.value);
            break;
        }
        JSValue up = JS_GetPrototype(ctx, at);
        JS_FreeValue(ctx, at);
        at = up;
        if (JS_IsException(up)) { at = JS_UNDEFINED; break; }
        if (JS_IsNull(up)) { found = 0; break; }
    }
    JS_FreeValue(ctx, at);
    if (JS_HasException(ctx)) JS_FreeValue(ctx, JS_GetException(ctx));
    return found;
}

/* The text of an Error for a report, "Name: message" as
   Error.prototype.toString builds it, read from data properties only.
   Undefined when that would need page code: a getter, a proxy, a name or
   message that is an object or a symbol. A custom toString is not called;
   the engine's own reporting of the rejection has already run it once. */
static JSValue app_error_text(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv)
{
    (void)self;
    if (argc < 1 || !JS_IsError(ctx, argv[0])) return JS_UNDEFINED;
    static const char *const keys[] = {"name", "message"};
    const char *part[2] = {NULL, NULL};
    size_t size[2] = {0, 0};
    bool safe = true, too_long = false;
    for (int i = 0; i < 2 && safe; ++i) {
        JSAtom key = JS_NewAtom(ctx, keys[i]);
        JSValue v;
        safe = key != JS_ATOM_NULL && plain_property(ctx, argv[0], key, &v) >= 0;
        JS_FreeAtom(ctx, key);
        if (!safe) break;
        /* ToString of a primitive other than a symbol runs no page code. */
        if (JS_IsObject(v) || JS_IsSymbol(v) || JS_IsBigInt(ctx, v)) safe = false;
        else if (JS_IsString(v) && !diagnostic_string_fits(ctx,v)) {
            too_long = !JS_HasException(ctx);
            safe = false;
        }
        else if (!JS_IsUndefined(v)) safe = (part[i] = JS_ToCStringLen(ctx, &size[i], v)) != NULL;
        JS_FreeValue(ctx, v);
    }
    JSValue text = too_long ? JS_NewString(ctx,"[long string]") : JS_UNDEFINED;
    if (safe) {
        const char *name = part[0] ? part[0] : "Error", *message = part[1] ? part[1] : "";
        size_t n = part[0] ? size[0] : 5, m = size[1];
        if (!n || !m) text = n ? JS_NewStringLen(ctx, name, n) : JS_NewStringLen(ctx, message, m);
        else {
            char *joined = js_malloc(ctx, n + m + 2);
            if (joined) {
                memcpy(joined, name, n);
                memcpy(joined + n, ": ", 2);
                memcpy(joined + n + 2, message, m);
                text = JS_NewStringLen(ctx, joined, n + m + 2);
                js_free(ctx, joined);
            }
        }
    }
    for (int i = 0; i < 2; ++i) if (part[i]) JS_FreeCString(ctx, part[i]);
    if (JS_IsException(text)) text = JS_UNDEFINED;
    if (JS_HasException(ctx)) JS_FreeValue(ctx, JS_GetException(ctx));
    return text;
}

/* Runs before author code. A rejection that is still unhandled after its
   unhandledrejection event (no preventDefault) is reported as an error.
   Watching runs no page code: the event's accessors and String are the
   browser's own, kept here before the page can replace them, and an Error
   is described by app_error_text. With or without a report callback, a
   page sees the same calls of its own code. Offline contexts never send a
   beacon, so sendBeacon returns false. */
void tf_app_document(ScriptRuntime *r)
{
    static const char source[] =
        "((report, describe, watch, offline) => {'use strict';"
        "if (watch) { const later = queueMicrotask, apply = Reflect.apply, string = String,"
        "getter = (type, key) => Object.getOwnPropertyDescriptor(type.prototype, key).get,"
        "reasonOf = getter(PromiseRejectionEvent, 'reason'), prevented = getter(Event, 'defaultPrevented');"
        "EventTarget.prototype.addEventListener.call(globalThis, 'unhandledrejection', event => {"
        "if (!event.isTrusted) return;"
        "const reason = apply(reasonOf, event, []);"
        "later(() => {"
        "if (apply(prevented, event, [])) return;"
        "const text = reason !== null && (typeof reason === 'object' || typeof reason === 'function')"
        "? describe(reason) : typeof reason === 'bigint' ? '[value]' : string(reason);"
        "report('error', 'Uncaught (in promise)', text === undefined ? '[value]' : text)})}) }"
        "if (offline) { const receiver = navigator, parse = URL, string = String,"
        "typeError = TypeError, doc = document, apply = Reflect.apply,"
        "markNative = globalThis.__tilefinchMarkNativeFunction,"
        "baseOf = (Object.getOwnPropertyDescriptor(Node.prototype, 'baseURI') ||"
        " Object.getOwnPropertyDescriptor(Document.prototype, 'baseURI')).get,"
        "protocolOf = Object.getOwnPropertyDescriptor(URL.prototype, 'protocol').get;"
        "const fn = function sendBeacon(url, data = null) {"
        "if (this !== receiver) throw new typeError('Illegal invocation');"
        "if (arguments.length < 1) throw new typeError("
        "\"Failed to execute 'sendBeacon' on 'Navigator': 1 argument required, but only 0 present.\");"
        "const target = new parse(string(url), apply(baseOf, doc, []));"
        "const protocol = apply(protocolOf, target, []);"
        "if (protocol !== 'http:' && protocol !== 'https:')"
        " throw new typeError('Beacon requires an HTTP(S) URL');"
        "return false };"
        "if (typeof markNative === 'function') markNative(fn);"
        "Object.defineProperty(Navigator.prototype, 'sendBeacon', {__proto__: null,"
        "configurable: true, enumerable: true, writable: true, value: fn}) }"
        "})";
    const TilefinchAppConfig *app = tf_active_app();
    bool watch = app && app->report, offline = tf_offline_context();
    if (!r || (!watch && !offline)) return;
    JSContext *ctx = r->context;
    JSValue setup = JS_Eval(ctx, source, sizeof(source) - 1, "<application realm>",
                            JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_TRUSTED);
    if (!JS_IsException(setup)) {
        JSValue argv[] = {JS_NewCFunction(ctx, app_console, "report", 3),
                          JS_NewCFunction(ctx, app_error_text, "describe", 1),
                          JS_NewBool(ctx, watch), JS_NewBool(ctx, offline)};
        JSValue done = JS_IsException(argv[0]) || JS_IsException(argv[1]) ? JS_EXCEPTION
                     : JS_Call(ctx, setup, JS_UNDEFINED, 4, argv);
        JS_FreeValue(ctx, argv[0]);
        JS_FreeValue(ctx, argv[1]);
        JS_FreeValue(ctx, done);
    }
    JS_FreeValue(ctx, setup);
    if (JS_HasException(ctx)) JS_FreeValue(ctx, JS_GetException(ctx));
}

enum { NAMES = 32, NAME_LENGTH = 64, CALLS = 16, LISTENERS = 32, EVENTS = 32 };
typedef struct { char name[NAME_LENGTH + 1]; } Name;
typedef TilefinchBridgeValue Value;
typedef struct {
    Value value;
    size_t capacity;
} Payload;

typedef struct {
    Name key;
    Payload state;
    uint64_t revision;
    unsigned watchers;
    bool requested;
} Topic;

typedef struct {
    Topic *topic;
    JSValue fn;
    uint64_t id, seen;
    bool watch;
} Listener;

typedef struct {
    Topic *topic;
    uint64_t last, through;
    Payload payload;
} Event;

/* Only this subobject and its pre-reserved byte buffer cross threads.
   All links and mutations are protected by worker_lock. */
typedef struct Worker {
    struct Worker *next;
    uint64_t id;
    TilefinchWaker waker;
    Payload result;
    int error;
    bool completed;
} Worker;
static pthread_mutex_t worker_lock = PTHREAD_MUTEX_INITIALIZER;
static Worker *workers;
static uint64_t serial; /* All views share one owner thread. */

enum { FREE_SLOT, QUEUED, OFFERED, WORKING, READY, RETIRED };
typedef struct {
    uint64_t id;
    unsigned status, remaining;
    const char *name;
    JSValue fn;
    int error;
    bool notify;
    Payload payload;
    Worker worker;
} Call;

typedef struct AppBridge {
    JSContext *ctx;
    Budget *budget;
    TilefinchWaker waker;
    uint64_t document;
    TilefinchApp *managed;
    bool ready;
    TilefinchAppFault fault;
    TilefinchBridgeConfig limits;
    TilefinchBridgeStats stats;
    Name methods[NAMES];
    Topic topics[NAMES];
    Call calls[CALLS];
    Listener listeners[LISTENERS];
    Event events[EVENTS];
    unsigned head, count, next_kind, next_watch, next_call;
#ifdef TILEFINCH_LIBRARY_STREAMS
    struct Streams *streams;
#endif
} Bridge;

static uint64_t new_id(void)
{
    return serial < UINT64_C(9007199254740991) ? ++serial : 0;
}

/* Revision 15 is the first with a bridge, so only its size is valid. */
bool tilefinch_bridge_config_init_sized(TilefinchBridgeConfig *cfg, size_t size)
{
    if (!cfg || size != sizeof(*cfg)) return false;
    *cfg = (TilefinchBridgeConfig){
        .struct_size = sizeof(*cfg), .max_pending_requests = 8, .max_listeners = 16,
        .max_deliveries = 16, .timeout_ms = 5000,
        .max_message_bytes = 16384, .max_queue_bytes = 65536};
    return true;
}

static bool valid_names(const char *const *names, size_t n)
{
    if (n > NAMES || (n && !names)) return false;
    for (size_t i = 0; i < n; ++i) {
        const char *s = names[i];
        if (!s || !*s) return false;
        for (size_t j = 0; s[j]; ++j) {
            char c = s[j];
            if (j == NAME_LENGTH || !((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
                || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')) return false;
        }
        for (size_t j = 0; j < i; ++j) if (!strcmp(s, names[j])) return false;
    }
    return true;
}

#ifdef TILEFINCH_LIBRARY_STREAMS
static bool valid_sources(const TilefinchBridgeConfig *cfg);
#else
static bool valid_sources(const TilefinchBridgeConfig *cfg)
{
    for (unsigned i = 0; i < TILEFINCH_STREAM_SOURCE_LIMIT; ++i)
        if (cfg->streams[i]) return false;
    return true;
}
#endif

bool tf_bridge_valid(const TilefinchBridgeConfig *c)
{
    return c && c->struct_size == sizeof(*c) && valid_names(c->methods, c->method_count)
        && valid_names(c->events, c->event_count) && (c->method_count || c->event_count || c->streams[0])
        && c->max_pending_requests && c->max_pending_requests <= CALLS
        && c->max_listeners && c->max_listeners <= LISTENERS
        && c->max_deliveries && c->max_deliveries <= EVENTS
        && c->timeout_ms && c->timeout_ms <= 60000 && c->max_message_bytes
        && c->max_message_bytes <= 262144 && c->max_queue_bytes >= c->max_message_bytes
        && c->max_queue_bytes <= 1048576 && valid_sources(c);
}

static bool valid(Value v, size_t cap)
{
    return v.size <= cap && (!v.size || v.data) &&
        (v.format == TILEFINCH_BRIDGE_BYTES || (v.format == TILEFINCH_BRIDGE_JSON && v.size));
}

static void release(Bridge *b, Payload *p)
{
    b->stats.queued_bytes -= p->capacity;
    if (p->value.data) budget_free(b->budget, (void *)p->value.data);
    *p = (Payload){0};
}

/* Allocate before retiring the previous value: refusal leaves it readable.
   Same-size updates overwrite in place, including borrowed argument echoes. */
static void *reserve_payload(Bridge *b, Payload *p, size_t capacity)
{
    size_t others = b->stats.queued_bytes - p->capacity;
    if (capacity > b->limits.max_message_bytes || capacity > b->limits.max_queue_bytes - others)
        return NULL;
    void *ptr = (void *)p->value.data;
    if (!ptr || capacity != p->capacity)
        ptr = budget_malloc_category(b->budget, BUDGET_CATEGORY_NAVIGATION, capacity + 1);
    return ptr;
}

static void commit_payload(Bridge *b, Payload *p, Value v, size_t capacity, void *ptr)
{
    size_t others = b->stats.queued_bytes - p->capacity;
    ((char *)ptr)[v.size] = 0;
    if (p->value.data && ptr != p->value.data) budget_free(b->budget, (void *)p->value.data);
    v.data = ptr;
    *p = (Payload){v, capacity};
    b->stats.queued_bytes = others + capacity;
    if (b->stats.peak_bytes < b->stats.queued_bytes) b->stats.peak_bytes = b->stats.queued_bytes;
}

static bool store(Bridge *b, Payload *p, Value v, size_t capacity)
{
    if (!valid(v, capacity)) return false;
    void *ptr = reserve_payload(b,p,capacity);
    if (!ptr) return false;
    if (v.size) memmove(ptr, v.data, v.size);
    commit_payload(b,p,v,capacity,ptr);
    return true;
}

static Call *lookup(Bridge *b, uint64_t id)
{
    if (b && id) for (unsigned i = 0; i < b->limits.max_pending_requests; ++i)
        if (b->calls[i].id == id) return &b->calls[i];
    return NULL;
}

static Topic *topic(Bridge *b, const char *name)
{
    for (size_t i = 0; i < b->limits.event_count; ++i)
        if (!strcmp(name, b->topics[i].key.name)) return &b->topics[i];
    return NULL;
}

static bool detach(Call *c, bool force)
{
    Worker *w = &c->worker;
    pthread_mutex_lock(&worker_lock);
    bool take = force || w->completed;
    if (take) {
        Worker **p = &workers;
        while (*p && *p != w) p = &(*p)->next;
        if (*p) *p = w->next;
        c->payload = w->result;
        c->error = w->error;
        c->status = READY;
    }
    pthread_mutex_unlock(&worker_lock);
    return take;
}

enum { TIMEOUT = TILEFINCH_BRIDGE_CANCELLED + 1 };
static void cancel(Bridge *b, Call *c, int reason)
{
    if (!c || c->status >= READY) return;
    c->notify = c->status != QUEUED;
    if (c->status == WORKING) detach(c, true);
    release(b, &c->payload);
    c->error = reason;
    c->status = READY;
}

static JSValue failure(Bridge *b, const char *name);
#ifdef TILEFINCH_LIBRARY_STREAMS
#include "streams.inc"
#endif

void tf_bridge_tick(Bridge *b, unsigned elapsed)
{
    if (!b) return;
#ifdef TILEFINCH_LIBRARY_STREAMS
    if (b->streams) streams_tick(b, elapsed);
#endif
    for (unsigned i = 0; i < b->limits.max_pending_requests; ++i) {
        Call *c = b->calls + i;
        if (!c->status || c->status >= READY || (c->status == WORKING && detach(c, false))) continue;
        if (c->remaining > elapsed) c->remaining -= elapsed;
        else {
            cancel(b, c, TIMEOUT);
            ++b->stats.timed_out;
        }
    }
}

static bool pending_state(Listener *l)
{
    return l->id && l->watch && l->seen != l->topic->revision;
}

void tf_bridge_schedule(Bridge *b, TilefinchStep *step)
{
    if (!b) return;
    bool poll = false, ready = b->count != 0;
    for (unsigned i = 0; i < b->limits.max_pending_requests; ++i) {
        Call *c = &b->calls[i];
        poll |= c->status == QUEUED || c->notify;
        ready |= c->status == READY;
        if (c->status && c->status < READY && c->remaining < step->next_wakeup_ms)
            step->next_wakeup_ms = c->remaining;
    }
    for (size_t i = 0; i < b->limits.event_count; ++i)
        poll |= b->topics[i].requested != !!b->topics[i].watchers;
    for (unsigned i = 0; i < b->limits.max_listeners; ++i)
        ready |= pending_state(&b->listeners[i]);
    if (poll) step->changes |= TILEFINCH_CHANGE_BRIDGE;
#ifdef TILEFINCH_LIBRARY_STREAMS
    if (b->streams) streams_schedule(b, step);
#endif
    if (ready) step->next_wakeup_ms = 0;
}

bool tilefinch_bridge_poll(TilefinchView *view, TilefinchBridgeRequest *r)
{
    Bridge *b = tf_bridge_for_view(view);
    if (!r) return false;
    if (!b) { *r = (TilefinchBridgeRequest){0}; return false; }
    *r = (TilefinchBridgeRequest){.document = b->document};
    Call *first = NULL;
    for (unsigned i = 0; i < b->limits.max_pending_requests; ++i) {
        Call *c = b->calls + i;
        if (c->notify) {
            r->id = c->id;
            r->name = c->name;
            r->kind = TILEFINCH_BRIDGE_CANCEL;
            c->notify = false;
            if (c->status == RETIRED) *c = (Call){0};
            return true;
        }
        if (c->status == QUEUED && (!first || first->id > c->id)) first = c;
    }
    if (first) {
        first->status = OFFERED;
        r->kind = TILEFINCH_BRIDGE_CALL;
        r->id = first->id;
        r->name = first->name;
        r->argument = first->payload.value;
        return true;
    }
    for (size_t i = 0; i < b->limits.event_count; ++i) {
        Topic *t = &b->topics[i];
        if (t->requested == !!t->watchers) continue;
        t->requested = !!t->watchers;
        r->kind = t->requested ? TILEFINCH_BRIDGE_WATCH : TILEFINCH_BRIDGE_UNWATCH;
        r->name = t->key.name;
        return true;
    }
    return false;
}

bool tilefinch_bridge_request_active(TilefinchView *v, uint64_t id)
{
    Call *c = lookup(tf_bridge_for_view(v), id);
    return c && (c->status == OFFERED || c->status == WORKING);
}

static Call *offered(Bridge *b, uint64_t id)
{
    Call *c = lookup(b, id);
    if (c && c->status == OFFERED) return c;
    if (b) ++b->stats.late_replies;
    return NULL;
}

bool tilefinch_bridge_resolve(TilefinchView *v, uint64_t id, Value value)
{
    Bridge *b = tf_bridge_for_view(v);
    Call *c = offered(b, id);
    if (!c) return false;
    if (!store(b, &c->payload, value, value.size)) { ++b->stats.refused; return false; }
    c->status = READY;
    return true;
}

bool tilefinch_bridge_reject(TilefinchView *v, uint64_t id, TilefinchBridgeError error)
{
    Bridge *b = tf_bridge_for_view(v);
    Call *c = offered(b, id);
    if (!c || error < TILEFINCH_BRIDGE_DEVICE_ERROR || error > TILEFINCH_BRIDGE_CANCELLED) return false;
    release(b, &c->payload);
    c->error = error;
    c->status = READY;
    return true;
}

TilefinchBridgeTicket tilefinch_bridge_ticket(TilefinchView *v, uint64_t id, size_t capacity)
{
    Bridge *b = tf_bridge_for_view(v);
    Call *c = offered(b, id);
    if (!c || !store(b, &c->payload, (Value){.format=TILEFINCH_BRIDGE_BYTES}, capacity)) {
        if (c) ++b->stats.refused;
        return (TilefinchBridgeTicket){0};
    }
    c->status = WORKING;
    pthread_mutex_lock(&worker_lock);
    c->worker = (Worker){.next=workers, .id=id, .waker=b->waker, .result=c->payload};
    workers = &c->worker;
    pthread_mutex_unlock(&worker_lock);
    c->payload = (Payload){0};
    return (TilefinchBridgeTicket){id};
}

bool tilefinch_bridge_complete(TilefinchBridgeTicket ticket, Value value, TilefinchBridgeError error)
{
    if (!ticket.id || (unsigned)error > TILEFINCH_BRIDGE_CANCELLED) return false;
    pthread_mutex_lock(&worker_lock);
    Worker *w = workers;
    while (w && w->id != ticket.id) w = w->next;
    if (!w || w->completed || (!error && !valid(value, w->result.capacity))) {
        pthread_mutex_unlock(&worker_lock);
        return false;
    }
    if (!error) {
        void *ptr = (void *)w->result.value.data;
        if (value.size) memcpy(ptr, value.data, value.size);
        ((char *)ptr)[value.size] = 0;
        value.data = ptr;
        w->result.value = value;
    }
    w->error = error;
    w->completed = true;
    TilefinchWaker wake = w->waker;
    pthread_mutex_unlock(&worker_lock);
    if (wake.id) tilefinch_wake(wake);
    return true;
}

static Listener *recipient(Bridge *b, Event *e)
{
    Listener *first = NULL;
    for (unsigned i = 0; i < b->limits.max_listeners; ++i) {
        Listener *l = &b->listeners[i];
        if (!l->watch && l->topic == e->topic && l->id > e->last && l->id <= e->through &&
            (!first || l->id < first->id)) first = l;
    }
    return first;
}

bool tilefinch_bridge_emit(TilefinchView *v, uint64_t doc, const char *name, Value value)
{
    Bridge *b = tf_bridge_for_view(v);
    Topic *t = b && doc == b->document && name ? topic(b, name) : NULL;
    if (!t || !valid(value, b->limits.max_message_bytes)) return false;
    Event e = {.topic=t, .through=serial};
    if (!recipient(b, &e)) return true;
    if (b->count == b->limits.max_deliveries || !store(b, &e.payload, value, value.size)) {
        ++b->stats.refused;
        return false;
    }
    b->events[(b->head + b->count++) % EVENTS] = e;
    return true;
}

static void topic_changed(Bridge *b, Topic *t)
{
    for (unsigned i = 0; i < b->limits.max_listeners; ++i)
        if (b->listeners[i].topic == t && pending_state(&b->listeners[i])) {
            ++b->stats.coalesced;
            break;
        }
    ++t->revision;
}

bool tilefinch_bridge_publish(TilefinchView *v, uint64_t doc, const char *name, Value value)
{
    Bridge *b = tf_bridge_for_view(v);
    Topic *t = b && doc == b->document && name ? topic(b, name) : NULL;
    if (!t || !valid(value, b->limits.max_message_bytes)) return false;
    Value old = t->state.value;
    if (old.data && old.format == value.format && old.size == value.size &&
        (!value.size || !memcmp(old.data, value.data, value.size))) {
        ++b->stats.coalesced;
        return true;
    }
    if (!store(b, &t->state, value, value.size)) { ++b->stats.refused; return false; }
    topic_changed(b,t);
    return true;
}

bool tilefinch_bridge_surface(TilefinchView *v, uint64_t doc, const char *name,
    TilefinchPixelFormat format, unsigned w, unsigned h, const void *pixels,
    size_t pitch, size_t capacity)
{
    Bridge *b = tf_bridge_for_view(v);
    Topic *t = b && doc == b->document && name ? topic(b,name) : NULL;
    if (!t || !t->watchers || !pixels || !w || !h || w>65535 || h>65535 ||
        (format!=TILEFINCH_RGBA8888 && format!=TILEFINCH_RGB565)) return false;
    size_t row=w*(format==TILEFINCH_RGBA8888 ? 4u : 2u);
    if (pitch<row || capacity<row || h-1>(capacity-row)/pitch) return false;
    if (b->limits.max_message_bytes<4 || h>(b->limits.max_message_bytes-4)/(w*4)) {
        ++b->stats.refused;
        return false;
    }
    size_t n=4+w*h*4;
    uint8_t *p=reserve_payload(b,&t->state,n);
    if (!p) { ++b->stats.refused; return false; }
    /* No failures or callbacks from here to publication. A padded source
       row is never exposed, and equal-sized frames reuse the queue slot. */
    p[0]=(uint8_t)w; p[1]=(uint8_t)(w>>8);
    p[2]=(uint8_t)h; p[3]=(uint8_t)(h>>8);
    for (unsigned y=0;y<h;y++) {
        const uint8_t *src=(const uint8_t *)pixels+y*pitch;
        uint8_t *dst=p+4+y*w*4;
        if (format==TILEFINCH_RGBA8888) memcpy(dst,src,row);
        else for (unsigned x=0;x<w;x++) {
            uint16_t rgb;
            memcpy(&rgb,src+2*x,2);
            unsigned r=rgb>>11, g=(rgb>>5)&63, blue=rgb&31;
            dst[x*4]=(uint8_t)((r<<3)|(r>>2));
            dst[x*4+1]=(uint8_t)((g<<2)|(g>>4));
            dst[x*4+2]=(uint8_t)((blue<<3)|(blue>>2));
            dst[x*4+3]=255;
        }
    }
    commit_payload(b,&t->state,(Value){TILEFINCH_BRIDGE_BYTES,p,n},n,p);
    topic_changed(b,t);
    return true;
}

uint64_t tilefinch_bridge_document(TilefinchView *v)
{
    Bridge *b = tf_bridge_for_view(v);
    return b ? b->document : 0;
}

bool tilefinch_bridge_stats(TilefinchView *v, TilefinchBridgeStats *out)
{
    Bridge *b = tf_bridge_for_view(v);
    if (!b || !out) return false;
    *out = b->stats;
    return true;
}

static JSValue failure(Bridge *b, const char *name)
{
    ++b->stats.refused;
    return JS_NewString(b->ctx, name);
}

static JSValue submit(Bridge *b, const char *method, JSValueConst *args)
{
    JSContext *ctx = b->ctx;
    unsigned i = 0;
    while (i < b->limits.max_pending_requests && b->calls[i].status) ++i;
    if (i == b->limits.max_pending_requests) return failure(b, "QuotaExceededError");
    uint32_t timeout;
    if (JS_ToUint32(ctx, &timeout, args[4])) return JS_EXCEPTION;
    if (!timeout || timeout > b->limits.timeout_ms) timeout = b->limits.timeout_ms;
    uint64_t id = new_id();
    if (!id) return failure(b, "QuotaExceededError");
    Call *c = b->calls + i;
    bool ok;
    if (JS_IsString(args[2])) {
        size_t n;
        const char *s = JS_ToCStringLen(ctx, &n, args[2]);
        if (!s) return JS_EXCEPTION;
        ok = store(b, &c->payload, (Value){TILEFINCH_BRIDGE_JSON, s, n}, n);
        JS_FreeCString(ctx, s);
    } else {
        size_t offset, len, stride, size;
        JSValue ab = JS_GetTypedArrayBuffer(ctx, args[2], &offset, &len, &stride);
        if (JS_IsException(ab)) return JS_EXCEPTION;
        uint8_t *p = JS_GetArrayBuffer(ctx, &size, ab);
        ok = p && offset <= size && len <= size - offset &&
            store(b, &c->payload, (Value){TILEFINCH_BRIDGE_BYTES, p + offset, len}, len);
        JS_FreeValue(ctx, ab);
        if (!p) return JS_EXCEPTION;
    }
    if (!ok) return failure(b, "QuotaExceededError");
    c->id = id;
    c->name = method;
    c->fn = JS_DupValue(ctx, args[3]);
    c->remaining = timeout;
    c->status = QUEUED;
    ++b->stats.pending;
    return JS_NewInt64(ctx, (int64_t)id);
}

static JSValue command(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    DomBridge *dom = JS_GetContextOpaque(ctx);
    Bridge *b = dom ? tf_bridge_get(dom->host) : NULL;
    if (!b || b->ctx != ctx || argc < 2) return JS_UNDEFINED;
    int op;
    if (JS_ToInt32(ctx, &op, args[0])) return JS_EXCEPTION;
    if (b->managed && op < 0) {
        if (op == -1) b->ready = true;
        else if (op == -3 && JS_IsBool(args[1]) && JS_ToBool(ctx, args[1]) &&
                 script_runtime_allocation_refusals(dom->host)) tf_app_script_oom(dom->host);
        else if (!b->fault) b->fault = op == -2 ? TILEFINCH_APP_REPORTED_FAILURE
                                                 : TILEFINCH_APP_SCRIPT_FAILED;
        return JS_UNDEFINED;
    }
#ifdef TILEFINCH_LIBRARY_STREAMS
    if (op >= 6) return stream_command(b, op, argc, args);
#endif
    if (op == 1 || op == 4) {
        int64_t id;
        if (JS_ToInt64(ctx, &id, args[1])) return JS_EXCEPTION;
        if (id <= 0) return JS_UNDEFINED;
        if (op == 1) cancel(b, lookup(b, (uint64_t)id), TILEFINCH_BRIDGE_CANCELLED);
        else for (unsigned i = 0; i < b->limits.max_listeners; ++i) {
            Listener *l = &b->listeners[i];
            if (l->id != (uint64_t)id) continue;
            if (l->watch) --l->topic->watchers;
            JS_FreeValue(ctx, l->fn);
            *l = (Listener){0};
            --b->stats.listeners;
            break;
        }
        return JS_UNDEFINED;
    }
    const char *method = NULL;
    Topic *t = NULL;
    if (JS_IsString(args[1])) {
        size_t n;
        const char *s = JS_ToCStringLen(ctx, &n, args[1]);
        if (!s) return JS_EXCEPTION;
        if (n <= NAME_LENGTH && n == strlen(s)) {
            if (op == 0 || op == 5) {
                for (size_t i = 0; i < b->limits.method_count; ++i)
                    if (!strcmp(s, b->methods[i].name)) method = b->methods[i].name;
            } else t = topic(b, s);
        }
        JS_FreeCString(ctx, s);
    }
    if (op == 5) return JS_NewBool(ctx, method != NULL);
    if (argc < 4 || !JS_IsFunction(ctx, args[3]) || (!method && !t))
        return failure(b, "NotSupportedError");
    if (op == 0 && argc == 5) return submit(b, method, args);
    if (t) for (unsigned i = 0; i < b->limits.max_listeners; ++i) {
        Listener *l = &b->listeners[i];
        if (l->id) continue;
        uint64_t id = new_id();
        if (!id) break;
        *l = (Listener){.topic=t, .fn=JS_DupValue(ctx, args[3]), .id=id, .watch=op == 3};
        if (l->watch) ++t->watchers;
        ++b->stats.listeners;
        return JS_NewInt64(ctx, (int64_t)id);
    }
    return failure(b, "QuotaExceededError");
}

static void prepare(Bridge *b, JSValue *fn, JSValue args[2], JSValue callback,
                    int error, Value v)
{
    static const char *const names[] = {NULL, "DeviceError", "NotSupportedError",
        "InvalidArgumentError", "AbortError", "TimeoutError"};
    JSContext *ctx = b->ctx;
    *fn = JS_DupValue(ctx, callback);
    args[0] = error ? JS_NewString(ctx, names[error]) : JS_NULL;
    args[1] = error ? JS_UNDEFINED : v.format == TILEFINCH_BRIDGE_BYTES
        ? JS_NewArrayBufferCopy(ctx, v.data, v.size) : JS_NewStringLen(ctx, v.data, v.size);
    if (JS_IsException(args[0]) || JS_IsException(args[1])) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        JS_FreeValue(ctx, args[0]);
        JS_FreeValue(ctx, args[1]);
        args[0] = JS_TRUE; /* allocation-free rejection */
        args[1] = JS_UNDEFINED;
    }
}

/* Round-robin between replies, ordered events and latest-only snapshots.
   Consume before calling any author code, which can immediately unsubscribe. */
bool tf_bridge_take(Bridge *b, JSValue *fn, JSValue args[2])
{
    unsigned kinds = 3;
#ifdef TILEFINCH_LIBRARY_STREAMS
    if (b->streams) ++kinds;
#endif
    for (unsigned pass = 0; pass < kinds; ++pass) {
        unsigned kind = b->next_kind;
        b->next_kind = (kind + 1) % kinds;
#ifdef TILEFINCH_LIBRARY_STREAMS
        if (kind == 3) {
            if (streams_take(b, fn, args)) return true;
            continue;
        }
#endif
        if (kind == 0) {
            for (unsigned i = 0; i < b->limits.max_pending_requests; ++i) {
                Call *c = &b->calls[b->next_call];
                b->next_call = (b->next_call + 1) % b->limits.max_pending_requests;
                if (c->status != READY) continue;
                prepare(b, fn, args, c->fn, c->error, c->payload.value);
                release(b, &c->payload);
                JS_FreeValue(b->ctx, c->fn);
                --b->stats.pending;
                if (c->notify) c->status = RETIRED;
                else *c = (Call){0};
                return true;
            }
        } else if (kind == 1) {
            while (b->count) {
                Event *e = b->events + b->head;
                Listener *l = recipient(b, e);
                if (l) {
                    prepare(b, fn, args, l->fn, 0, e->payload.value);
                    e->last = l->id;
                    if (recipient(b, e)) return true;
                }
                release(b, &e->payload);
                b->head = (b->head + 1) % EVENTS;
                --b->count;
                if (l) return true;
            }
        } else {
            for (unsigned i = 0; i < b->limits.max_listeners; ++i) {
                Listener *l = b->listeners + b->next_watch;
                b->next_watch = (b->next_watch + 1) % b->limits.max_listeners;
                if (!pending_state(l)) continue;
                prepare(b, fn, args, l->fn, 0, l->topic->state.value);
                l->seen = l->topic->revision;
                return true;
            }
        }
    }
    return false;
}

Bridge *tf_bridge_get(ScriptRuntime *r) { return r ? r->app_bridge : NULL; }
TilefinchApp *tf_bridge_runner(const Bridge *b) { return b ? b->managed : NULL; }
bool tf_app_ready(const Bridge *b) { return b && b->ready; }
TilefinchAppFault tf_app_fault(const Bridge *b) { return b ? b->fault : TILEFINCH_APP_LOAD_FAILED; }
void tf_app_script_oom(ScriptRuntime *runtime)
{
    Bridge *b = tf_bridge_get(runtime);
    if (b && b->managed) b->fault = TILEFINCH_APP_MEMORY;
}

void tf_bridge_destroy(ScriptRuntime *r)
{
    Bridge *b = tf_bridge_get(r);
    if (!b) return;
    r->app_bridge = NULL;
#ifdef TILEFINCH_LIBRARY_STREAMS
    if (b->streams) streams_destroy(b);
#endif
    for (unsigned i = 0; i < b->limits.max_pending_requests; ++i) {
        Call *c = b->calls + i;
        if (c->status == WORKING) detach(c, true);
        if (c->status && c->status != RETIRED) JS_FreeValue(b->ctx, c->fn);
        release(b, &c->payload);
    }
    for (unsigned i = 0; i < b->limits.max_listeners; ++i)
        if (b->listeners[i].id) JS_FreeValue(b->ctx, b->listeners[i].fn);
    for (size_t i = 0; i < b->limits.event_count; ++i) release(b, &b->topics[i].state);
    for (unsigned i = 0; i < EVENTS; ++i) release(b, &b->events[i].payload);
    budget_free(b->budget, b);
}

bool tf_bridge_attach(ScriptRuntime *r, const struct BridgeLoad *load)
{
    static const char source[] = {
#include "bridge_js.inc"
    };
    if (!r || r->app_bridge) return false;
    uint64_t id = new_id();
    if (!id) return false;
    Bridge *b = budget_calloc_category(r->budget, BUDGET_CATEGORY_NAVIGATION, 1, sizeof(*b));
    if (!b) return false;
    r->app_bridge = b;
    b->document = id;
    b->managed = load->managed;
    JSContext *ctx = b->ctx = r->context;
    b->budget = r->budget;
    b->waker = load->waker;
    b->limits = *load->config;
    for (size_t i = 0; i < b->limits.method_count; ++i)
        strcpy(b->methods[i].name, b->limits.methods[i]);
    for (size_t i = 0; i < b->limits.event_count; ++i)
        strcpy(b->topics[i].key.name, b->limits.events[i]);
    b->limits.methods = b->limits.events = NULL;
#ifdef TILEFINCH_LIBRARY_STREAMS
    if (b->limits.streams[0] && !streams_init(b)) {
        tf_bridge_destroy(r);
        return false;
    }
#endif
    JSValue factory = JS_Eval(ctx, source, sizeof(source)-1, "<application bridge>",
                              JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_TRUSTED);
    JSValue result = JS_EXCEPTION;
    if (!JS_IsException(factory)) {
        JSValue argv[] = {JS_NewCFunction(ctx, command, "dispatch", 5),
                          JS_NewUint32(ctx, (uint32_t)b->limits.max_message_bytes),
                          JS_NewBool(ctx, b->managed != NULL)};
        if (!JS_IsException(argv[0])) result = JS_Call(ctx, factory, JS_UNDEFINED, 3, argv);
        JS_FreeValue(ctx, argv[0]);
        JS_FreeValue(ctx, argv[1]);
        JS_FreeValue(ctx, factory);
    }
    if (JS_IsException(result)) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        tf_bridge_destroy(r);
        return false;
    }
    JS_FreeValue(ctx, result);
    return true;
}

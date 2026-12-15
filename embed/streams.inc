/* Optional application streams. Included only by the SDK's bridge.c. */
#include "tilefinch/streams.h"
#include "../src/sdk_turn.h"

enum { STREAM_CHUNKS = 16 };

/* A worker can access only the current wait's unused tail slot, and only
   under worker_lock. Invalidate the ticket before freeing or reusing it. */
typedef struct StreamWait {
    struct StreamWait *next;
    uint64_t id;
    TilefinchWaker waker;
    void *data;
    size_t capacity;
    bool signaled;
    TilefinchStreamResult result;
} StreamWait;
static StreamWait *waiting;

typedef struct {
    Name key;
    TilefinchStreamSource source;
    void *handle, *closing;
    uint64_t id;
    JSValue receive;
    unsigned remaining;
    unsigned char *buffer;
    size_t sizes[STREAM_CHUNKS];
    unsigned head, count;
    bool held, pending, terminal;
    const char *error;
    StreamWait wait;
} Stream;

typedef struct Streams {
    unsigned count, next_read, next_delivery;
    Stream items[];
} Streams;

static bool valid_source(const TilefinchBridgeConfig *cfg, const TilefinchStreamSource *s)
{
    return s && s->struct_size == sizeof(*s) && valid_names(&s->name, 1) && s->open && s->read && s->close &&
        s->max_chunks && s->max_chunks <= STREAM_CHUNKS && s->chunk_bytes &&
        s->chunk_bytes <= cfg->max_message_bytes &&
        s->chunk_bytes <= cfg->max_queue_bytes / s->max_chunks;
}

static bool valid_sources(const TilefinchBridgeConfig *cfg)
{
    bool gap = false;
    for (unsigned i = 0; i < TILEFINCH_STREAM_SOURCE_LIMIT; ++i) {
        const TilefinchStreamSource *s = cfg->streams[i];
        if (!s) { gap = true; continue; }
        if (gap || !valid_source(cfg, s)) return false;
        for (unsigned k = 0; k < i; ++k)
            if (!strcmp(cfg->streams[k]->name, s->name)) return false;
    }
    return true;
}

bool tilefinch_bridge_register_stream(TilefinchBridgeConfig *cfg, const TilefinchStreamSource *s)
{
    if (!cfg || cfg->struct_size != sizeof(*cfg) || !valid_source(cfg, s)) return false;
    for (unsigned i = 0; i < TILEFINCH_STREAM_SOURCE_LIMIT; ++i) {
        if (!cfg->streams[i]) {
            cfg->streams[i] = s;
            return true;
        }
        if (!strcmp(cfg->streams[i]->name, s->name)) return false;
    }
    return false;
}

static bool streams_init(Bridge *b)
{
    unsigned n = 0;
    while (n < TILEFINCH_STREAM_SOURCE_LIMIT && b->limits.streams[n]) ++n;
    Streams *set = budget_calloc_category(b->budget, BUDGET_CATEGORY_NAVIGATION,
                                          1, sizeof(*set) + n * sizeof(Stream));
    if (!set) return false;
    set->count = n;
    for (unsigned i = 0; i < n; ++i) {
        Stream *s = &set->items[i];
        s->source = *b->limits.streams[i];
        strcpy(s->key.name, s->source.name);
        s->source.name = s->key.name;
        b->limits.streams[i] = NULL;
    }
    b->streams = set;
    return true;
}

static bool valid_result(TilefinchStreamResult result, size_t capacity)
{
    if (result.status == TILEFINCH_STREAM_DATA) return result.size && result.size <= capacity;
    return !result.size && (result.status == TILEFINCH_STREAM_END ||
        result.status == TILEFINCH_STREAM_ERROR || result.status == TILEFINCH_STREAM_WAIT);
}

static bool signal_stream(TilefinchStreamTicket ticket, TilefinchStreamResult result,
                          const void *data)
{
    if (!ticket.id || (result.size && !data)) return false;
    pthread_mutex_lock(&worker_lock);
    StreamWait *w = waiting;
    while (w && w->id != ticket.id) w = w->next;
    if (!w || w->signaled || !valid_result(result, w->capacity)) {
        pthread_mutex_unlock(&worker_lock);
        return false;
    }
    if (result.size) memcpy(w->data, data, result.size);
    w->result = result;
    w->signaled = true;
    TilefinchWaker wake = w->waker;
    pthread_mutex_unlock(&worker_lock);
    if (wake.id) tilefinch_wake(wake);
    return true;
}

bool tilefinch_stream_ready(TilefinchStreamTicket ticket)
{
    return signal_stream(ticket, tilefinch_stream_wait(), NULL);
}

bool tilefinch_stream_complete(TilefinchStreamTicket ticket, TilefinchStreamResult result,
                               const void *data)
{
    return result.status != TILEFINCH_STREAM_WAIT && signal_stream(ticket, result, data);
}

static bool stream_detach(StreamWait *w, bool force)
{
    pthread_mutex_lock(&worker_lock);
    bool take = w->signaled || force;
    if (take) {
        StreamWait **link = &waiting;
        while (*link && *link != w) link = &(*link)->next;
        if (*link) *link = w->next;
        w->id = 0;
    }
    pthread_mutex_unlock(&worker_lock);
    return take;
}

static void stream_close(Stream *s)
{
    if (s->closing) {
        s->source.close(s->closing);
        s->closing = NULL;
    }
}

/* No application callbacks from JS. Detach synchronously; run close in
   the owner pump or teardown, always before another open of this source. */
static void stream_stop(Stream *s, const char *error)
{
    if (s->wait.id) stream_detach(&s->wait, true);
    if (s->handle) {
        s->closing = s->handle;
        s->handle = NULL;
    }
    s->terminal = true;
    s->error = error;
}

static void stream_retire(Bridge *b, Stream *s)
{
    stream_stop(s, NULL);
    if (s->pending) JS_FreeValue(b->ctx, s->receive);
    if (s->buffer) {
        b->stats.queued_bytes -= s->source.chunk_bytes * s->source.max_chunks;
        budget_free(b->budget, s->buffer);
        s->buffer = NULL;
    }
    s->id = 0;
    s->pending = s->held = false;
    s->head = s->count = 0;
}

static void streams_destroy(Bridge *b)
{
    for (unsigned i = 0; i < b->streams->count; ++i) {
        Stream *s = &b->streams->items[i];
        stream_retire(b, s);
        stream_close(s);
    }
    budget_free(b->budget, b->streams);
}

static JSValue stream_command(Bridge *b, int op, int argc, JSValueConst *args)
{
    Streams *set = b->streams;
    if (op == 6) return JS_NewBool(b->ctx, set != NULL);
    if (!set) return JS_UNDEFINED;
    Stream *s = NULL;
    if (op == 7) {
        if (!JS_IsString(args[1])) return failure(b, "NotSupportedError");
        size_t n;
        const char *name = JS_ToCStringLen(b->ctx, &n, args[1]);
        if (!name) return JS_EXCEPTION;
        if (n <= NAME_LENGTH && n == strlen(name))
            for (unsigned i = 0; i < set->count; ++i)
                if (!strcmp(name, set->items[i].key.name)) s = &set->items[i];
        JS_FreeCString(b->ctx, name);
        if (!s) return failure(b, "NotSupportedError");
        if (s->id) return failure(b, "InvalidStateError");
    } else {
        int64_t id;
        if (JS_ToInt64(b->ctx, &id, args[1])) return JS_EXCEPTION;
        for (unsigned i = 0; id > 0 && i < set->count; ++i)
            if (set->items[i].id == (uint64_t)id) s = &set->items[i];
        if (!s) return failure(b, "InvalidStateError");
        if (op == 9) {
            stream_retire(b, s);
            return JS_UNDEFINED;
        }
    }
    if (argc != 4 || !JS_IsFunction(b->ctx, args[2]) || s->pending)
        return failure(b, "InvalidStateError");
    uint32_t timeout;
    if (JS_ToUint32(b->ctx, &timeout, args[3])) return JS_EXCEPTION;
    if (!s->id) {
        /* A window is admitted in full before touching the source. The
           division guard in valid_source bounds this product on 32-bit. */
        size_t size = s->source.chunk_bytes * s->source.max_chunks;
        uint64_t id = new_id();
        if (!id || size > b->limits.max_queue_bytes - b->stats.queued_bytes ||
            !(s->buffer = budget_malloc_category(b->budget, BUDGET_CATEGORY_NAVIGATION, size)))
            return failure(b, "QuotaExceededError");
        b->stats.queued_bytes += size;
        if (b->stats.peak_bytes < b->stats.queued_bytes) b->stats.peak_bytes = b->stats.queued_bytes;
        s->id = id;
        s->terminal = false;
    }
    s->held = false;
    s->pending = true;
    s->receive = JS_DupValue(b->ctx, args[2]);
    s->remaining = timeout && timeout < b->limits.timeout_ms ? timeout : b->limits.timeout_ms;
    return JS_NewInt64(b->ctx, (int64_t)s->id);
}

static bool stream_has_room(const Stream *s)
{
    return s->id && !s->terminal && !s->wait.id &&
        s->count + (unsigned)s->held < s->source.max_chunks;
}

static void stream_accept(Stream *s, TilefinchStreamResult result)
{
    if (result.status == TILEFINCH_STREAM_DATA) {
        unsigned tail = (s->head + s->count) % s->source.max_chunks;
        s->sizes[tail] = result.size;
        ++s->count;
    } else {
        stream_stop(s, result.status == TILEFINCH_STREAM_END ? NULL : "DeviceError");
    }
}

static void stream_read(Bridge *b, Stream *s)
{
    if (!s->handle) s->handle = s->source.open(s->source.user);
    if (!s->handle) { stream_stop(s, "DeviceError"); return; }
    unsigned tail = (s->head + s->count) % s->source.max_chunks;
    size_t capacity = s->source.chunk_bytes;
    unsigned char *data = s->buffer + tail * capacity;
    TilefinchStreamResult result = s->source.read(s->handle, data, capacity);
    if (!valid_result(result, capacity)) result = tilefinch_stream_error();
    if (result.status != TILEFINCH_STREAM_WAIT) {
        stream_accept(s, result);
        return;
    }
    uint64_t id = new_id();
    if (!id || !s->source.on_wait) { stream_stop(s, "DeviceError"); return; }
    pthread_mutex_lock(&worker_lock);
    s->wait = (StreamWait){.next=waiting, .id=id, .waker=b->waker,
                           .data=data, .capacity=capacity};
    waiting = &s->wait;
    pthread_mutex_unlock(&worker_lock);
    s->source.on_wait(s->handle, (TilefinchStreamTicket){id});
}

static void streams_tick(Bridge *b, unsigned elapsed)
{
    Streams *set = b->streams;
    unsigned reads = 0, start = set->next_read;
    for (unsigned i = 0; i < set->count; ++i) {
        unsigned index = (start + i) % set->count;
        Stream *s = &set->items[index];
        stream_close(s);
        if (!s->id) continue;
        if (s->wait.id && stream_detach(&s->wait, false) &&
            s->wait.result.status != TILEFINCH_STREAM_WAIT)
            stream_accept(s, s->wait.result);
        if (s->pending && !s->terminal && !s->count) {
            if (s->remaining <= elapsed) {
                stream_stop(s, "TimeoutError");
                ++b->stats.timed_out;
            } else s->remaining -= elapsed;
        }
        /* At most one read per source and four total per host step. */
        if (reads < 4 && stream_has_room(s) &&
            (!tf_turn || tf_turn_admit(TILEFINCH_PHASE_SERVICES))) {
            stream_read(b, s);
            ++reads;
            set->next_read = (index + 1) % set->count;
        }
        stream_close(s);
    }
}

static void streams_schedule(Bridge *b, TilefinchStep *step)
{
    for (unsigned i = 0; i < b->streams->count; ++i) {
        Stream *s = &b->streams->items[i];
        if (s->closing || stream_has_room(s) || (s->pending && (s->count || s->terminal)))
            step->next_wakeup_ms = 0;
        else if (s->pending && s->remaining < step->next_wakeup_ms)
            step->next_wakeup_ms = s->remaining;
    }
}

/* Transfer the pending callback to the runtime. Copy only actual bytes;
   author code can keep its own ArrayBuffer without pinning a native slot. */
static bool streams_take(Bridge *b, JSValue *fn, JSValue args[2])
{
    Streams *set = b->streams;
    for (unsigned i = 0; i < set->count; ++i) {
        Stream *s = &set->items[set->next_delivery];
        set->next_delivery = (set->next_delivery + 1) % set->count;
        if (!s->pending || (!s->count && !s->terminal)) continue;
        *fn = s->receive;
        s->pending = false;
        args[0] = JS_NULL;
        args[1] = JS_UNDEFINED;
        if (s->count) {
            args[1] = JS_NewArrayBufferCopy(b->ctx, s->buffer + s->head * s->source.chunk_bytes,
                                            s->sizes[s->head]);
            if (!JS_IsException(args[1])) {
                s->head = (s->head + 1) % s->source.max_chunks;
                --s->count;
                s->held = true;
                return true;
            }
            JS_FreeValue(b->ctx, JS_GetException(b->ctx));
            args[0] = JS_TRUE;
            args[1] = JS_UNDEFINED;
        } else if (s->error) {
            args[0] = JS_NewString(b->ctx, s->error);
            if (JS_IsException(args[0])) {
                JS_FreeValue(b->ctx, JS_GetException(b->ctx));
                args[0] = JS_TRUE;
            }
        }
        stream_retire(b, s);
        return true;
    }
    return false;
}

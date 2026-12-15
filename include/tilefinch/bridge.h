/* Tilefinch Community License 1.0 — see LICENSE, Part A. */
#ifndef TILEFINCH_BRIDGE_H
#define TILEFINCH_BRIDGE_H
#include "tilefinch/view.h"

#ifdef __cplusplus
extern "C" {
#endif

#define TILEFINCH_STREAM_SOURCE_LIMIT 8u
struct TilefinchStreamSource;

/* Optional, trusted, self-contained applications only. The dedicated context
   declines HTTP transport. This is not an isolation boundary for untrusted JS. */
typedef struct {
    size_t struct_size;
    const char *const *methods;
    const char *const *events;
    size_t method_count, event_count;
    unsigned max_pending_requests, max_listeners, max_deliveries, timeout_ms;
    size_t max_message_bytes, max_queue_bytes;
    /* Set with tilefinch_bridge_register_stream from optional streams.h. */
    const struct TilefinchStreamSource *streams[TILEFINCH_STREAM_SOURCE_LIMIT];
} TilefinchBridgeConfig;

typedef enum { TILEFINCH_BRIDGE_JSON, TILEFINCH_BRIDGE_BYTES } TilefinchBridgeFormat;
typedef struct {
    TilefinchBridgeFormat format;
    const void *data;
    size_t size;
} TilefinchBridgeValue;

typedef enum {
    TILEFINCH_BRIDGE_CALL, TILEFINCH_BRIDGE_CANCEL,
    TILEFINCH_BRIDGE_WATCH, TILEFINCH_BRIDGE_UNWATCH
} TilefinchBridgeKind;

typedef struct {
    TilefinchBridgeKind kind;
    uint64_t document, id; /* id is nonzero for CALL and CANCEL */
    const char *name;
    TilefinchBridgeValue argument;
} TilefinchBridgeRequest;

typedef enum {
    TILEFINCH_BRIDGE_OK = 0,
    TILEFINCH_BRIDGE_DEVICE_ERROR = 1, TILEFINCH_BRIDGE_UNSUPPORTED,
    TILEFINCH_BRIDGE_INVALID_ARGUMENT, TILEFINCH_BRIDGE_CANCELLED
} TilefinchBridgeError;

typedef struct {
    size_t queued_bytes, peak_bytes;
    unsigned pending, listeners;
    uint64_t coalesced, refused, late_replies, timed_out;
} TilefinchBridgeStats;

/* struct_size follows the SDK size rule: the current size or an earlier
   released one. The init call fills in defaults for the caller's size and
   returns false for a size this library does not know. */
bool tilefinch_bridge_config_init_sized(TilefinchBridgeConfig *config, size_t size);
static inline bool tilefinch_bridge_config_init(TilefinchBridgeConfig *config)
{
    return tilefinch_bridge_config_init_sized(config, sizeof(*config));
}
TilefinchContext *tilefinch_bridge_context_create(size_t bytes, const TilefinchHostServices *host);
/* Copies names; no grant on ordinary loads, history or URL matches. Do not
   pass downloaded HTML. A pending draft decision must be handled separately. */
bool tilefinch_view_load_app_html(TilefinchView *view, const char *url,
                                  const char *html, size_t size, const TilefinchBridgeConfig *config);
uint64_t tilefinch_bridge_document(TilefinchView *view);
/* Poll after input and step. Borrowed name and argument expire on the next
   mutating call, including another poll. A document change retires ALL
   requests and subscriptions; the host must then stop their producers. */
bool tilefinch_bridge_poll(TilefinchView *view, TilefinchBridgeRequest *request);
bool tilefinch_bridge_request_active(TilefinchView *view, uint64_t id);
bool tilefinch_bridge_resolve(TilefinchView *view, uint64_t id, TilefinchBridgeValue value);
bool tilefinch_bridge_reject(TilefinchView *view, uint64_t id, TilefinchBridgeError error);
/* emit is ordered; publish retains the latest state for current and future
   watchers. Copies data on success. JSON must be UTF-8, without terminator. */
bool tilefinch_bridge_emit(TilefinchView *view, uint64_t document, const char *event,
                           TilefinchBridgeValue value);
bool tilefinch_bridge_publish(TilefinchView *view, uint64_t document, const char *state,
                              TilefinchBridgeValue value);
/* Latest complete native frame for tilefinch.surface(name,canvas).
   Copies synchronously; requires a live subscriber and 4+4*w*h queue bytes. */
bool tilefinch_bridge_surface(TilefinchView *view, uint64_t document, const char *name,
    TilefinchPixelFormat format, unsigned width, unsigned height,
    const void *pixels, size_t pitch_bytes, size_t capacity);
bool tilefinch_bridge_stats(TilefinchView *view, TilefinchBridgeStats *stats);

/* Reserve reply storage on the owner thread. Ticket contains no pointers.
   Only complete() may run on a worker. Pass zero error for success, otherwise
   the payload is ignored. Join workers before unloading the library. */
typedef struct { uint64_t id; } TilefinchBridgeTicket;
TilefinchBridgeTicket tilefinch_bridge_ticket(TilefinchView *view, uint64_t id, size_t capacity);
bool tilefinch_bridge_complete(TilefinchBridgeTicket ticket, TilefinchBridgeValue value,
                               TilefinchBridgeError error);
#ifdef __cplusplus
}
#endif
#endif

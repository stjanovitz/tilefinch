/* Tilefinch Community License 1.0 — see LICENSE, Part A. */
#ifndef TILEFINCH_STREAMS_H
#define TILEFINCH_STREAMS_H
#include "tilefinch/bridge.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct { uint64_t id; } TilefinchStreamTicket;
typedef enum {
    TILEFINCH_STREAM_ERROR, TILEFINCH_STREAM_DATA,
    TILEFINCH_STREAM_END, TILEFINCH_STREAM_WAIT
} TilefinchStreamStatus;
typedef struct {
    TilefinchStreamStatus status;
    size_t size;
} TilefinchStreamResult;

static inline TilefinchStreamResult tilefinch_stream_data(size_t bytes)
{
    TilefinchStreamResult r = {TILEFINCH_STREAM_DATA, bytes};
    return r;
}
static inline TilefinchStreamResult tilefinch_stream_end(void)
{
    TilefinchStreamResult r = {TILEFINCH_STREAM_END, 0};
    return r;
}
static inline TilefinchStreamResult tilefinch_stream_error(void)
{
    TilefinchStreamResult r = {TILEFINCH_STREAM_ERROR, 0};
    return r;
}
static inline TilefinchStreamResult tilefinch_stream_wait(void)
{
    TilefinchStreamResult r = {TILEFINCH_STREAM_WAIT, 0};
    return r;
}

/* Owner thread, nonblocking, no reentry. Open on first demand, NULL on
   failure. Close once per successful open. Read borrows buffer only for
   this call. WAIT requires on_wait: arrange one signal or completion
   using the ticket, never keep the buffer. No other read until resumed. */
typedef struct TilefinchStreamSource {
    size_t struct_size; /* sizeof(TilefinchStreamSource) */
    const char *name;
    void *user;
    void *(*open)(void *user);
    TilefinchStreamResult (*read)(void *handle, void *buffer, size_t capacity);
    void (*close)(void *handle);
    size_t chunk_bytes;
    unsigned max_chunks; /* 1..16 including the chunk being consumed */
    void (*on_wait)(void *handle, TilefinchStreamTicket ticket);
} TilefinchStreamSource;

/* Keep source and name alive through app load, user through document teardown.
   One active iterator per source per app. Windows share max_queue_bytes. */
bool tilefinch_bridge_register_stream(TilefinchBridgeConfig *api, const TilefinchStreamSource *source);

/* These two calls alone in this header can run on a worker. A successful
   signal retries read; a completion supplies the result instead. Copies
   DATA before returning. Retired or already consumed tickets return false. */
bool tilefinch_stream_ready(TilefinchStreamTicket ticket);
bool tilefinch_stream_complete(TilefinchStreamTicket ticket, TilefinchStreamResult result,
                               const void *data);
#ifdef __cplusplus
}
#endif
#endif

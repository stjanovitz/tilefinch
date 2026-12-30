#ifndef TILEFINCH_BACKGROUND_REQUEST_SLOT_H
#define TILEFINCH_BACKGROUND_REQUEST_SLOT_H

#include "fetch_internal.h"
#include "fetch_peer.h"

typedef enum {
    FETCH_BACKGROUND_SLOT_FREE = 0,
    FETCH_BACKGROUND_SLOT_PREPARING,
    FETCH_BACKGROUND_SLOT_QUEUED,
    FETCH_BACKGROUND_SLOT_RUNNING,
    FETCH_BACKGROUND_SLOT_COMPLETE,
    FETCH_BACKGROUND_SLOT_TAKING
} FetchBackgroundSlotState;

typedef enum {
    FETCH_BACKGROUND_CHUNK_EMPTY = 0,
    FETCH_BACKGROUND_CHUNK_READY,
    FETCH_BACKGROUND_CHUNK_TAKING
} FetchBackgroundChunkState;

typedef enum {
    FETCH_BACKGROUND_HEADERS_EMPTY = 0,
    FETCH_BACKGROUND_HEADERS_READY,
    FETCH_BACKGROUND_HEADERS_TAKEN
} FetchBackgroundHeadersState;

typedef enum {
    FETCH_BACKGROUND_PRECONNECT_FREE = 0,
    FETCH_BACKGROUND_PRECONNECT_PREPARING,
    FETCH_BACKGROUND_PRECONNECT_QUEUED,
    FETCH_BACKGROUND_PRECONNECT_RUNNING,
    FETCH_BACKGROUND_PRECONNECT_CONNECTED,
    FETCH_BACKGROUND_PRECONNECT_FAILED
} FetchBackgroundPreconnectState;

typedef struct {
    uint16_t value_offset;
    uint16_t value_length;
} FetchBackgroundCookie;

typedef struct {
    atomic_int state;
    atomic_int cancel_requested;
    atomic_int discard_requested;
    atomic_uint received_body_bytes;
    atomic_uint generation;
    atomic_int chunk_state;
    atomic_uint chunk_bytes;
    atomic_int headers_state;
    int buffer_index;
    CURL *easy;
    struct curl_slist *headers;
    FetchRedirectUrlValidator validator;
    size_t maximum_bytes;
    size_t stream_chunk_target;
    size_t length;
    /* A streaming chunk's first byte in its buffer (background_chunk.h). */
    size_t chunk_offset;
    long timeout_ms;
    long connect_timeout_ms;
    uint64_t started_us;
    uint64_t deadline_us;
    uint64_t pause_started_us;
    uint64_t last_progress_us;
    unsigned redirects;
    uint32_t redirect_transition_hashes[FETCH_REDIRECT_LIMIT];
    uint8_t redirect_transition_count;
    bool redirect_loop_detected;
    bool streaming;
    bool single_hop;
    bool transfer_done;
    bool curl_paused;
    bool allow_http_errors;
    bool redirect_same_origin_only;
    bool body_enabled;
    bool identity_encoding;
    bool icy_status_line;
    bool raw_gzip_encoding;
    bool force_fresh_connection;
    bool tls12_session_resumption;
    /* FetchRequest.stall_abort_seconds and worker_timing
       (fetch_background_expiry). */
    long stall_abort_seconds;
    FetchWorkerTiming timing;
    FetchCacheMode cache_mode;
    bool send_low_client_hints;
    bool send_client_hints;
    bool suppress_high_client_hints;
    bool tls12_retry_attempted;
    bool response_headers_complete;
    /* The transport timing as the published headers arrived (name lookup,
       connect, TLS and first byte are final by then). Written before the
       headers-ready release and read only after taking them; the result's
       own timing is resampled at completion. */
    FetchTransportTiming header_timing;
    size_t total_length;
    size_t response_cookie_bytes;
    size_t response_cookie_count;
    /* Browser thread only, reset when the slot is claimed: the fields
       already handed over (the header take hands them first) and whether
       the chain's capacity cut them short. */
    size_t cookies_handed;
    bool cookies_truncated;
    long header_status;
    char initial_url[FETCH_BACKGROUND_URL_CAPACITY];
    char url[FETCH_BACKGROUND_URL_CAPACITY];
    char referer[FETCH_BACKGROUND_REFERER_CAPACITY];
    char method[FETCH_BACKGROUND_METHOD_CAPACITY];
    char body[FETCH_BACKGROUND_BODY_CAPACITY];
    size_t body_length;
    char content_type[FETCH_BACKGROUND_CONTENT_TYPE_CAPACITY];
    char extra_headers[FETCH_BACKGROUND_EXTRA_HEADERS_CAPACITY];
    /* Non-NULL when the request's body, Cookie or extra headers did not fit
       the inline field (FETCH_BACKGROUND_LARGE_*_LIMIT). Budget is
       single-owner, so only the browser thread allocates or frees these:
       when it claims the slot, when it moves a finished or queued slot to
       FREE, and at shutdown. A slot the worker frees after a discard keeps
       its copy until the next claim. */
    char *large_body;
    char *large_extra_headers;
    /* The whole "Cookie: ..." line, which the worker's stack cannot build. */
    char *large_cookie;
    /* The same for a scheduler hop's address of FETCH_BACKGROUND_URL_CAPACITY
       bytes or more (a redirect chain's long intermediate hop); `url` is
       then empty and nothing follows a redirect from it here. Read through
       fetch_background_slot_url(). */
    char *large_url;
    /* A navigation's scheduler hop keeps its response's Location here, room
       for TILEFINCH_URL_LONG_LIMIT bytes, instead of in `location`: the
       browser thread follows it and it may be several kilobytes. The
       browser thread allocates and frees it as the two above; the worker
       only writes into it while the transfer runs. */
    char *large_location;
    /* The current response has a Location field. Only its first is kept,
       as the header snapshot and the browser-thread path keep it, and an
       empty one still makes the response a redirect (the browser thread
       resolves it against the hop's address). */
    bool location_present;
    size_t redirect_drain_bytes;
    char cookie[FETCH_BACKGROUND_COOKIE_CAPACITY];
    char origin[FETCH_BACKGROUND_ORIGIN_CAPACITY];
    char accept[FETCH_BACKGROUND_ACCEPT_CAPACITY];
    char user_agent[FETCH_BACKGROUND_USER_AGENT_CAPACITY];
    char if_none_match[192];
    char if_modified_since[128];
    char client_hint_tokens[1024];
    char client_hint_origin[2048];
    char sec_fetch_dest[FETCH_BACKGROUND_FETCH_TOKEN_CAPACITY];
    char sec_fetch_mode[FETCH_BACKGROUND_FETCH_TOKEN_CAPACITY];
    char sec_fetch_site[FETCH_BACKGROUND_FETCH_TOKEN_CAPACITY];
    bool sec_fetch_user;
    bool upgrade_insecure_requests;
    FetchPrivateNetworkGuard private_network;
    char location[FETCH_BACKGROUND_URL_CAPACITY];
    char content_range[128];
    char content_type_response[128];
    char response_cookie_storage[FETCH_BACKGROUND_RESPONSE_COOKIE_BYTES];
    FetchBackgroundCookie response_cookies[FETCH_RESPONSE_COOKIE_CAPACITY];
    char curl_error[CURL_ERROR_SIZE];
    FetchBackgroundResult result;
} FetchBackgroundSlot;

static void fetch_background_slot_clear_location(FetchBackgroundSlot *slot)
{
    slot->location_present = false;
    slot->location[0] = '\0';
    if (slot->large_location != NULL) slot->large_location[0] = '\0';
}

/* Only the owner of PREPARING writes the descriptor. Classify the slot
   before fixed-capacity admission counts it, not at publication. */
static inline FetchBackgroundSlot *fetch_background_claim_slot(
    FetchBackgroundSlot *slots, FetchBackgroundLane lane, bool media_priority,
    bool streaming, FetchBackgroundEnqueueStatus *status)
{
    unsigned limit = fetch_background_admission_slot_limit(lane, media_priority);
    for (unsigned i = 0; i < limit; i++) {
        FetchBackgroundSlot *slot = &slots[i];
        int expected = FETCH_BACKGROUND_SLOT_FREE;
        if (!atomic_compare_exchange_strong_explicit(
                &slot->state, &expected, FETCH_BACKGROUND_SLOT_PREPARING,
                memory_order_acq_rel, memory_order_acquire)) continue;
        slot->streaming = streaming;
        return slot;
    }
    if (status) *status = FETCH_BACKGROUND_ENQUEUE_SATURATED;
    return NULL;
}

/* A refused preparation never issued an ID. Release payloads first. */
static inline uint64_t fetch_background_abort_claim(
    FetchBackgroundSlot *slot, FetchBackgroundEnqueueStatus *status,
    FetchBackgroundEnqueueStatus reason)
{
    atomic_store_explicit(&slot->state, FETCH_BACKGROUND_SLOT_FREE,
                          memory_order_release);
    if (status) *status = reason;
    return 0;
}

/* The caller has filled the request-specific fields. Reset both kinds of
   response before publishing: a fixed window can follow a paused stream. */
static inline uint32_t fetch_background_publish_slot(
    FetchBackgroundSlot *slot, const FetchRequest *request,
    size_t maximum_bytes, long timeout_ms, bool single_hop,
    size_t publication_bytes, uint64_t now)
{
    uint32_t generation = fetch_background_generation_next(
        atomic_load_explicit(
            &slot->generation, memory_order_relaxed));
    atomic_store_explicit(
        &slot->generation, generation, memory_order_release);
    slot->buffer_index = -1;
    bool streaming = slot->streaming;
    if (!streaming) {
        slot->if_none_match[0] = slot->if_modified_since[0] = '\0';
        slot->client_hint_origin[0] = slot->client_hint_tokens[0] = '\0';
    }
    slot->single_hop = single_hop;
    slot->cookies_handed = 0;
    slot->cookies_truncated = false;
    slot->transfer_done = false;
    slot->curl_paused = false;
    slot->pause_started_us = 0;
    slot->allow_http_errors = streaming && request->allow_http_errors;
    slot->redirect_same_origin_only = streaming && !single_hop;
    slot->body_enabled = streaming;
    slot->body_length = streaming ? request->body_length : 0;
    slot->identity_encoding = streaming && request->identity_encoding;
    slot->icy_status_line = request->icy_status_line;
    slot->raw_gzip_encoding = streaming && request->raw_gzip_encoding;
    slot->force_fresh_connection = request->force_fresh_connection;
    slot->tls12_session_resumption = request->tls12_session_resumption;
    slot->stall_abort_seconds = request->stall_abort_seconds;
    slot->timing = streaming ? request->worker_timing : FETCH_WORKER_TIMING_DEFAULT;
    slot->cache_mode = streaming ? request->cache_mode : FETCH_CACHE_DEFAULT;
    slot->send_low_client_hints = streaming && request->send_low_client_hints;
    slot->send_client_hints = streaming && request->send_client_hints;
    slot->suppress_high_client_hints = false;
    slot->sec_fetch_user = streaming && request->sec_fetch_user;
    slot->upgrade_insecure_requests = streaming && request->upgrade_insecure_requests;
    slot->private_network.required = request->block_private_network;
    slot->private_network.blocked = false;
    slot->validator = request->redirect_url_validator;
    slot->maximum_bytes = maximum_bytes;
    slot->stream_chunk_target = streaming
        ? fetch_background_stream_publication_target(publication_bytes, maximum_bytes)
        : 0;
    slot->timeout_ms = timeout_ms;
    slot->connect_timeout_ms = request->connect_timeout_ms;
    slot->started_us = now;
    slot->last_progress_us = slot->started_us;
    uint64_t duration = (uint64_t) timeout_ms * UINT64_C(1000);
    slot->deadline_us = duration > UINT64_MAX - slot->started_us
        ? UINT64_MAX : slot->started_us + duration;
    slot->redirects = 0;
    slot->redirect_drain_bytes = 0;
    slot->redirect_transition_count = 0u;
    slot->redirect_loop_detected = false;
    slot->tls12_retry_attempted = false;
    slot->response_cookie_count = 0;
    slot->response_cookie_bytes = 0;
    slot->header_status = 0;
    slot->response_headers_complete = false;
    slot->length = 0;
    slot->chunk_offset = 0;
    slot->total_length = 0;
    fetch_background_slot_clear_location(slot);
    slot->content_range[0] = '\0';
    slot->content_type_response[0] = '\0';
    slot->curl_error[0] = '\0';
    memset(&slot->result, 0, sizeof(slot->result));
    atomic_store_explicit(
        &slot->cancel_requested, 0, memory_order_release);
    atomic_store_explicit(
        &slot->discard_requested, 0, memory_order_release);
    atomic_store_explicit(
        &slot->received_body_bytes, 0u, memory_order_release);
    atomic_store_explicit(
        &slot->chunk_state, FETCH_BACKGROUND_CHUNK_EMPTY,
        memory_order_release);
    atomic_store_explicit(
        &slot->chunk_bytes, 0u, memory_order_release);
    atomic_store_explicit(
        &slot->headers_state, FETCH_BACKGROUND_HEADERS_EMPTY,
        memory_order_release);
    atomic_store_explicit(
        &slot->state, FETCH_BACKGROUND_SLOT_QUEUED,
        memory_order_release);
    return generation;
}

#endif

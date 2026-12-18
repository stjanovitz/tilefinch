#ifdef TILEFINCH_PSP_VALIDATION_LOG
/* Validation EBOOT only (src/psp_transport_probe.c); absent elsewhere. */
extern void psp_transport_probe_tls_sessions(char *output, size_t size)
    __attribute__((weak));
#endif

/*
 * PSP transport worker.
 *
 * FetchScheduler deliberately remains a browser-thread object: its response
 * callbacks allocate from, and its completion path mutates, the intrusive
 * page Budget ledger.  Moving only curl_multi_perform to a thread would race
 * that ledger and the scheduler itself.  This lower lane instead deep-copies
 * the small immutable request shape into six fixed descriptors. Streaming
 * requests grow a pool of up to six 64 KiB buffers as concurrency requires;
 * two 256 KiB fixed-response media buffers are likewise allocated lazily on
 * the owning thread. The worker
 * touches curl, atomics and those buffers only -- never Budget, DOM, UI,
 * profile state, logging or the filesystem.
 */

#define FETCH_BACKGROUND_URL_CAPACITY 4160u
#define FETCH_BACKGROUND_REFERER_CAPACITY 2048u
#define FETCH_BACKGROUND_BODY_CAPACITY 8192u
#define FETCH_BACKGROUND_EXTRA_HEADERS_CAPACITY 2048u
#define FETCH_BACKGROUND_COOKIE_CAPACITY BROWSER_COOKIE_HEADER_CAPACITY
#define FETCH_BACKGROUND_ORIGIN_CAPACITY 2048u
#define FETCH_BACKGROUND_ACCEPT_CAPACITY 512u
#define FETCH_BACKGROUND_USER_AGENT_CAPACITY 512u
#define FETCH_BACKGROUND_CONTENT_TYPE_CAPACITY \
    (FETCH_REQUEST_CONTENT_TYPE_MAX + 1u)
#define FETCH_BACKGROUND_METHOD_CAPACITY 16u
#define FETCH_BACKGROUND_FETCH_TOKEN_CAPACITY 64u
/* A body or extra-header block too large for the slot's inline field goes
   to a Budget copy of its exact size, up to what fetch_request_validate()
   admits, so a valid page request never needs the browser-thread curl
   path (scheduler.inc) on the PSP. */
#define FETCH_BACKGROUND_LARGE_BODY_LIMIT FETCH_REQUEST_BODY_LIMIT
#define FETCH_BACKGROUND_LARGE_EXTRA_HEADERS_LIMIT FETCH_EXTRA_HEADERS_MAX

#include "background_chunk.h"
#include "background_slot_policy.h"

bool fetch_background_transport_stream_shape_supported(
    const char *url, const FetchRequest *request,
    size_t maximum_bytes, long timeout_ms, bool single_hop)
{
    const char *method = request == NULL || request->method == NULL
        ? "GET" : request->method;
#define FETCH_BACKGROUND_FIELD_FITS(value, capacity) \
    ((value) == NULL || strlen(value) < (capacity))
    bool supported = url != NULL && request != NULL && maximum_bytes != 0
        && maximum_bytes <= UINT_MAX && timeout_ms > 0
        && fetch_request_validate(request, NULL)
        && strlen(method) < FETCH_BACKGROUND_METHOD_CAPACITY
        && (single_hop || strcasecmp(method, "GET") == 0
            || strcasecmp(method, "POST") == 0)
        && request->body_length <= FETCH_BACKGROUND_LARGE_BODY_LIMIT
        && (request->body_length == 0 || request->body != NULL)
        && (single_hop
            || (request->redirect_url_validator != NULL
                && request->redirect_url_validator(url)
                && request->redirect_same_origin_only))
        && !request->enforce_cors
        && request->page_context == NULL
        && request->content_security_policy == NULL
        && request->content_blocker == NULL
        && request->cookie_session == NULL
        && request->cookie_context == NULL
        /* A scheduler hop may be a redirect chain's long intermediate
           address (TILEFINCH_URL_LONG_LIMIT): the slot keeps it in a
           budget block (large_url). */
        && FETCH_BACKGROUND_FIELD_FITS(
               url, single_hop ? TILEFINCH_URL_LONG_LIMIT
                               : FETCH_BACKGROUND_URL_CAPACITY)
        && FETCH_BACKGROUND_FIELD_FITS(
               request->content_type,
               FETCH_BACKGROUND_CONTENT_TYPE_CAPACITY)
        && FETCH_BACKGROUND_FIELD_FITS(
               request->extra_headers,
               FETCH_BACKGROUND_LARGE_EXTRA_HEADERS_LIMIT + 1u)
        && FETCH_BACKGROUND_FIELD_FITS(
               request->cookie, FETCH_BACKGROUND_COOKIE_CAPACITY)
        && FETCH_BACKGROUND_FIELD_FITS(
               request->referer, FETCH_BACKGROUND_REFERER_CAPACITY)
        && FETCH_BACKGROUND_FIELD_FITS(
               request->origin, FETCH_BACKGROUND_ORIGIN_CAPACITY)
        && FETCH_BACKGROUND_FIELD_FITS(
               request->accept, FETCH_BACKGROUND_ACCEPT_CAPACITY)
        && FETCH_BACKGROUND_FIELD_FITS(
               request->user_agent,
               FETCH_BACKGROUND_USER_AGENT_CAPACITY)
        && FETCH_BACKGROUND_FIELD_FITS(request->if_none_match, 192u)
        && FETCH_BACKGROUND_FIELD_FITS(request->if_modified_since, 128u)
        && FETCH_BACKGROUND_FIELD_FITS(request->client_hint_tokens, 1024u)
        && FETCH_BACKGROUND_FIELD_FITS(request->client_hint_origin, 2048u)
        && FETCH_BACKGROUND_FIELD_FITS(
               request->sec_fetch_dest,
               FETCH_BACKGROUND_FETCH_TOKEN_CAPACITY)
        && FETCH_BACKGROUND_FIELD_FITS(
               request->sec_fetch_mode,
               FETCH_BACKGROUND_FETCH_TOKEN_CAPACITY)
        && FETCH_BACKGROUND_FIELD_FITS(
               request->sec_fetch_site,
               FETCH_BACKGROUND_FETCH_TOKEN_CAPACITY);
#undef FETCH_BACKGROUND_FIELD_FITS
    return supported;
}

#if defined(TILEFINCH_PSP_OWNED_TRANSPORT)
#include "fetch/psp_background_transport.inc"
#else

bool fetch_background_transport_available(void)
{
    FETCH_REPLAY_LANE_ROUTE(fetch_replay_lane_active(), true);
    return false;
}
void fetch_background_transport_cooperate(uint64_t now_us) { (void) now_us; }
bool fetch_background_transport_initialize(Budget *budget)
{
    FETCH_REPLAY_LANE_ROUTE(fetch_replay_lane_active(),
        fetch_replay_lane_initialize());
    (void) budget;
    return false;
}
bool fetch_background_transport_take_fetch_result_consumed(
    uint64_t request_id, Budget *budget, FetchResult *result,
    size_t consumed_body_bytes)
{
    FETCH_REPLAY_LANE_ROUTE(fetch_replay_lane_owns(request_id),
        fetch_replay_lane_take_fetch_result(request_id, budget, result,
                                            consumed_body_bytes));
    (void) request_id; (void) budget; (void) result;
    (void) consumed_body_bytes;
    return false;
}
bool fetch_background_transport_take_media_result_consumed(
    uint64_t request_id, FetchBackgroundMediaResponse *result,
    size_t consumed_body_bytes)
{
    FETCH_REPLAY_LANE_ROUTE(fetch_replay_lane_owns(request_id),
        fetch_replay_lane_take_media_result(request_id, result,
                                            consumed_body_bytes));
    (void) request_id; (void) result; (void) consumed_body_bytes;
    return false;
}
bool fetch_background_transport_take_media(
    uint64_t request_id, unsigned char *destination,
    size_t capacity, FetchBackgroundMediaResponse *result)
{
    FETCH_REPLAY_LANE_ROUTE(fetch_replay_lane_owns(request_id),
        fetch_replay_lane_take_media(request_id, destination, capacity,
                                     result));
    (void) request_id; (void) destination; (void) capacity; (void) result;
    return false;
}
uint64_t fetch_background_transport_enqueue(
    const char *url, const FetchRequest *request,
    size_t maximum_bytes, long timeout_ms)
{
    FETCH_REPLAY_LANE_ROUTE(fetch_replay_lane_active(),
        fetch_replay_lane_enqueue(url, request, maximum_bytes, timeout_ms,
                                  false, false, 0, FETCH_BACKGROUND_LANE_ORDINARY, NULL));
    (void) url; (void) request; (void) maximum_bytes; (void) timeout_ms;
    return 0;
}
uint64_t fetch_background_transport_enqueue_stream(
    const char *url, const FetchRequest *request,
    size_t maximum_bytes, long timeout_ms)
{
    FETCH_REPLAY_LANE_ROUTE(fetch_replay_lane_active(),
        fetch_replay_lane_enqueue(url, request, maximum_bytes, timeout_ms,
                                  true, false, 0, FETCH_BACKGROUND_LANE_ORDINARY, NULL));
    (void) url; (void) request; (void) maximum_bytes; (void) timeout_ms;
    return 0;
}
uint64_t fetch_background_transport_enqueue_media_stream_diagnosed(
    const char *url, const FetchRequest *request,
    size_t maximum_bytes, long timeout_ms,
    FetchBackgroundEnqueueStatus *status)
{
    FETCH_REPLAY_LANE_ROUTE(fetch_replay_lane_active(),
        fetch_replay_lane_enqueue(url, request, maximum_bytes, timeout_ms,
                                  true, false, 0, FETCH_BACKGROUND_LANE_MEDIA, status));
    (void) url; (void) request; (void) maximum_bytes; (void) timeout_ms;
    if (status != NULL) *status = FETCH_BACKGROUND_ENQUEUE_UNAVAILABLE;
    return 0;
}
uint64_t fetch_background_transport_enqueue_stream_sized(
    const char *url, const FetchRequest *request,
    size_t maximum_bytes, long timeout_ms, size_t publication_bytes)
{
    FETCH_REPLAY_LANE_ROUTE(fetch_replay_lane_active(),
        fetch_replay_lane_enqueue(url, request, maximum_bytes, timeout_ms,
                                  true, false, publication_bytes, FETCH_BACKGROUND_LANE_ORDINARY, NULL));
    (void) url; (void) request; (void) maximum_bytes; (void) timeout_ms;
    (void) publication_bytes;
    return 0;
}
uint64_t fetch_background_transport_enqueue_media_stream_sized_diagnosed(
    const char *url, const FetchRequest *request,
    size_t maximum_bytes, long timeout_ms, size_t publication_bytes,
    FetchBackgroundEnqueueStatus *status)
{
    FETCH_REPLAY_LANE_ROUTE(fetch_replay_lane_active(),
        fetch_replay_lane_enqueue(url, request, maximum_bytes, timeout_ms,
                                  true, false, publication_bytes, FETCH_BACKGROUND_LANE_MEDIA, status));
    (void) url; (void) request; (void) maximum_bytes; (void) timeout_ms;
    (void) publication_bytes;
    if (status != NULL) *status = FETCH_BACKGROUND_ENQUEUE_UNAVAILABLE;
    return 0;
}
uint64_t fetch_background_transport_enqueue_media_diagnosed(
    const char *url, const FetchRequest *request,
    size_t maximum_bytes, long timeout_ms,
    FetchBackgroundEnqueueStatus *status)
{
    FETCH_REPLAY_LANE_ROUTE(fetch_replay_lane_active(),
        fetch_replay_lane_enqueue(url, request, maximum_bytes, timeout_ms,
                                  false, false, 0, FETCH_BACKGROUND_LANE_MEDIA, status));
    (void) url; (void) request; (void) maximum_bytes; (void) timeout_ms;
    if (status != NULL) *status = FETCH_BACKGROUND_ENQUEUE_UNAVAILABLE;
    return 0;
}
uint64_t fetch_background_transport_enqueue_hop_stream(
    const char *url, const FetchRequest *request,
    size_t maximum_bytes, long timeout_ms,
    FetchBackgroundEnqueueStatus *status)
{
    FETCH_REPLAY_LANE_ROUTE(fetch_replay_lane_active(),
        fetch_replay_lane_enqueue(url, request, maximum_bytes, timeout_ms,
                                  true, true, 0, FETCH_BACKGROUND_LANE_ORDINARY, status));
    (void) url; (void) request; (void) maximum_bytes; (void) timeout_ms;
    if (status != NULL) *status = FETCH_BACKGROUND_ENQUEUE_UNAVAILABLE;
    return 0;
}
uint64_t fetch_background_transport_enqueue_blocking_hop_stream(
    const char *url, const FetchRequest *request,
    size_t maximum_bytes, long timeout_ms,
    FetchBackgroundEnqueueStatus *status)
{
    FETCH_REPLAY_LANE_ROUTE(fetch_replay_lane_active(),
        fetch_replay_lane_enqueue(url, request, maximum_bytes, timeout_ms,
                                  true, true, 0,
                                  FETCH_BACKGROUND_LANE_BLOCKING, status));
    (void) url; (void) request; (void) maximum_bytes; (void) timeout_ms;
    if (status != NULL) *status = FETCH_BACKGROUND_ENQUEUE_UNAVAILABLE;
    return 0;
}
uint64_t fetch_background_transport_enqueue_media_hop_stream_sized_diagnosed(
    const char *url, const FetchRequest *request,
    size_t maximum_bytes, long timeout_ms, size_t publication_bytes,
    FetchBackgroundEnqueueStatus *status)
{
    FETCH_REPLAY_LANE_ROUTE(fetch_replay_lane_active(),
        fetch_replay_lane_enqueue(url, request, maximum_bytes, timeout_ms,
                                  true, true, publication_bytes, FETCH_BACKGROUND_LANE_MEDIA, status));
    (void) url; (void) request; (void) maximum_bytes; (void) timeout_ms;
    (void) publication_bytes;
    if (status != NULL) *status = FETCH_BACKGROUND_ENQUEUE_UNAVAILABLE;
    return 0;
}
bool fetch_background_transport_hop_supported(
    const char *url, const FetchRequest *request,
    size_t maximum_bytes, long timeout_ms)
{
    FETCH_REPLAY_LANE_ROUTE(fetch_replay_lane_active(), true);
    (void) url; (void) request; (void) maximum_bytes; (void) timeout_ms;
    return false;
}
bool fetch_background_transport_progress(
    uint64_t request_id, FetchBackgroundProgress *progress)
{
    FETCH_REPLAY_LANE_ROUTE(fetch_replay_lane_owns(request_id),
        fetch_replay_lane_progress(request_id, progress));
    (void) request_id; (void) progress;
    return false;
}
bool fetch_background_transport_metrics(
    FetchBackgroundTransportMetrics *metrics)
{
    (void) metrics;
    return false;
}
bool fetch_background_transport_take_headers_with_cookies(
    uint64_t request_id, Budget *budget, FetchResult *metadata,
    FetchBackgroundCookieHandoff *cookies)
{
    FETCH_REPLAY_LANE_ROUTE(fetch_replay_lane_owns(request_id),
        fetch_replay_lane_take_headers_with_cookies(
            request_id, budget, metadata, cookies));
    (void) request_id; (void) budget; (void) metadata;
    if (cookies != NULL) *cookies = FETCH_BACKGROUND_COOKIES_HANDED;
    return false;
}
bool fetch_background_transport_take_headers(
    uint64_t request_id, FetchResult *metadata)
{
    return fetch_background_transport_take_headers_with_cookies(
        request_id, NULL, metadata, NULL);
}
bool fetch_background_transport_response_location(
    uint64_t request_id, const char **location)
{
    if (location != NULL) *location = NULL;
    FETCH_REPLAY_LANE_ROUTE(fetch_replay_lane_owns(request_id),
        fetch_replay_lane_response_location(request_id, location));
    return false;
}
bool fetch_background_transport_take_media_headers(
    uint64_t request_id, FetchBackgroundMediaResponse *metadata)
{
    FETCH_REPLAY_LANE_ROUTE(fetch_replay_lane_owns(request_id),
        fetch_replay_lane_take_media_headers(request_id, metadata));
    (void) request_id; (void) metadata;
    return false;
}
bool fetch_background_transport_take_chunk(
    uint64_t request_id, unsigned char *destination,
    size_t capacity, size_t *length)
{
    FETCH_REPLAY_LANE_ROUTE(fetch_replay_lane_owns(request_id),
        fetch_replay_lane_take_chunk(request_id, destination, capacity,
                                     length));
    (void) request_id; (void) destination; (void) capacity; (void) length;
    return false;
}
bool fetch_background_transport_take_fetch_result(
    uint64_t request_id, Budget *budget, FetchResult *result)
{
    FETCH_REPLAY_LANE_ROUTE(fetch_replay_lane_owns(request_id),
        fetch_replay_lane_take_fetch_result(
            request_id, budget, result,
            result == NULL ? 0 : result->length));
    (void) request_id; (void) budget; (void) result;
    return false;
}
bool fetch_background_transport_cancel(
    uint64_t request_id, const char *reason)
{
    FETCH_REPLAY_LANE_ROUTE(fetch_replay_lane_owns(request_id),
        fetch_replay_lane_cancel(request_id));
    (void) request_id; (void) reason;
    return false;
}
void fetch_background_transport_wait(unsigned milliseconds)
{
    (void) milliseconds;
}
size_t fetch_background_transport_active_operations(void)
{
    FETCH_REPLAY_LANE_ROUTE(fetch_replay_lane_active(),
        fetch_replay_lane_operations());
    return 0;
}
void fetch_background_transport_request_quiesce(void)
{
#ifndef TILEFINCH_NO_FETCH_TRACE
    fetch_replay_lane_cancel_all();
#endif
}
bool fetch_background_transport_is_quiesced(void)
{
    FETCH_REPLAY_LANE_ROUTE(fetch_replay_lane_active(),
                            fetch_replay_lane_operations() == 0);
    return true;
}
bool fetch_background_transport_take_network_regression_hint(void)
{
    return false;
}
void fetch_background_transport_set_admission(bool open) { (void) open; }
void fetch_background_transport_set_media_priority(bool active)
{
    (void) active;
}
bool fetch_background_transport_quiesce(unsigned timeout_ms)
{
#ifndef TILEFINCH_NO_FETCH_TRACE
    fetch_replay_lane_cancel_all();
#endif
    (void) timeout_ms;
    return true;
}
bool fetch_background_transport_shutdown(unsigned timeout_ms)
{
#ifndef TILEFINCH_NO_FETCH_TRACE
    fetch_replay_lane_cancel_all();
#endif
    (void) timeout_ms;
    return true;
}
uint64_t fetch_background_websocket_open(
    Budget *budget, const char *url, const FetchRequest *request,
    const char *protocols, long timeout_ms)
{
    (void) budget; (void) url; (void) request; (void) protocols;
    (void) timeout_ms;
    return 0;
}
bool fetch_background_websocket_send(
    uint64_t socket_id, const unsigned char *data, size_t length,
    bool binary)
{
    (void) socket_id; (void) data; (void) length; (void) binary;
    return false;
}
bool fetch_background_websocket_close(
    uint64_t socket_id, uint16_t code, const char *reason)
{
    (void) socket_id; (void) code; (void) reason;
    return false;
}
bool fetch_background_websocket_cancel(uint64_t socket_id)
{
    (void) socket_id;
    return false;
}

bool fetch_background_websocket_abort(uint64_t socket_id)
{
    (void) socket_id;
    return false;
}
bool fetch_background_websocket_take_event(
    uint64_t socket_id, unsigned char *data, size_t capacity,
    FetchWebSocketEvent *event)
{
    (void) socket_id; (void) data; (void) capacity; (void) event;
    return false;
}
static bool fetch_background_preconnect_begin(
    Budget *budget, const char *origin, long timeout_ms)
{
    (void) budget; (void) origin; (void) timeout_ms;
    return false;
}
static bool fetch_background_preconnect_poll(
    bool *complete, bool *success)
{
    (void) complete; (void) success;
    return false;
}
static void fetch_background_preconnect_retire(void) {}

#endif

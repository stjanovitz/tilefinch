/* Private to the fetch transport: declarations shared by src/fetch.c and
   the units under src/fetch/. Nothing outside the transport includes it;
   the public contract is tilefinch/fetch.h.

   The transport's translation units:
     src/fetch.c               the CA bundle, transport and TLS versions,
                               handshake counters, result capture
                               (result.inc)
     fetch_policy.c            request validation and admission: headers,
                               private-network, mixed-content and blocker
                               checks (request_authority.inc,
                               security_metadata.inc)
     fetch_response_stream.c   response bodies and headers as they arrive:
                               delivery, decoding, CORS and referrer policy
     fetch_trace_capture.c     recording a response into an HTTP trace and
                               the trace session (trace_session.inc,
                               trace_disabled.inc)
     fetch_trace_replay.c      serving a request from a recorded trace
                               (trace_media_lane.inc)
     fetch_transfer.c          the transfer itself: transport.inc,
                               scheduler.inc, background_transport.inc,
                               preconnect.inc, the TLS session store and
                               redirect hops
     fetch_probes.c            validation builds only: the bodies of the
                               transport's probes (src/tf_probe.h) */
#ifndef TILEFINCH_FETCH_INTERNAL_H
#define TILEFINCH_FETCH_INTERNAL_H

#include "tilefinch/fetch.h"
#include "tilefinch/content_blocker.h"
#include "tilefinch/content_security_policy.h"
#include "tilefinch/diagnostics.h"
#include "tilefinch/fetch_fault.h"
#include "tilefinch/platform.h"
#include "tilefinch/session.h"
#include "tilefinch/sha256.h"
#include "tilefinch/tls_session_store.h"
#include "tilefinch/url.h"
#include "tilefinch/work_ledger.h"

#include <curl/curl.h>
#ifdef TILEFINCH_HAVE_BOUNDED_WOFF2
#include <brotli/decode.h>
#endif

#include "fetch_redirect_abort.h"
#include "diagnostic_trace.h"
#include "fetch/fetch_probes.h"

/* The explicit legacy PSP escape hatch still ships libcurl 7.64. Map the
   post-7.85 string-list protocol options and 7.66's curl_multi_poll onto
   their older equivalents without weakening the project-owned default. */
#if LIBCURL_VERSION_NUM < 0x075500 /* 7.85.0 */
#define TILEFINCH_CURL_PROTOCOLS_OPT CURLOPT_PROTOCOLS
#define TILEFINCH_CURL_REDIR_PROTOCOLS_OPT CURLOPT_REDIR_PROTOCOLS
#define TILEFINCH_CURL_HTTP_PROTOCOLS \
    ((long) (CURLPROTO_HTTP | CURLPROTO_HTTPS))
#else
#define TILEFINCH_CURL_PROTOCOLS_OPT CURLOPT_PROTOCOLS_STR
#define TILEFINCH_CURL_REDIR_PROTOCOLS_OPT CURLOPT_REDIR_PROTOCOLS_STR
#define TILEFINCH_CURL_HTTP_PROTOCOLS "http,https"
#endif
#if LIBCURL_VERSION_NUM < 0x074200 /* 7.66.0 */
#define TILEFINCH_CURL_MULTI_POLL curl_multi_wait
#else
#define TILEFINCH_CURL_MULTI_POLL curl_multi_poll
#endif
/* Every curl_multi_perform and curl_multi_poll of the transport goes
   through these two (the macros below), so that a validation build can
   time each call (tf_probe_fetch_multi_begin). The linker cannot do it by
   wrapping the curl symbols: the owned curl is built as LTO objects, and a
   call to a function defined in one is bound before --wrap applies.
   Outside validation builds each is the bare curl call. */
static inline CURLMcode fetch_multi_perform(CURLM *multi, int *running)
{
    TF_PROBE_LOCAL(bool, window);
    TF_PROBE(fetch_multi_begin(&window));
    CURLMcode code = curl_multi_perform(multi, running);
    TF_PROBE(fetch_multi_end(window, false));
    return code;
}

static inline CURLMcode fetch_multi_poll(CURLM *multi,
                                         struct curl_waitfd *extra,
                                         unsigned int extra_count,
                                         int timeout_ms, int *numfds)
{
    TF_PROBE_LOCAL(bool, window);
    TF_PROBE(fetch_multi_begin(&window));
    CURLMcode code = TILEFINCH_CURL_MULTI_POLL(multi, extra, extra_count,
                                               timeout_ms, numfds);
    TF_PROBE(fetch_multi_end(window, true));
    return code;
}
#define curl_multi_perform(multi, running) \
    fetch_multi_perform((multi), (running))
#define curl_multi_poll(multi, extra, count, timeout, numfds) \
    fetch_multi_poll((multi), (extra), (count), (timeout), (numfds))
/* CURLOPT_CAINFO_BLOB arrived in 7.77.0. The owned PSP transport (8.21) and
   modern host libcurl have it and want it (see the fetch_ca_blob_* note); the
   legacy PSP escape hatch still on 7.64 falls back to a CAINFO path. */
#if LIBCURL_VERSION_NUM >= 0x074D00 /* 7.77.0 */
#define TILEFINCH_FETCH_CA_BLOB 1
#endif

#if defined(TILEFINCH_CURL_IMPERSONATE)
extern CURLcode curl_easy_impersonate(CURL *handle, const char *target,
                                      int default_headers);
#endif
#if defined(TILEFINCH_PSP_OWNED_TRANSPORT)
#include <curl/websockets.h>
/* The project-owned PSP transport links Mbed TLS directly, so the negotiated
   protocol version and the ClientHello preference lists are reachable through
   libcurl's documented mbedTLS seams without patching either dependency. */
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
/* Validation only: the resumption probe below wraps the verify callback
   libcurl stores in the configuration's private fields. */
#define MBEDTLS_ALLOW_PRIVATE_ACCESS
#endif
#include <mbedtls/ssl.h>
#include <mbedtls/version.h>
#include <mbedtls/x509.h>
_Static_assert(MBEDTLS_X509_BADCERT_EXPIRED == TILEFINCH_TLS_VERIFY_EXPIRED,
               "TLS expired flag must match the linked Mbed TLS ABI");
_Static_assert(MBEDTLS_X509_BADCERT_CN_MISMATCH
                   == TILEFINCH_TLS_VERIFY_HOSTNAME,
               "TLS hostname flag must match the linked Mbed TLS ABI");
_Static_assert(MBEDTLS_X509_BADCERT_NOT_TRUSTED
                   == TILEFINCH_TLS_VERIFY_NOT_TRUSTED,
               "TLS trust flag must match the linked Mbed TLS ABI");
_Static_assert(MBEDTLS_X509_BADCERT_FUTURE == TILEFINCH_TLS_VERIFY_FUTURE,
               "TLS future flag must match the linked Mbed TLS ABI");
_Static_assert(MBEDTLS_X509_BADCERT_BAD_MD == TILEFINCH_TLS_VERIFY_BAD_MD,
               "TLS digest flag must match the linked Mbed TLS ABI");
_Static_assert(MBEDTLS_X509_BADCERT_BAD_PK == TILEFINCH_TLS_VERIFY_BAD_PK,
               "TLS key-type flag must match the linked Mbed TLS ABI");
_Static_assert(MBEDTLS_X509_BADCERT_BAD_KEY == TILEFINCH_TLS_VERIFY_BAD_KEY,
               "TLS key flag must match the linked Mbed TLS ABI");
#endif
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <time.h>

#if defined(__PSP__)
#include "tilefinch/psp_threads.h"
#include <pspiofilemgr.h>
#endif

#if defined(TILEFINCH_PSP_OWNED_TRANSPORT)
#include <pspkernel.h>

#include "tilefinch/psp_log.h"
#include "psp_thread_contract.h"
#endif

#define budget_malloc(b, s) budget_malloc_category((b), BUDGET_CATEGORY_RESOURCE, (s))
#define budget_calloc(b, n, s) budget_calloc_category((b), BUDGET_CATEGORY_RESOURCE, (n), (s))
#define budget_realloc(b, p, s) budget_realloc_category((b), BUDGET_CATEGORY_RESOURCE, (p), (s))

/* What a request's own headers may hold in all, and one of them with its
   name (a bearer token). Copies are allocated to the size in use. */
#define FETCH_EXTRA_HEADERS_MAX (32u * 1024u)
#define FETCH_EXTRA_HEADER_LINE_MAX (16u * 1024u)
/* A trace record's line: of extra headers it holds names and lengths. */
#define FETCH_TRACE_LINE_MAX 8192
/* The longest Content-Type fetch_request_validate() admits. The scheduler's
   copy and the PSP worker slot hold the same, so a valid request never
   fails on the worker over its type. */
#define FETCH_REQUEST_CONTENT_TYPE_MAX 255u
#define FETCH_TRACE_PATH_CAPACITY 4096
#define FETCH_REDIRECT_LIMIT 8u
#define FETCH_REDIRECT_LIMIT_ERROR "response exceeded the eight-hop redirect limit"
#define FETCH_LONG_DOCUMENT_ERROR \
    "redirect chain ended on an address longer than a document may have"
/* The pool is process-global because libcurl's allocator hooks are global.
   A streaming navigation and the document resource scheduler deliberately
   overlap, so sizing this for only one four-request scheduler causes valid
   transfers to fail inside nghttp2 before the browser budget is pressured.
   One MiB covers the bounded navigation + resource overlap while remaining
   a fixed, fully accounted reservation on the 32 MiB target. */
#define FETCH_CURL_CONCURRENT_POOL_BYTES (1024u * 1024u)

#include "tilefinch/site_identity.h"
#include "tilefinch_test_faults.h"
#include "tilefinch/user_agent.h"
#include "fnv1a.h"
#include "fetch/background_slot_policy.h"

#ifdef TILEFINCH_LIBRARY
#include "host_scope.h"
#define HOST_HTTP (tilefinch_host_scope->http.open != NULL)
#else
#define HOST_HTTP false
#endif

#if defined(TILEFINCH_HOST_VIEWS) && !defined(TILEFINCH_PSP_OWNED_TRANSPORT)
#include "host_scope.h"
/* Each host owner has separate handles, session caches and connections.
   libcurl's allocator, including calls on resolver threads, is process-wide. */
#define TILEFINCH_COOPERATIVE_CURL 1
#define fetch_curl_budget (tilefinch_host_scope->transport)
#define curl_global_users (tilefinch_host_scope->transport_users)
#define curl_shared_state (tilefinch_host_scope->share)
#else
/* The transport's libcurl reference count keeps its historical source name
   (the CA bundle code tests/test_psp_sdk_contracts.py compiles uses it). */
#define curl_global_users fetch_curl_global_users
extern Budget *fetch_curl_budget;
extern size_t curl_global_users;
#endif

typedef struct FetchHopState FetchHopState;
/* Replay-only identifier rewrite for a served record (fetch_trace_replay.c). */
typedef struct TraceReplayRekey TraceReplayRekey;

typedef struct {
    FetchResult *result;
    size_t maximum_bytes;
    bool limit_exceeded;
    bool allocation_failed;
    FetchCancelCallback cancel;
    void *cancel_opaque;
    bool cancelled;
    const FetchStreamOptions *stream;
    FetchStreamMetrics *metrics;
    size_t delivered;
    bool consumer_failed;
    bool headers_delivered;
    CURL *easy;
    FILE *capture_body;
    char *capture_body_path;
    size_t capture_sequence;
    bool has_capture_sequence;
    bool capture_failed;
    bool cookie_header_rejected;
    bool response_cookies_truncated;
    bool client_hint_header_rejected;
    bool redirect_callback_aborted;
    /* This redirect's body is read and discarded rather than aborted
       (fetch_http2_abort_unsafe), and how much of it has been read. */
    bool redirect_drain;
    size_t redirect_drained_bytes;
#if !defined(__PSP__)
    /* Host libcurl older than 8.22 only (fetch_libcurl_breaks_http2_aborts):
       this transfer rejects an HTTP error status itself, in place of
       CURLOPT_FAILONERROR, and has rejected this response's; a callback's
       abort waits for the progress callback (fetch_http2_abort_unsafe). */
    bool fail_on_http_error;
    bool http_error_rejected;
    bool abort_deferred;
#endif
    size_t response_cookie_start;
    bool has_response_location;
    bool redirect_response;
    /* Host-only trace acquisition returns a redirect as the terminal
       response. Zero preserves normal browser redirect following. */
    bool single_hop;
    bool interim_response;
    FetchCredentialPolicy credentials;
    const char *credential_origin;
    bool credentials_tainted;
    FetchHopState *hop;
    bool cors_rejected;
    bool diagnostic_mobile_safari;
    /* Scheduler-only cooperative delivery state.  Synchronous fetches leave
       pump_quota_enabled false and retain their historical behavior. */
    bool pump_quota_enabled;
    size_t *pump_bytes_remaining;
    size_t *pump_callbacks_remaining;
    FetchPumpMetrics *pump_metrics;
    unsigned char *pending;
    size_t pending_offset;
    size_t pending_length;
    size_t accepted;
    /* A body taken as it arrives (fetch_scheduler_partial_result): the bytes
       consumed, whether unread ones hold the transport back, and whether
       libcurl is paused for them. */
    size_t consumed;
    bool consumer_paced;
    bool receive_paused;
    bool defer_replay_body;
    FILE *deferred_replay_body;
    size_t deferred_replay_length;
    uint64_t replay_body_hash;
    uint64_t replay_expected_body_hash;
    bool replay_body_hash_required;
    /* The deferred body's caller hashes it as it reads it (the media replay
       lane), so the open checks only the stored length: hashing the whole
       body first read every segment twice over host0, on the browser
       thread, at every segment boundary. */
    bool replay_verify_on_delivery;
    /* The deferred body is a recorded response that stopped at its byte
       cap: the scheduler delivers the recorded prefix and then completes
       the request as the live transport did, a quota failure that still
       holds the bytes received. */
    bool replay_limit_truncated;
    /* The deferred body is a byte window of a larger stored body (a Range
       request answered from it): it ends before the file does. */
    bool replay_body_sliced;
    /* Deferred replay body rewrite, owned by the scheduler item. */
    TraceReplayRekey *replay_rekey;
#ifdef TILEFINCH_HAVE_BOUNDED_WOFF2
    /* Bounded Brotli content-decoding fallback when libcurl lacks native br
       support and an origin responds with Content-Encoding: br anyway. */
    bool response_encoding_brotli;
    bool response_encoding_other;
    bool decode_brotli;
    bool brotli_retry_attempted;
    bool brotli_decode_failed;
    BrotliDecoderState *brotli_decoder;
#endif
} WriteContext;

/*
 * Handshake attribution (docs/engineering/PSP_TRANSPORT.md).
 *
 * libcurl's coarse handshake number is APPCONNECT minus CONNECT: the wall
 * time between the TCP connection being usable and the TLS session being
 * usable.  Both timers are per-transfer, so a handle that was handed a
 * pooled connection reports zero for each of them and there is no handshake
 * to attribute.  That is the reuse signal we trust here; CURLINFO_NUM_CONNECTS
 * counts new connections but cannot tell a plain-HTTP connect from a TLS one.
 *
 * The vendored curl 8.21 mbedTLS backend does not expose the handshake's
 * internal split (key exchange vs chain verify) to callers: its vtls layer
 * neither times those phases nor surfaces an mbedTLS hook that would.  Only
 * the coarse number is recorded here; a finer split would need a curl patch,
 * which this phase deliberately does not take.
 */
typedef struct {
    bool classified;
    bool measured;
    uint64_t handshake_us;
    bool reused;
} FetchHandshakeSample;

typedef enum {
    FETCH_TRACE_OFF,
    FETCH_TRACE_CAPTURE_ARMED,
    FETCH_TRACE_CAPTURE,
    FETCH_TRACE_REPLAY
} FetchTraceMode;

/* Capture/replay is a lab feature, but it still needs a finite authority
   surface.  Four thousand records is comfortably above the retained corpora
   while keeping the claimed-record set allocation-free and deterministic. */
#define FETCH_TRACE_RECORD_LIMIT 4096u
#define FETCH_TRACE_ASYNC_DELAY_PUMP_LIMIT 1000000u
#define FETCH_TRACE_ROUTE_INDEX_LIMIT 512u
#define FETCH_TRACE_CLAIM_WORDS \
    ((FETCH_TRACE_RECORD_LIMIT + 63u) / 64u)

typedef struct {
    uint64_t key_hash;
    /* Media replay keys (fetch_trace_replay.c): the recorded effective URL and
       the query-less origin+path, both hashed with the method and cache
       mode like key_hash, and the byte span the stored body holds. */
    uint64_t effective_hash;
    uint64_t path_hash;
    uint32_t span_start;
    uint32_t span_end;
    signed char rank;
    bool key_valid;
    bool descriptor_valid;
    bool span_valid;
} TraceReplayRouteIndexEntry;

/* Capture-only provenance keeps cookie values in Budget-owned memory and
   writes only equality results to disk. It is deliberately small: the live
   challenge path needs the newest issuances, not an unbounded cookie log. */
#define FETCH_TRACE_COOKIE_PROVENANCE_LIMIT 16u
typedef struct {
    Budget *budget;
    char *storage;
    size_t name_length;
    size_t value_length;
    size_t response_sequence;
    size_t cookie_index;
} TraceCookieProvenanceEntry;

/* Capture/replay is a build capability, not a dormant shipping mode. Keep the
   live transport's gates constant when absent so its static trace machinery
   is unreachable and removed without adding a second networking backend. */
#ifdef TILEFINCH_NO_FETCH_TRACE
#define FETCH_TRACE_MODE FETCH_TRACE_OFF
#else
#define FETCH_TRACE_MODE fetch_trace.mode
#endif

static inline bool fetch_header_name_equals(const char *name, size_t length,
                               const char *wanted)
{
    size_t wanted_length = strlen(wanted);
    return length == wanted_length
        && strncasecmp(name, wanted, wanted_length) == 0;
}

static inline bool fetch_header_name_character(unsigned char value)
{
    return value != '\0'
        && ((value >= 'a' && value <= 'z')
        || (value >= 'A' && value <= 'Z')
        || (value >= '0' && value <= '9')
        || strchr("!#$%&'*+-.^_`|~", value) != NULL);
}

/* src/fetch/fetch_policy.c: request admission and header policy */
bool fetch_request_is_navigation(const FetchRequest *request);
bool fetch_request_private_network_protected_with_session(
    const FetchRequest *request, const BrowserSession *session,
    const char *initial_url);
bool fetch_request_private_network_protected(
    const FetchRequest *request, const char *initial_url);
bool fetch_request_mixed_override(
    const FetchRequest *request, const BrowserSession *session);
bool fetch_request_prepare_security_url_sized(
    const FetchRequest *request, BrowserSession *security_session,
    const char *url,
    bool upgrade_initial_insecure_request,
    char *output, char *upgraded, size_t capacity, bool long_hop);
bool fetch_request_prepare_security_url_with_session(
    const FetchRequest *request, BrowserSession *security_session,
    const char *url,
    bool upgrade_initial_insecure_request,
    char output[TILEFINCH_URL_SERIALIZED_LIMIT]);
bool fetch_request_prepare_security_url(
    const FetchRequest *request, const char *url,
    bool upgrade_initial_insecure_request,
    char output[TILEFINCH_URL_SERIALIZED_LIMIT]);
bool fetch_request_target_allowed_with_session(
    const FetchRequest *request, const BrowserSession *session,
    const char *target_url);
bool fetch_request_target_allowed(const FetchRequest *request,
                                         const char *target_url);
bool fetch_request_content_blocked(const FetchRequest *request,
                                          const char *target_url);
bool fetch_serialized_headers_valid(const char *serialized);
bool fetch_page_request_target_matches(const FetchRequest *request,
                                        const char *target_url);
bool fetch_client_hint_token_list_valid(const char *serialized);
bool fetch_referrer_policy_normalized(const char *value);
bool fetch_update_referrer_policy_tokens(
    const char *header, size_t length,
    char output[FETCH_REFERRER_POLICY_LIMIT]);

/* src/fetch/fetch_response_stream.c: the libcurl write and header
   callbacks and the response metadata they keep */
size_t fetch_stream_consumer_capacity(const WriteContext *context);
size_t fetch_stream_injected_boundary(const WriteContext *context,
                                       size_t wanted, bool *fault);
void fetch_stream_mark_injected_fault(WriteContext *context);
bool fetch_write_deliver_chunk(WriteContext *context,
                                const unsigned char *data, size_t length);
void fetch_write_context_set_effective_url(WriteContext *context,
                                            const char *wire_url);
size_t fetch_receive_data(char *data, size_t size, size_t count, void *opaque);
void fetch_copy_header_value(char *output, size_t capacity,
                              const char *value, size_t length);
bool fetch_append_header_list_value(char *output, size_t capacity,
                                     const char *value, size_t length);
void fetch_reset_response_metadata(FetchResult *result);
bool fetch_response_header_whole_value(const FetchResult *result,
                                        const char *name, char *output,
                                        size_t output_size);
bool fetch_cors_response_allows_with_cached_304(
    const FetchResult *result, const char *request_origin,
    bool credentials_included, bool cached_response_validated);
void fetch_select_referrer_policy(const char *header,
                                   char output[
                                       FETCH_REFERRER_POLICY_LIMIT]);
size_t fetch_receive_header(char *data, size_t size, size_t count,
                             void *opaque);
bool fetch_redirect_callback_failed(const WriteContext *context);
int fetch_transfer_progress(void *opaque, curl_off_t download_total,
                             curl_off_t downloaded, curl_off_t upload_total,
                             curl_off_t uploaded);
#ifdef TILEFINCH_HAVE_BOUNDED_WOFF2
bool fetch_method_is_safe_for_brotli_retry(const char *method);
#endif
void fetch_write_context_reset_brotli(WriteContext *context);
#if !defined(__PSP__)
bool fetch_libcurl_breaks_http2_aborts(void);
#endif
long fetch_curl_fail_on_error(WriteContext *context,
                                     bool allow_http_errors);
#if defined(__PSP__)
#define fetch_curl_receive_data fetch_receive_data
#define fetch_curl_receive_header fetch_receive_header
#define fetch_settle_deferred_abort(context, code, error, capacity) (code)
#else
size_t fetch_curl_receive_data(char *data, size_t size, size_t count,
                                      void *opaque);
size_t fetch_curl_receive_header(char *data, size_t size,
                                        size_t count, void *opaque);
int fetch_deferred_abort_progress(void *opaque,
                                         curl_off_t download_total,
                                         curl_off_t downloaded,
                                         curl_off_t upload_total,
                                         curl_off_t uploaded);
CURLcode fetch_settle_deferred_abort(WriteContext *context,
                                            CURLcode code, char *error,
                                            size_t capacity);
#endif

/* src/fetch/fetch_trace_capture.c: trace sessions and capture (lab builds) */
#define TRACE_CAPTURE_REQUEST_BODY_LIMIT (16u * 1024u)

/* Replay file I/O cost, so replay measurements can separate the harness from
   the browser: over PSPLink every open and read is a USB round trip. */
typedef struct {
    uint64_t opens;
    uint64_t reads;
    uint64_t bytes;
    uint64_t us;
} FetchTraceReplayIoCost;
extern FetchTraceReplayIoCost fetch_trace_replay_io_cost;
#define TRACE_REPLAY_IO_OPEN(started_ns) \
    (fetch_trace_replay_io_cost.opens++, \
     fetch_trace_replay_io_cost.us += \
         (tilefinch_platform_monotonic_time_ns() - (started_ns)) / 1000u)
#define TRACE_REPLAY_IO_READ(started_ns, byte_count) \
    (fetch_trace_replay_io_cost.reads++, fetch_trace_replay_io_cost.bytes += (byte_count), \
     fetch_trace_replay_io_cost.us += \
         (tilefinch_platform_monotonic_time_ns() - (started_ns)) / 1000u)

typedef struct {
    FetchTraceMode mode;
    char directory[2048];
    size_t sequence;
    uint64_t clock_origin_ms;
    bool fixed_wall_clock;
    bool capture_raw_cookie_values;
    size_t top_level_request_ordinal;
    size_t top_level_requests_seen;
    bool replay_starts_at_delayed_top_level;
    size_t replay_record_count;
    bool replay_record_count_authoritative;
    bool replay_response_keyed;
    /* Lab/validation opt-in (TILEFINCH_REPLAY_VOLATILE_UUIDS), read once
       when replay begins: client-minted UUIDs in request URLs match any
       UUID and are echoed into the served response (fetch_trace_replay.c). */
    bool replay_volatile_uuids;
    /* Lab/validation opt-in (TILEFINCH_REPLAY_PUMP_US), read once when
       replay begins: hold a response for its recorded pumps times this
       many microseconds of wall time instead of for that many pumps, so a
       loop that pumps more often does not also make the recorded network
       answer sooner. Zero keeps the pump count. */
    uint32_t replay_pump_us;
    size_t replay_request_count;
    size_t replay_matched_request_count;
    size_t replay_served_request_count;
    size_t replay_rejected_request_count;
    size_t replay_unmatched_request_count;
    size_t replay_conflicting_request_count;
    size_t replay_invalid_route_request_count;
    size_t replay_request_shape_mismatch_count;
    size_t replay_occurrence_claim_count;
    size_t replay_reusable_claim_count;
    size_t replay_occurrence_exhausted_count;
    /* Media replay (fetch_trace_replay.c, trace_media_lane.inc). */
    bool replay_media_lane_call;
    /* The last media request was served through an alias record. */
    bool replay_media_served_alias;
    size_t replay_media_lane_request_count;
    size_t replay_media_lane_served_count;
    size_t replay_range_slice_count;
    size_t replay_media_alias_count;
    uint64_t replay_claimed[FETCH_TRACE_CLAIM_WORDS];
    TraceCookieProvenanceEntry cookie_provenance[
        FETCH_TRACE_COOKIE_PROVENANCE_LIMIT];
    size_t cookie_provenance_evictions;
    bool cookie_provenance_allocation_failed;
    /* Response-keyed replay is a lab boundary.  Keep its route accelerator
       proportional to small/medium opened corpora instead of reserving the
       4096-record ceiling in every PSP process.  The accelerator is capped
       at 512 records (about 20 KiB); larger corpora retain the allocation-free
       bounded scan. Selected records are still reparsed by the authoritative
       replay parser. */
    TraceReplayRouteIndexEntry *replay_route_index;
    size_t replay_route_index_count;
} FetchTraceState;
extern FetchTraceState fetch_trace;

#if defined(__PSP__) && defined(TILEFINCH_PSP_VALIDATION_LOG)
extern TraceReplayRouteIndexEntry
    fetch_trace_replay_static_route_index[FETCH_TRACE_ROUTE_INDEX_LIMIT];
#define TRACE_REPLAY_ROUTE_INDEX_FREE(index) \
    ((index) == fetch_trace_replay_static_route_index ? (void) 0 : free(index))
#else
#define TRACE_REPLAY_ROUTE_INDEX_FREE(index) free(index)
#endif

typedef enum {
    TRACE_V6_VERSION,
    TRACE_V6_COOKIE_VALUES,
    TRACE_V6_METHOD,
    TRACE_V6_URL,
    TRACE_V6_SUCCESS,
    TRACE_V6_ASYNC_DELAY,
    TRACE_V6_EXTERNAL_CANCEL,
    TRACE_V6_TRANSPORT_TIMEOUT,
    TRACE_V6_ERROR,
    TRACE_V6_REQUEST_BODY_LENGTH,
    TRACE_V6_REQUEST_BODY_HASH,
    TRACE_V6_REQUEST_CONTENT_TYPE,
    TRACE_V6_REQUEST_COOKIE_BYTES,
    TRACE_V6_REQUEST_CF_CLEARANCE,
    TRACE_V6_REQUEST_EXTRA_BYTES,
    TRACE_V6_REQUEST_EXTRA_SHAPE,
    TRACE_V6_REQUEST_ALLOW_ERRORS,
    TRACE_V6_REQUEST_IF_NONE_MATCH,
    TRACE_V6_REQUEST_IF_MODIFIED_SINCE,
    TRACE_V6_REQUEST_REFERER,
    TRACE_V6_REQUEST_ORIGIN,
    TRACE_V6_REQUEST_ACCEPT,
    TRACE_V6_REQUEST_FETCH_DEST,
    TRACE_V6_REQUEST_FETCH_MODE,
    TRACE_V6_REQUEST_FETCH_SITE,
    TRACE_V6_REQUEST_CLIENT_HINTS,
    TRACE_V6_REQUEST_LOW_CLIENT_HINTS,
    TRACE_V6_REQUEST_FETCH_USER,
    TRACE_V6_REQUEST_UPGRADE_INSECURE,
    TRACE_V6_REQUEST_USER_AGENT,
    TRACE_V6_REQUEST_DIAGNOSTIC_SAFARI,
    TRACE_V6_REQUEST_CREDENTIALS,
    TRACE_V6_REQUEST_CREDENTIAL_ORIGIN,
    TRACE_V6_REQUEST_INITIATOR_URL,
    TRACE_V6_REQUEST_REFERRER_SOURCE,
    TRACE_V6_REQUEST_REFERRER_POLICY,
    TRACE_V6_STATUS,
    TRACE_V6_LENGTH,
    TRACE_V6_RESPONSE_BODY_HASH,
    TRACE_V6_EFFECTIVE_URL,
    TRACE_V6_CONTENT_TYPE,
    TRACE_V6_ETAG,
    TRACE_V6_LAST_MODIFIED,
    TRACE_V6_CF_MITIGATED,
    TRACE_V6_ACCEPT_CH,
    TRACE_V6_CRITICAL_CH,
    TRACE_V6_SERVER,
    TRACE_V6_CF_RAY,
    TRACE_V6_RESPONSE_HEADER_COUNT,
    TRACE_V6_SET_COOKIE_COUNT,
    TRACE_V6_FIELD_COUNT,
    TRACE_V7_REQUEST_CLIENT_HINT_TOKENS = TRACE_V6_FIELD_COUNT,
    TRACE_V7_REQUEST_CLIENT_HINT_ORIGIN,
    TRACE_V7_FIELD_COUNT,
    TRACE_V8_REDIRECT_ORIGIN_TAINTED = TRACE_V7_FIELD_COUNT,
    TRACE_V8_REQUEST_ENFORCE_CORS,
    TRACE_V8_REQUEST_REDIRECT_SAME_ORIGIN_ONLY,
    TRACE_V8_REQUEST_CORS_CACHED_RESPONSE_VALIDATED,
    TRACE_V8_FIELD_COUNT,
    TRACE_V9_LOGICAL_REQUEST_URL = TRACE_V8_FIELD_COUNT,
    TRACE_V9_RESPONSE_REFERRER_POLICY_METADATA_VALID,
    TRACE_V9_RESPONSE_REFERRER_POLICY_PRESENT,
    TRACE_V9_RESPONSE_REFERRER_POLICY,
    TRACE_V9_FIELD_COUNT,
    TRACE_V10_RESPONSE_SECURITY_HEADERS_TRUNCATED = TRACE_V9_FIELD_COUNT,
    TRACE_V10_FIELD_COUNT,
    TRACE_V11_RESPONSE_SECURITY_METADATA = TRACE_V10_FIELD_COUNT,
    TRACE_V11_RESPONSE_SECURITY_ALLOW_ORIGIN,
    TRACE_V11_FIELD_COUNT,
    TRACE_V12_SET_COOKIES_TRUNCATED = TRACE_V11_FIELD_COUNT,
    TRACE_V12_FIELD_COUNT
} TraceV6Field;

_Static_assert(TRACE_V12_FIELD_COUNT <= 64,
               "HTTP trace field mask must fit in uint64_t");

static inline bool fetch_trace_mark_field(uint64_t *seen, TraceV6Field field)
{
    uint64_t bit = UINT64_C(1) << (unsigned) field;
    if ((*seen & bit) != 0) return false;
    *seen |= bit;
    return true;
}

static inline uint64_t fetch_trace_required_field_mask(unsigned count)
{
    return count >= 64 ? UINT64_MAX
                       : (UINT64_C(1) << count) - UINT64_C(1);
}

typedef struct {
    char meta_path[4096];
    char body_path[4096];
    char line[FETCH_TRACE_LINE_MAX + 256];
    char logical_url[TILEFINCH_URL_SERIALIZED_LIMIT];
    char request_key[TILEFINCH_URL_SERIALIZED_LIMIT];
    char request_initiator_url[TILEFINCH_URL_SERIALIZED_LIMIT];
    char request_referrer_source[TILEFINCH_URL_SERIALIZED_LIMIT];
    char request_referrer_policy[64];
    char request_client_hint_tokens[1024];
    char request_client_hint_origin[TILEFINCH_ORIGIN_SERIALIZED_LIMIT];
    char request_extra_header_shape[FETCH_TRACE_LINE_MAX + 16];
    char recorded_url[TILEFINCH_URL_SERIALIZED_LIMIT];
} TraceReplayScratch;

typedef enum {
    TRACE_REPLAY_RECORD_NO_MATCH = 0,
    TRACE_REPLAY_RECORD_MATCHED,
    TRACE_REPLAY_RECORD_INTERRUPTED,
    TRACE_REPLAY_RECORD_INVALID
} TraceReplayRecordStatus;

bool fetch_trace_replay_record_claimed(size_t sequence);
void fetch_trace_replay_claim_record(size_t sequence);
bool fetch_trace_path(char *output, size_t capacity, size_t sequence,
                       const char *suffix);
uint64_t fetch_trace_body_hash_with_offset(const char *body, size_t length,
                                            uint64_t offset);
uint64_t fetch_trace_body_hash(const char *body, size_t length);
uint64_t fetch_trace_body_hash_v1(const char *body, size_t length);
bool fetch_trace_open_body_hash_buffer(FILE *file, size_t length,
                                        uint64_t *hash, unsigned char *buffer,
                                        size_t capacity, size_t *cancel_offset);
bool fetch_trace_open_body_hash(FILE *file, size_t length, uint64_t *hash);
bool fetch_trace_extra_header_shape_with_cache(
    const FetchRequest *request, char *output, size_t capacity);
bool fetch_trace_cache_mode_from_header_shape(
    const char *shape, FetchCacheMode *mode);
bool fetch_trace_capture_response_at(size_t sequence, const char *method,
                                      const char *url,
                                      const char *logical_url,
                                      const FetchRequest *request,
                                      const char *effective_user_agent,
                                      bool diagnostic_mobile_safari,
                                      const FetchResult *result, bool success,
                                      size_t delay_pumps,
                                      bool external_cancel,
                                      bool body_previously_written);
bool fetch_trace_capture_response(const char *method, const char *url,
                                   const char *logical_url,
                                   const FetchRequest *request,
                                   const char *effective_user_agent,
                                   bool diagnostic_mobile_safari,
                                   const FetchResult *result, bool success);
bool fetch_trace_copy_value(char *output, size_t capacity,
                             const char *value);
bool fetch_trace_source_context_match(const char *recorded,
                                       const char *current);
bool fetch_replay_cors_response_allows(
    const FetchRequest *request, const char *initial_url,
    FetchResult *result);
void fetch_result_discard_all_cookie_storage(FetchResult *result);
void fetch_result_discard_cookies_from(FetchResult *result,
                                              size_t first);
bool fetch_trace_parse_size_value(const char *value, size_t *parsed);
bool fetch_trace_parse_hash_value(const char *value, uint64_t *parsed);
bool fetch_trace_parse_bool_value(const char *value, int *parsed);
void fetch_trace_capture_invalidate(const char *reason, size_t sequence);
bool fetch_trace_activate_for_request(const FetchRequest *request,
                                       const char *canonical_url);

/* src/fetch/fetch_trace_replay.c: trace replay and the media replay lane
   (lab builds) */
#ifndef TILEFINCH_NO_FETCH_TRACE
bool fetch_trace_replay_volatile_uuids(void);
uint32_t fetch_trace_replay_pump_us(void);
void fetch_trace_response_key_index_build(void);
bool fetch_replay_lane_active(void);
bool fetch_replay_lane_owns(uint64_t request_id);
size_t fetch_replay_lane_operations(void);
void fetch_replay_lane_cancel_all(void);
bool fetch_replay_lane_initialize(void);
uint64_t fetch_replay_lane_enqueue(
    const char *url, const FetchRequest *request, size_t maximum_bytes,
    long timeout_ms, bool streaming, bool single_hop,
    size_t publication_bytes, FetchBackgroundLane lane,
    FetchBackgroundEnqueueStatus *status);
bool fetch_replay_lane_progress(uint64_t request_id,
                                       FetchBackgroundProgress *progress);
bool fetch_replay_lane_take_headers_with_cookies(
    uint64_t request_id, Budget *budget, FetchResult *metadata,
    FetchBackgroundCookieHandoff *cookies);
bool fetch_replay_lane_response_location(uint64_t request_id,
                                                const char **location);
bool fetch_replay_lane_take_media_headers(
    uint64_t request_id, FetchBackgroundMediaResponse *metadata);
bool fetch_replay_lane_take_chunk(uint64_t request_id,
                                         unsigned char *destination,
                                         size_t capacity, size_t *length);
bool fetch_replay_lane_take_fetch_result(
    uint64_t request_id, Budget *budget, FetchResult *result,
    size_t consumed_body_bytes);
bool fetch_replay_lane_take_media_result(
    uint64_t request_id, FetchBackgroundMediaResponse *result,
    size_t consumed_body_bytes);
bool fetch_replay_lane_take_media(
    uint64_t request_id, unsigned char *destination, size_t capacity,
    FetchBackgroundMediaResponse *result);
bool fetch_replay_lane_cancel(uint64_t request_id);
#endif
void fetch_trace_replay_rekey_apply(const TraceReplayRekey *rekey,
                                     size_t offset, unsigned char *bytes,
                                     size_t length);
void fetch_trace_replay_rekey_release(Budget *budget,
                                       TraceReplayRekey **rekey);
bool fetch_trace_replay_response(Budget *budget, const char *method,
                                  const char *url,
                                  const FetchRequest *request,
                                  const char *effective_user_agent,
                                  bool diagnostic_mobile_safari,
                                  size_t maximum_bytes, FetchResult *result,
                                  WriteContext *writer,
                                  bool *terminal_matched);

#ifdef TILEFINCH_NO_FETCH_TRACE
#define FETCH_REPLAY_LANE_ROUTE(condition, call) do {} while (0)
#else
#define FETCH_REPLAY_LANE_ROUTE(condition, call) \
    do { if (condition) return call; } while (0)
#endif

/* src/fetch.c: libcurl and TLS client configuration, the trust bundle,
   transport versions and handshake counters */
extern char fetch_ca_bundle[1024];
extern FetchTlsHandshakeCounters fetch_tls_counters;
bool fetch_ca_blob_ensure(void);
bool fetch_transport_runtime_supported(void);
bool fetch_configure_icy_status(CURL *easy, bool enabled);
bool fetch_configure_http_version(CURL *easy);
void fetch_handshake_sample(CURL *easy, FetchHandshakeSample *sample);
void fetch_tls_counters_add(FetchTlsHandshakeCounters *counters,
                                   const FetchHandshakeSample *sample);
void fetch_tls_counters_record(CURL *easy,
                                      FetchTlsHandshakeCounters *view);
void fetch_capture_tls_security(
    CURL *easy, char *version, size_t version_size,
    char *issuer, size_t issuer_size, bool capture_issuer);
void fetch_result_set_transport_info(CURL *easy, FetchResult *result);
void fetch_result_log_transport(const FetchResult *result);
bool fetch_configure_tls(CURL *easy);
bool fetch_diagnostic_mobile_safari(void);
long fetch_http_version_from_status_line(
    const char *line, size_t length);
void fetch_transport_timing_sample(
    CURL *easy, FetchTransportTiming *timing);
void fetch_result_capture_tls_version(CURL *easy, FetchResult *result);

/* src/fetch/fetch_transfer.c, with transport.inc, scheduler.inc,
   background_transport.inc and preconnect.inc: request building, the
   libcurl lifecycle, redirect hops, the scheduler and the worker */
bool fetch_url_names_local_network(const char *url);
const char *fetch_effective_user_agent(const FetchRequest *request,
                                               bool mobile_safari);
const char *fetch_hop_logical_url(const FetchHopState *hop);
const char *fetch_hop_wire_url(const FetchHopState *hop);
void fetch_hop_clear_location(FetchHopState *hop);
bool fetch_hop_note_location(FetchHopState *hop, const char *value,
                                    size_t length);
bool fetch_hop_ends_on_long_url(const FetchHopState *hop);
void fetch_copy_status_text(char *output, size_t capacity, const char *line,
                            size_t length);
bool fetch_same_request_key(const char *left, const char *right);
bool fetch_enforce_response_credential_policy(WriteContext *context);
bool fetch_enforce_response_cors_policy(WriteContext *context);
void fetch_chain_note_response(FetchResult *result,
                                      const FetchHopState *hop,
                                      size_t first_cookie, bool stamp);

#endif

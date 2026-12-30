#ifndef TILEFINCH_FETCH_H
#define TILEFINCH_FETCH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "tilefinch/budget.h"
#include "tilefinch/request_context.h"
#include "tilefinch/url.h"

struct BrowserSession;
struct BrowserSharedBody;
struct ContentBlocker;
struct TilefinchContentSecurityPolicy;

#define FETCH_SET_COOKIE_LIMIT 4096
/* Set-Cookie fields kept over a whole redirect chain, not per response:
   every hop's fields stay in the FetchResult until the caller commits them.
   A Google sign-in sets the credential set on each of several hosts, about
   60 to 80 fields from the password POST to the final landing page.
   Each entry is two pointers per FetchResult (8 bytes on the PSP). */
#define FETCH_RESPONSE_COOKIE_CAPACITY 128
/* The largest request body any caller may send. A page's own bound follows
   the memory it has left (js_fetch_request_limit in src/js_fetch_cors.c);
   each copy of a body is charged to the Budget and may be refused. */
#define FETCH_REQUEST_BODY_LIMIT (8u * 1024u * 1024u)
#define TILEFINCH_CA_BUNDLE_VERSION 2u
#define TILEFINCH_CA_BUNDLE_SHA256_BYTES 32u
#define TILEFINCH_TLS_PEER_ISSUER_LIMIT 96u
/* Current large-site CSP fields exceed 4 KiB by themselves (4,527 bytes was
   measured in the acceptance corpus on 2026-08-01). Keep this fixed and
   modest: it is part of every FetchResult, but must hold one complete security
   field so the fail-closed parser does not reject an otherwise valid response. */
#define FETCH_RESPONSE_HEADERS_LIMIT 8192
#define FETCH_REFERRER_POLICY_LIMIT 40

/* Security headers are interpreted once, while their complete wire values
   are still available.  Consumers must distinguish absence from malformed,
   duplicate, or retention-failed input instead of reparsing the bounded
   page-visible header snapshot. */
typedef enum {
    FETCH_SECURITY_FIELD_ABSENT = 0,
    FETCH_SECURITY_FIELD_VALID,
    FETCH_SECURITY_FIELD_INVALID,
    FETCH_SECURITY_FIELD_DUPLICATE,
    FETCH_SECURITY_FIELD_TRUNCATED
} FetchSecurityFieldState;

typedef struct FetchResponseSecurityMetadata {
    uint32_t version;
    FetchSecurityFieldState allow_origin_state;
    FetchSecurityFieldState allow_credentials_state;
    FetchSecurityFieldState corp_state;
    FetchSecurityFieldState nosniff_state;
    FetchSecurityFieldState hsts_state;
    FetchSecurityFieldState referrer_policy_state;
    /* CSP and frame policy remain in the bounded response snapshot for their
       existing parsers, but completeness is typed here so loss is explicit. */
    FetchSecurityFieldState csp_snapshot_state;
    FetchSecurityFieldState frame_policy_snapshot_state;
    TilefinchCrossOriginResourcePolicy corp;
    uint64_t hsts_max_age;
    char allow_origin[TILEFINCH_ORIGIN_SERIALIZED_LIMIT];
    char referrer_policy[FETCH_REFERRER_POLICY_LIMIT];
    bool allow_credentials;
    bool nosniff;
    bool hsts_include_subdomains;
    bool snapshot_truncated;
} FetchResponseSecurityMetadata;

#define FETCH_RESPONSE_SECURITY_METADATA_VERSION 1u

void fetch_response_security_metadata_reset(
    FetchResponseSecurityMetadata *metadata);
/* Collects one already-trimmed wire field. snapshot_stored applies only to
   policies whose existing bounded parser still consumes response_headers. */
bool fetch_response_security_metadata_collect(
    FetchResponseSecurityMetadata *metadata,
    const char *name, size_t name_length,
    const char *value, size_t value_length, bool snapshot_stored);
bool fetch_response_security_metadata_from_snapshot(
    FetchResponseSecurityMetadata *metadata,
    const char *headers, size_t headers_length, bool snapshot_truncated);

/* Cumulative libcurl timing for one completed transport hop. The values all
   share the request start as their zero point; consumers derive disjoint
   DNS/TCP/TLS/server/body phases by subtraction. Replay and transports which
   cannot expose the monotonic microsecond counters leave measured false. */
typedef struct {
    bool measured;
    bool encoded_body_bytes_measured;
    uint32_t name_lookup_us;
    uint32_t connect_us;
    uint32_t appconnect_us;
    uint32_t first_byte_us;
    uint32_t total_us;
    uint32_t encoded_body_bytes;
} FetchTransportTiming;

_Static_assert(sizeof(FetchTransportTiming) == 28u,
               "transport timing must stay compact on PSP");

/* Which rule ended a request's redirect chain (FetchChainFacts.limit). */
typedef enum {
    FETCH_CHAIN_LIMIT_NONE = 0,
    /* The request deadline passed before a hop could start or before its
       response headers arrived. */
    FETCH_CHAIN_LIMIT_DEADLINE,
    /* More redirects than the transport follows. */
    FETCH_CHAIN_LIMIT_HOPS,
    FETCH_CHAIN_LIMIT_LOOP,
    /* A redirect without a usable target: one the redirect rules refuse,
       or that does not resolve. */
    FETCH_CHAIN_LIMIT_TARGET,
    /* Set-Cookie fields over the transport's bounds: a redirect's over the
       count kept for the whole chain, one response's over its bytes, or
       memory to keep them. */
    FETCH_CHAIN_LIMIT_COOKIES,
    /* The next hop's request does not fit the transport. */
    FETCH_CHAIN_LIMIT_REQUEST,
    /* No byte arrived for the stall allowance. */
    FETCH_CHAIN_LIMIT_STALL,
    /* The response body crossed the request's maximum. */
    FETCH_CHAIN_LIMIT_BODY,
    /* A redirect's Location longer than a hop's address may be
       (TILEFINCH_URL_LONG_LIMIT for a navigation or a script's long request,
       TILEFINCH_URL_SERIALIZED_LIMIT for any other request), or one the
       transport could not keep whole. */
    FETCH_CHAIN_LIMIT_TARGET_LENGTH,
    /* The chain ended (a response that is not a followed redirect) on a hop
       whose address is longer than a document's may be
       (TILEFINCH_URL_SERIALIZED_LIMIT): hops in between may be longer. */
    FETCH_CHAIN_LIMIT_DOCUMENT_LENGTH
} FetchChainLimit;

/* What kind of failure ended a request (FetchChainFacts.failure). */
typedef enum {
    FETCH_CHAIN_FAILURE_NONE = 0,
    FETCH_CHAIN_FAILURE_TIMEOUT,
    FETCH_CHAIN_FAILURE_RESOLVE,
    FETCH_CHAIN_FAILURE_CONNECT,
    FETCH_CHAIN_FAILURE_TLS,
    FETCH_CHAIN_FAILURE_HTTP2,
    FETCH_CHAIN_FAILURE_TRANSFER,
    /* A redirect or transport rule (limit says which), not the network. */
    FETCH_CHAIN_FAILURE_RULE,
    FETCH_CHAIN_FAILURE_CANCELLED,
    FETCH_CHAIN_FAILURE_OTHER
} FetchChainFailure;

/* Where a request's redirect chain got to: typed facts beside timed_out,
   set by the scheduler when the request completes. Counts and classes; the
   host is the only text, and a report may only classify it. */
typedef struct {
    /* Redirects followed. */
    uint8_t redirects;
    /* FetchChainFailure, and for a failure the hop it happened on (0: the
       first request) and FetchChainLimit. */
    uint8_t failure;
    uint8_t failed_hop;
    uint8_t limit;
    /* The last hop that answered: its Set-Cookie fields, its response
       header bytes as the transport kept them (at most
       FETCH_RESPONSE_HEADERS_LIMIT besides cookies), and the time from the
       request's start to its headers. Zero when that hop never answered. */
    uint8_t hop_set_cookies;
    uint16_t hop_header_bytes;
    uint32_t first_byte_ms;
    /* Over the whole chain. */
    uint16_t maximum_header_bytes;
    uint8_t set_cookies;
    uint32_t elapsed_ms;
    uint32_t timeout_ms;
    /* Host of the hop a failure happened on; "*" for one too long to keep,
       which a report classifies as any other host. */
    char failed_host[48];
} FetchChainFacts;

typedef struct {
    Budget *budget;
    char *data;
    struct BrowserSharedBody *shared_body;
    size_t length;
    size_t capacity;
    /* Body bytes accepted before the terminal result, retained even when the
       synchronous scheduler helper releases a partial failed body.  Callers
       use this for aggregate transfer budgets rather than mistaking failure
       for zero network cost. */
    size_t received_body_bytes;
    long status_code;
    /* Native transport diagnostics. Zero means replay/synthetic/unknown.
       CURLINFO_HTTP_VERSION's numeric value is intentionally not exposed as
       an ABI promise; fetch_http_version_name() is the stable presentation. */
    long transport_code;
    /* Backend certificate-verification result. The PSP mbedTLS transport
       exposes its MBEDTLS_X509_BADCERT_* flag mask here; other TLS backends
       retain their native CURLINFO_SSL_VERIFYRESULT value. Availability is
       separate because zero can mean either verified clean or not reported. */
    long tls_verify_result;
    long negotiated_http_version;
    long new_connections;
    FetchTransportTiming transport_timing;
    /* TLS handshake attribution for the final transport hop of this request,
       on the same footing as the two fields above: it describes the transfer
       libcurl actually completed, not the whole redirect chain.  Every field
       is explicitly present-or-absent because a transport that cannot report
       a number must not be mistaken for a measured zero.  Replay, synthetic
       results, and plain-HTTP transfers leave all of them cleared. */
    bool tls_handshake_measured;
    uint64_t tls_handshake_us;
    bool tls_connection_reuse_known;
    bool tls_connection_reused;
    bool tls_verify_result_available;
    bool tls_verification_failed;
    /* The PSP transport normally offers TLS 1.3. Some otherwise valid TLS
       endpoints reject that ClientHello before HTTP with a protocol alert.
       A set field records that this request made the single bounded TLS 1.2
       compatibility retry; certificate and hostname verification remain on. */
    bool tls12_compatibility_retry;
    /* Negotiated protocol name ("TLSv1.2"/"TLSv1.3").  Empty when the linked
       TLS backend does not expose it to libcurl callers. */
    char tls_version[16];
    char tls_peer_issuer[TILEFINCH_TLS_PEER_ISSUER_LIMIT];
    /* Normalized browser-visible response URL. Unlike the HTTP request/cache
       key, this preserves the logical fragment: fragmentless redirects
       inherit the current fragment and an explicit Location fragment replaces
       it. Fragments are never sent on the wire. */
    char effective_url[2048];
    char content_type[128];
    /* The status line's reason phrase; empty when it has none, as in HTTP/2,
       or a longer one. */
    char status_text[40];
    char etag[192];
    char last_modified[128];
    char cf_mitigated[32];
    char accept_ch[1024];
    char critical_ch[1024];
    char server[64];
    char cf_ray[64];
    char response_headers[FETCH_RESPONSE_HEADERS_LIMIT];
    size_t response_headers_length;
    FetchResponseSecurityMetadata security;
    /* Legacy trace/synthetic-result compatibility. Live transport consumers
       use security; these fields are removed after the trace-vNext cutover. */
    char response_referrer_policy[FETCH_REFERRER_POLICY_LIMIT];
    bool response_referrer_policy_header_present;
    bool response_referrer_policy_metadata_valid;
    bool response_security_headers_truncated;
    /* Response-cookie values are allocated only when received. Keeping just
       bounded ownership pointers here avoids putting a worst-case cookie
       payload in every FetchResult and in scheduler/stack frames. */
    char *set_cookies[FETCH_RESPONSE_COOKIE_CAPACITY];
    /* The response URL which supplied each Set-Cookie field. Redirect hops
       can cross origins, so attributing every cookie to effective_url is both
       incorrect and unsafe. These strings are budget-owned. */
    char *set_cookie_urls[FETCH_RESPONSE_COOKIE_CAPACITY];
    size_t set_cookie_count;
    /* The final response carried more individually valid Set-Cookie fields
       than the bounded transport inventory could retain.  The represented
       prefix remains usable, but consumers and replay must not mistake it for
       a complete cookie set.  Redirect-hop truncation still fails closed. */
    bool set_cookies_truncated;
    char error[256];
    bool timed_out;
    /* A typed transport outcome, independent of backend-specific error text.
       True only when the response body crossed this request's maximum_bytes;
       allocation pressure, cancellation, HTTP errors, and empty bodies leave
       it false. */
    bool response_limit_exceeded;
    /* True when any redirect crossed an origin boundary. The taint is sticky
       even if a later hop returns to the initiator's origin; CORS then uses
       the final wire Origin value "null". */
    bool redirect_origin_tainted;
    /* Page Fetch redirect state.  These are transport-authored facts: author
       JavaScript cannot manufacture a followed chain or an opaque redirect
       response by mutating the Response wrapper. */
    bool redirected;
    bool opaque_redirect;
    FetchChainFacts chain;
    /* Internal deterministic replay timing; not exposed to page script. */
    size_t trace_delay_pumps;
    bool trace_external_cancel;
} FetchResult;

typedef enum {
    /* Zero preserves the historical browser transport behavior. */
    FETCH_CREDENTIALS_INCLUDE = 0,
    FETCH_CREDENTIALS_OMIT,
    FETCH_CREDENTIALS_SAME_ORIGIN
} FetchCredentialPolicy;

typedef enum {
    FETCH_REDIRECT_DEFAULT = 0,
    /* Native updater-only policy: HTTPS/443 github.com or a label-boundary
       subdomain of githubusercontent.com. Page requests never select it. */
    FETCH_REDIRECT_GITHUB_RELEASE
} FetchRedirectPolicy;

typedef enum {
    /* Zero preserves the historical browser behavior.  This is deliberately
       separate from FetchRedirectPolicy, which protects native updater URLs. */
    FETCH_PAGE_REDIRECT_FOLLOW = 0,
    FETCH_PAGE_REDIRECT_ERROR,
    FETCH_PAGE_REDIRECT_MANUAL
} FetchPageRedirectMode;

typedef enum {
    /* Browser-authored cache policy. These values grant only fixed native
       Cache-Control/Pragma synthesis and never bypass CORS header analysis. */
    FETCH_CACHE_DEFAULT = 0,
    FETCH_CACHE_NO_CACHE,
    FETCH_CACHE_NO_STORE,
    FETCH_CACHE_RELOAD
} FetchCacheMode;

typedef bool (*FetchRedirectUrlValidator)(const char *url);

/* How the PSP transport worker times a transfer. */
typedef enum {
    /* The deadline bounds the whole transfer; once a status line has
       arrived, FETCH_STALL_LOW_SPEED_SECONDS without a byte ends it
       (stall_abort_seconds instead, from the start, when set). */
    FETCH_WORKER_TIMING_DEFAULT = 0,
    /* A scheduler hop for a buffered consumer, as the browser-thread path
       times it: the deadline throughout, and a stall only by
       stall_abort_seconds (0: none). */
    FETCH_WORKER_TIMING_BUFFERED,
    /* A scheduler hop for a streaming consumer: the deadline bounds only
       the wait for response headers; afterwards only a stall of
       stall_abort_seconds ends the transfer. */
    FETCH_WORKER_TIMING_STREAM
} FetchWorkerTiming;

typedef struct {
    const char *method;
    const char *body;
    size_t body_length;
    const char *content_type;
    /* Newline-delimited, prevalidated "name: value" application headers. */
    const char *extra_headers;
    FetchCacheMode cache_mode;
    /* Browser-generated CORS preflight fields use extra_headers as their
       bounded wire representation, but page-controlled callers may never
       inject Access-Control-Request-* themselves.  This flag opens only the
       narrowly validated OPTIONS preflight shape in fetch_request_validate. */
    bool cors_preflight;
    const char *cookie;
    const char *if_none_match;
    const char *if_modified_since;
    bool allow_http_errors;
    /* High-entropy client hints are an explicitly scoped retry capability.
       client_hint_tokens is the comma-separated Critical-CH token set and
       client_hint_origin is the canonical origin which requested it.  The
       transport suppresses these hints on every cross-origin redirect hop.
       Low-entropy hints remain controlled independently below. */
    bool send_client_hints;
    const char *client_hint_tokens;
    const char *client_hint_origin;
    bool send_low_client_hints;
    const char *referer;
    const char *origin;
    const char *accept;
    const char *sec_fetch_dest;
    const char *sec_fetch_mode;
    const char *sec_fetch_site;
    bool sec_fetch_user;
    bool upgrade_insecure_requests;
    bool identity_encoding;
    /* Receive a gzip response without asking libcurl to decode it. This is a
       narrow streaming escape hatch for consumers that own a bounded,
       incremental inflater. It is mutually exclusive with identity_encoding;
       ordinary page fetches must leave it false. */
    bool raw_gzip_encoding;
    /* Native audio streams only: read a SHOUTcast "ICY 200 OK" status line
       as HTTP/1.0 200. Every other request keeps libcurl's refusal. */
    bool icy_status_line;
    const char *user_agent;
    /*
     * Optional per-request connect bound in milliseconds, covering DNS-to-TLS
     * establishment. Zero keeps the transport default of half the request
     * deadline. A positive value may only tighten that default, never loosen
     * it: this is a caller promise about how long a single attempt may sit in
     * a phase that reports no progress, not permission to outlive the
     * deadline. Native media callers set it because their attempts run on the
     * main thread inside a cooperate scope; ordinary page fetches leave it
     * zero and keep the historical behavior.
     */
    long connect_timeout_ms;
    /* Seconds an attempt may receive no bytes before it fails (0: only the
       deadline bounds it). For callers that block on the result and retry,
       such as the synchronous module loader. */
    long stall_abort_seconds;
    /* Set by the scheduler on its worker hops (scheduled_background_hop_shape);
       other callers keep the default. */
    FetchWorkerTiming worker_timing;
    /* Native retry policy only. A stalled media-range retry uses this to
       escape the exact HTTP/2 connection whose throughput floor fired.
       Ordinary page requests leave it false and retain connection reuse. */
    bool force_fresh_connection;
    /* Native media only: cap the handshake at TLS 1.2 so a reconnect can
       resume. googlevideo sends no TLS 1.3 tickets on /videoplayback, but a
       TLS 1.2 ticket arrives inside the handshake itself, and a resumed
       TLS 1.2 handshake does no key exchange and verifies no certificate. */
    bool tls12_session_resumption;
    /* Internal transport snapshot for page-originated PNA enforcement. */
    bool block_private_network;
    /* The caller may take the body while it arrives
       (fetch_scheduler_partial_result). As for a stream, the deadline then
       bounds only the wait for headers, and a stall the rest. */
    bool body_on_arrival;
    /* Transport-level policy, independent of whether cookie is empty.
       OMIT keeps libcurl's cookie engine disabled, including across redirect
       hops. SAME_ORIGIN evaluates every hop against credential_origin. */
    FetchCredentialPolicy credentials;
    const char *credential_origin;
    /* Immutable navigation/request source used to recompute redirect-hop
       Referrer and Sec-Fetch-Site. referrer_policy uses the standard token
       syntax accepted by fetch_compute_referrer. */
    const char *initiator_url;
    const char *referrer_source;
    const char *referrer_policy;
    /* CORS-mode callers require checks on every cross-origin or
       redirect-origin-tainted response, including the final response before
       any body is exposed. redirect_same_origin_only additionally prevents a
       redirect from forwarding a request body or application headers to a
       different origin. */
    bool enforce_cors;
    /* Long-lived streams may enforce CORS in their headers callback before
       exposing the first byte. Exactly one CORS response gate is required. */
    bool cors_response_check_deferred;
    bool redirect_same_origin_only;
    FetchRedirectPolicy redirect_policy;
    FetchPageRedirectMode page_redirect_mode;
    /*
     * Native subsystem trust boundary applied to the initial request and
     * every resolved redirect target before a request is sent. Page fetches
     * do not install this callback.
     */
    FetchRedirectUrlValidator redirect_url_validator;
    /* A conditional module request may inherit omitted CORS response fields
       from a previously validated cache entry on a direct 304. The caller may
       set this only after matching that entry to this exact request URL,
       serialized Origin, and credentials policy; a validator is required.
       Redirected and non-304 responses never consume this provenance. */
    bool cors_cached_response_validated;
    /* Optional browser cookie-policy source. Fetch snapshots only its cookie
       state, evaluates every redirect hop against cookie_context, and stages
       intermediate Set-Cookie fields in that private snapshot. The caller's
       cookie state is not mutated until the completed FetchResult is
       accepted. Verified HTTPS response hops may update the session's bounded
       HSTS policy immediately. The session must therefore outlive an async
       scheduler request. Both pointers must be supplied together; cookie
       remains the bounded fail-closed fallback for callers without a
       BrowserSession. */
    const struct BrowserSession *cookie_session;
    const TilefinchRequestContext *cookie_context;
    /*
     * Non-NULL marks a page-originated request and is the single security
     * context used for destination, mode, credentials, mixed-content, and
     * redirect policy.  Native browser services (updates, the lightweight
     * media provider, trace acquisition) deliberately leave this NULL.
     *
     * The scheduler snapshots this possibly stack-backed value before the
     * enqueue call returns.  cookie_context may alias it, but remains a
     * separate optional pointer because cookie persistence can be disabled.
     */
    const TilefinchRequestContext *page_context;
    const struct TilefinchContentSecurityPolicy *content_security_policy;
    /* Optional engine-lifetime network blocker. Ordinary browser callers may
       omit it when cookie_session carries the same policy. */
    struct ContentBlocker *content_blocker;
    /* Nonzero only for requests emitted by fetch_prepare_page_request(). */
    uint32_t prepared_page_version;
} FetchRequest;

typedef enum {
    FETCH_REQUEST_VALIDATION_OK = 0,
    FETCH_REQUEST_VALIDATION_METHOD,
    FETCH_REQUEST_VALIDATION_HEADER_VALUE,
    FETCH_REQUEST_VALIDATION_EXTRA_HEADERS,
    FETCH_REQUEST_VALIDATION_BODY,
    FETCH_REQUEST_VALIDATION_CREDENTIALS,
    FETCH_REQUEST_VALIDATION_CACHE_MODE,
    FETCH_REQUEST_VALIDATION_CONTEXT
} FetchRequestValidationError;

#define FETCH_PREPARED_PAGE_REQUEST_VERSION 1u
#define FETCH_PREPARED_PAGE_REQUEST_BYTES 7168u

typedef struct {
    const char *document_url;
    const char *top_level_url;
    /* Defaults to document_url. Module descendants may use their importing
       module URL without changing the request's origin authority. */
    const char *referrer_source_url;
    const char *referrer_policy;
    const struct BrowserSession *session;
    const struct TilefinchContentSecurityPolicy *content_security_policy;
    struct ContentBlocker *content_blocker;
    bool opaque_origin;
} FetchPageSecurityContext;

typedef struct {
    const char *target_url;
    const char *method;
    TilefinchRequestMode mode;
    TilefinchCredentialsMode credentials;
    TilefinchRequestDestination destination;
    bool top_level_navigation;
    bool user_activated;
    uint8_t csp_grant;
    /* Transport-only options. Authority-bearing fields are ignored and must
       be zero; the builder derives them from security_context. */
    FetchRequest transport;
} FetchPageRequestDescriptor;

typedef union {
    max_align_t alignment;
    unsigned char bytes[FETCH_PREPARED_PAGE_REQUEST_BYTES];
} FetchPreparedPageRequest;

bool fetch_prepare_page_request(
    const FetchPageSecurityContext *security_context,
    const FetchPageRequestDescriptor *descriptor,
    FetchPreparedPageRequest *prepared,
    FetchRequestValidationError *error);
/* Convenience boundary for callers that already own the complete typed
   request context. transport still contains transport-only options. */
bool fetch_prepare_page_request_context(
    const TilefinchRequestContext *context,
    const char *referrer_source_url, const char *referrer_policy,
    const struct BrowserSession *session,
    const struct TilefinchContentSecurityPolicy *content_security_policy,
    struct ContentBlocker *content_blocker,
    const FetchRequest *transport,
    FetchPreparedPageRequest *prepared,
    FetchRequestValidationError *error);
const FetchRequest *fetch_prepared_page_request(
    const FetchPreparedPageRequest *prepared);
const TilefinchRequestContext *fetch_prepared_page_request_context(
    const FetchPreparedPageRequest *prepared);
/* Pure target-policy check used by transports before the initial request and
   every redirect hop. Exposed so security contract tests can prove that
   prepared portal requests retain CSP enforcement. */
bool fetch_request_security_allows_target(
    const FetchRequest *request, const char *target_url);

/*
 * One redirect hop for a page-originated request (a prepared page request)
 * whose hops run outside FetchScheduler, such as the PSP media worker streams
 * that do not follow redirects themselves. `response` is the redirect's
 * header snapshot and `current_url` the URL that produced it. The Location
 * target is resolved, HSTS-upgraded and admitted under exactly the per-hop
 * rules the scheduler applies (mixed content, CSP for the request's
 * destination, captive portal, blocked origins, content blocker), and
 * written to `next`. `block_private_network` reports whether the next hop
 * must refuse private-network peers. The caller bounds the hop count, and
 * builds the next hop's request (cookie, Referer) through the page request
 * boundary for `next`; nothing from the previous hop is forwarded. Only
 * body-less GET requests may use this.
 */
bool fetch_page_redirect_next(
    const FetchRequest *page_request, const char *current_url,
    const FetchResult *response, char *next, size_t next_size,
    bool *block_private_network);

/*
 * The first hop of the same kind of page request: `target` (the prepared
 * request's own target) is HSTS-upgraded, passive mixed content is
 * auto-upgraded, and the result is admitted under the gate
 * fetch_page_redirect_next applies to every later hop. On success `target`
 * is rewritten in place to the admitted URL and `block_private_network`
 * reports whether the hop must refuse private-network peers, computed as
 * the scheduler computes it for an enqueued request.
 */
bool fetch_page_request_first_hop(
    const FetchRequest *page_request, char *target, size_t target_size,
    bool *block_private_network);

/* Applies the transport/replay request-injection boundary without allocating.
   A NULL request is the canonical default GET request. */
bool fetch_request_validate(
    const FetchRequest *request, FetchRequestValidationError *error);

/* Intersects a response's Critical-CH list with supported high-entropy hints
   explicitly opted into by that same response's Accept-CH. Malformed or
   unaccepted response tokens are ignored; an empty output means no retry. */
bool fetch_accepted_critical_client_hints(
    const char *accept_ch, const char *critical_ch,
    char *output, size_t output_size);
/* True when every valid token in required is already present in available.
   Both lists use the bounded comma-separated Client Hints grammar. */
bool fetch_client_hint_tokens_cover(
    const char *available, const char *required);

typedef bool (*FetchCancelCallback)(void *opaque);
typedef bool (*FetchStreamHeadersCallback)(void *opaque,
                                           const FetchResult *metadata);
typedef bool (*FetchStreamBodyCallback)(void *opaque,
                                        const unsigned char *data,
                                        size_t length);
typedef bool (*FetchStreamStallCallback)(void *opaque);
/* The body bytes the consumer can take now. */
typedef size_t (*FetchStreamCapacityCallback)(void *opaque);

typedef struct {
    FetchStreamHeadersCallback on_headers;
    FetchStreamBodyCallback on_body;
    FetchStreamStallCallback on_stall;
    /* Optional, for scheduler streams. A pump hands on_body no more than
       this reports; the rest waits, in the scheduler's staging buffer, the
       PSP worker's slot or the replay file, for a later pump, instead of
       failing the stream. NULL: no limit. */
    FetchStreamCapacityCallback on_capacity;
    void *opaque;
    /* Replay-only delivery controls. Zero selects the canonical 16 KiB
       schedule. A nonzero irregular seed takes precedence over chunk_bytes. */
    size_t chunk_bytes;
    uint64_t irregular_seed;
    size_t irregular_max_chunk_bytes;
    size_t stall_every_chunks;
    /* Deterministic positive fault boundaries. Zero disables each boundary. */
    size_t cancel_after_bytes;
    size_t truncate_after_bytes;
} FetchStreamOptions;

typedef struct {
    size_t bytes_received;
    size_t chunks_received;
    /* Live transports publish libcurl's wire progress when the server makes
       a total available. These remain zero for unknown/chunked totals. */
    size_t download_total_bytes;
    size_t downloaded_bytes;
    size_t peak_buffered_bytes;
    size_t parser_pauses;
    size_t replay_stalls;
    bool headers_delivered;
    bool cancelled;
    bool truncated;
    size_t pump_calls;
    size_t quota_yields;
    size_t maximum_pump_bytes;
    uint64_t maximum_pump_us;
} FetchStreamMetrics;

/* A scheduler pump is intentionally bounded in page-visible body work.  The
   transport may hand libcurl one final fragment after a quota is reached;
   that fragment is retained in a bounded per-request staging buffer and is
   not exposed to the consumer until a later pump.  A zero field selects the
   conservative default (4 callbacks, 64 KiB, and 10 ms respectively). */
typedef struct {
    size_t maximum_body_callbacks;
    size_t maximum_body_bytes;
    uint64_t maximum_time_us;
} FetchPumpQuota;

typedef struct {
    size_t completions;
    size_t body_callbacks;
    size_t body_bytes;
    size_t peak_buffered_bytes;
    uint64_t elapsed_us;
    bool quota_yielded;
} FetchPumpMetrics;

/* Read-only progress for an enqueued request. This deliberately exposes no
   transport handle and is safe to sample between bounded scheduler pumps. */
typedef struct {
    size_t received_body_bytes;
    long status_code;
    /* Virtual replay's bounded scheduling countdown. Zero on live requests;
       an external-cancel record does not advance this value. */
    unsigned replay_delay_pumps_remaining;
    bool active;
    bool complete;
    /* Admitted but not yet on the network: the PSP worker had no free
       descriptor for its next hop, which it takes on a later pump of its
       own scheduler. */
    bool transport_waiting;
} FetchRequestProgress;

/*
 * PSP-only bounded transport lane for work whose DNS/TCP/TLS progress must
 * never run on the browser thread.  The implementation owns one process
 * worker, six request descriptors and bounded response buffers; callers retain
 * all policy, DOM, Budget and filesystem work on the browser thread.
 *
 * Host builds expose the same API as an unavailable capability so the
 * ordinary cooperative FetchScheduler remains the deterministic test path.
 */
#define FETCH_BACKGROUND_REQUEST_LIMIT 6u
#define FETCH_BACKGROUND_ACTIVE_LIMIT 2u
#define FETCH_BACKGROUND_STREAM_ACTIVE_LIMIT 6u
#define FETCH_BACKGROUND_MAXIMUM_RESPONSE_BYTES (256u * 1024u)
#define FETCH_BACKGROUND_STREAM_BUFFER_BYTES (64u * 1024u)

typedef struct {
    size_t received_body_bytes;
    size_t available_body_bytes;
    long status_code;
    bool active;
    bool complete;
} FetchBackgroundProgress;

typedef struct {
    size_t occupied_slots;
    size_t queued_slots;
    size_t running_slots;
    size_t complete_slots;
    size_t streaming_started;
    size_t fixed_started;
    size_t peak_streaming_active;
    size_t peak_fixed_active;
    size_t worker_performs;
    size_t worker_polls;
    size_t header_callbacks;
    size_t body_callbacks;
    size_t completions;
    size_t cancelled_retired;
    unsigned worker_perform_max_us;
    unsigned worker_perform_over_33ms;
    unsigned worker_perform_over_100ms;
    unsigned worker_setup_performs;
    unsigned worker_setup_perform_max_us;
    unsigned worker_steady_perform_max_us;
    unsigned worker_priority_failures;
    unsigned worker_service_max_us;
    unsigned worker_poll_max_us;
    unsigned worker_loop_max_us;
    uint64_t worker_run_clocks;
    unsigned worker_thread_preemptions;
    int worker_priority;
    int last_multi_code;
    int last_running;
    /* Validation builds: times the browser thread slept to let a demoted
       connection setup (and the firmware network service it waits on) run,
       and the longest such sleep. */
    unsigned setup_yields;
    unsigned setup_yield_max_us;
} FetchBackgroundTransportMetrics;

typedef struct {
    size_t length;
    size_t received_body_bytes;
    long status_code;
    long transport_code;
    long tls_verify_result;
    long negotiated_http_version;
    /* curl's CURLINFO_CONN_ID: which connection carried the transfer. */
    long long connection_id;
    long new_connections;
    FetchTransportTiming transport_timing;
    bool success;
    bool timed_out;
    bool response_limit_exceeded;
    bool tls_verify_result_available;
    bool tls_verification_failed;
    bool tls_handshake_measured;
    uint64_t tls_handshake_us;
    bool tls_connection_reuse_known;
    bool tls_connection_reused;
    bool tls12_compatibility_retry;
    char tls_version[16];
    char tls_peer_issuer[TILEFINCH_TLS_PEER_ISSUER_LIMIT];
    char effective_url[4096];
    char content_range[128];
    char content_type[128];
    /* The status line's reason phrase; empty when it has none, as in HTTP/2,
       or a longer one. */
    char status_text[40];
    char etag[192];
    char last_modified[128];
    char cf_mitigated[32];
    char accept_ch[1024];
    char critical_ch[1024];
    char server[64];
    char cf_ray[64];
    char response_headers[FETCH_RESPONSE_HEADERS_LIMIT];
    size_t response_headers_length;
    FetchResponseSecurityMetadata security;
    char response_referrer_policy[FETCH_REFERRER_POLICY_LIMIT];
    bool response_referrer_policy_header_present;
    bool response_referrer_policy_metadata_valid;
    bool response_security_headers_truncated;
    bool set_cookies_truncated;
    /* FetchChainLimit: the rule the worker ended the hop under, if any. */
    uint8_t chain_limit;
    char error[256];
} FetchBackgroundResult;

/* The native media range reader needs only transport admission and timing
   fields.  Keeping that view separate prevents every range-header poll and
   completed window from zeroing a full FetchResult (including page security,
   client-hint and cookie storage which credential-less media never consumes). */
typedef struct {
    size_t length;
    size_t received_body_bytes;
    long status_code;
    long new_connections;
    FetchTransportTiming transport_timing;
    bool success;
    bool timed_out;
    bool tls_handshake_measured;
    uint64_t tls_handshake_us;
    bool tls_connection_reuse_known;
    bool tls_connection_reused;
    bool tls12_compatibility_retry;
    /* CURL_HTTP_VERSION_* the window's connection negotiated. */
    long negotiated_http_version;
    /* curl's CURLINFO_CONN_ID: which connection carried the transfer. */
    long long connection_id;
    char effective_url[TILEFINCH_URL_SERIALIZED_LIMIT];
    char content_length[64];
    char content_range[128];
    char error[256];
} FetchBackgroundMediaResponse;

_Static_assert(sizeof(FetchResponseSecurityMetadata) <= 512u,
               "typed response security metadata exceeded its PSP budget");
_Static_assert(sizeof(FetchResult) < 16u * 1024u,
               "fetch result exceeded its bounded PSP allocation");
_Static_assert(sizeof(FetchBackgroundResult) < 16u * 1024u,
               "background fetch result exceeded its bounded PSP slot");
_Static_assert(sizeof(FetchBackgroundMediaResponse) < 3u * 1024u,
               "media response summary exceeded its PSP stack budget");

/* 1 where the worker transport carries every request: the PSP's own
   transport, in a build with no HTTP trace to record or replay and no library
   host whose own HTTP client may serve them. The browser-thread libcurl path
   cannot run there and is compiled out. */
#if defined(TILEFINCH_PSP_OWNED_TRANSPORT) \
    && defined(TILEFINCH_NO_FETCH_TRACE) && !defined(TILEFINCH_LIBRARY)
#define TILEFINCH_FETCH_WORKER_ONLY 1
static inline bool fetch_background_transport_available(void) { return true; }
#else
#define TILEFINCH_FETCH_WORKER_ONLY 0
bool fetch_background_transport_available(void);
#endif
bool fetch_background_transport_initialize(Budget *budget);
typedef enum {
    FETCH_BACKGROUND_ENQUEUE_ADMITTED = 0,
    FETCH_BACKGROUND_ENQUEUE_UNAVAILABLE,
    FETCH_BACKGROUND_ENQUEUE_ADMISSION_CLOSED,
    FETCH_BACKGROUND_ENQUEUE_UNSUPPORTED,
    FETCH_BACKGROUND_ENQUEUE_SATURATED,
    FETCH_BACKGROUND_ENQUEUE_MEMORY
} FetchBackgroundEnqueueStatus;
/* Pure admission predicate shared by the PSP worker and host media replay.
   It deliberately does not require an initialized worker: host tests use it
   to ensure a request accepted by their scheduler would also be representable
   by the shipping device transport. */
bool fetch_background_transport_stream_shape_supported(
    const char *url, const FetchRequest *request,
    size_t maximum_bytes, long timeout_ms, bool single_hop);
uint64_t fetch_background_transport_enqueue(
    const char *url, const FetchRequest *request,
    size_t maximum_bytes, long timeout_ms);
uint64_t fetch_background_transport_enqueue_stream(
    const char *url, const FetchRequest *request,
    size_t maximum_bytes, long timeout_ms);
/* Foreground-media forms may use the descriptors reserved while a player
   route is active. Ordinary page/update work cannot consume those last two
   descriptors, so a busy incumbent page cannot prevent its selected video
   from resolving or refilling. */
uint64_t fetch_background_transport_enqueue_media_stream_diagnosed(
    const char *url, const FetchRequest *request,
    size_t maximum_bytes, long timeout_ms,
    FetchBackgroundEnqueueStatus *status);
/* Media can request a smaller publication quantum without imposing its
   latency/throughput tradeoff on navigation and update streams. Values over
   48 KiB are defensively clamped so the fixed worker buffer always retains
   room for the libcurl callback that crosses the publication threshold. */
uint64_t fetch_background_transport_enqueue_stream_sized(
    const char *url, const FetchRequest *request,
    size_t maximum_bytes, long timeout_ms, size_t publication_bytes);
uint64_t fetch_background_transport_enqueue_media_stream_sized_diagnosed(
    const char *url, const FetchRequest *request,
    size_t maximum_bytes, long timeout_ms, size_t publication_bytes,
    FetchBackgroundEnqueueStatus *status);
uint64_t fetch_background_transport_enqueue_media_diagnosed(
    const char *url, const FetchRequest *request,
    size_t maximum_bytes, long timeout_ms,
    FetchBackgroundEnqueueStatus *status);
/*
 * Browser scheduler form: execute exactly one already-authorized HTTP hop.
 * Redirect responses are returned to the browser thread without following
 * them, so cookie overlays, referrer policy, CORS taint, method rewriting and
 * the next target are decided by the ordinary scheduler policy code.
 */
uint64_t fetch_background_transport_enqueue_hop_stream(
    const char *url, const FetchRequest *request,
    size_t maximum_bytes, long timeout_ms,
    FetchBackgroundEnqueueStatus *status);
/* A hop of a request the browser thread blocks on (a sync XHR, its CORS
   preflight, a module import). Besides the descriptors every request
   shares it may take the one kept free for such hops: a descriptor frees
   only when its owning scheduler is pumped, and the blocking wait pumps
   only its own (src/fetch/background_slot_policy.h). */
uint64_t fetch_background_transport_enqueue_blocking_hop_stream(
    const char *url, const FetchRequest *request,
    size_t maximum_bytes, long timeout_ms,
    FetchBackgroundEnqueueStatus *status);
bool fetch_background_transport_hop_supported(
    const char *url, const FetchRequest *request,
    size_t maximum_bytes, long timeout_ms);
/* The same single hop with the foreground-media slot priority and a chosen
   publication quantum: a 3xx is returned to the caller unfollowed, whose
   browser-thread policy (fetch_page_redirect_next) decides the next hop. */
uint64_t fetch_background_transport_enqueue_media_hop_stream_sized_diagnosed(
    const char *url, const FetchRequest *request,
    size_t maximum_bytes, long timeout_ms, size_t publication_bytes,
    FetchBackgroundEnqueueStatus *status);
bool fetch_background_transport_progress(
    uint64_t request_id, FetchBackgroundProgress *progress);
bool fetch_background_transport_metrics(
    FetchBackgroundTransportMetrics *metrics);
/* Copies immutable response metadata once the final response headers for the
   current hop are complete. Body ownership and Set-Cookie allocations remain
   with the browser thread and are delivered by the chunk/result APIs. */
bool fetch_background_transport_take_headers(
    uint64_t request_id, FetchResult *metadata);
/* How take_headers_with_cookies handed over the response's own Set-Cookie
   fields. */
typedef enum {
    /* All of them, or as many as the chain's FETCH_RESPONSE_COOKIE_CAPACITY
       left room for (then set_cookies_truncated is set). */
    FETCH_BACKGROUND_COOKIES_HANDED = 0,
    /* A redirect the worker follows itself had more than the capacity. */
    FETCH_BACKGROUND_COOKIES_OVERFLOW,
    /* The budget refused a copy. */
    FETCH_BACKGROUND_COOKIES_MEMORY
} FetchBackgroundCookieHandoff;
/* As take_headers, and also appends the response's own Set-Cookie fields
   (copies from `budget`) to metadata's, so a consumer that commits cookies
   at the header boundary, as a navigation does, has them before the body
   runs. The completed result then carries only fields not handed over
   here. `cookies` receives how the hand-over went. */
bool fetch_background_transport_take_headers_with_cookies(
    uint64_t request_id, Budget *budget, FetchResult *metadata,
    FetchBackgroundCookieHandoff *cookies);
/* The Location of the response whose headers a scheduler hop just took,
   whole, when it has one: the worker keeps it beside the header snapshot,
   which a long one need not fit. The text stays valid until the request is
   released or cancelled; the caller copies it at once. Browser thread. */
bool fetch_background_transport_response_location(
    uint64_t request_id, const char **location);
/* Media-only header view. Consumes the same one-shot header publication as
   take_headers; a caller must select exactly one representation. */
bool fetch_background_transport_take_media_headers(
    uint64_t request_id, FetchBackgroundMediaResponse *metadata);
/* Takes up to capacity bytes from the current published streaming chunk. A
   smaller destination consumes a prefix; the worker remains paused and the
   suffix stays published until a later call drains it. */
bool fetch_background_transport_take_chunk(
    uint64_t request_id, unsigned char *destination,
    size_t capacity, size_t *length);
bool fetch_background_transport_take_fetch_result(
    uint64_t request_id, Budget *budget, FetchResult *result);
bool fetch_background_transport_take_fetch_result_consumed(
    uint64_t request_id, Budget *budget, FetchResult *result,
    size_t consumed_body_bytes);
/* Retires a completed streaming media request without materializing page-only
   response metadata or allocating response-cookie copies. The return value
   has the same success semantics as take_fetch_result_consumed. */
bool fetch_background_transport_take_media_result_consumed(
    uint64_t request_id, FetchBackgroundMediaResponse *result,
    size_t consumed_body_bytes);
/* Fixed-body counterpart used by non-streaming media windows. */
bool fetch_background_transport_take_media(
    uint64_t request_id, unsigned char *destination,
    size_t capacity, FetchBackgroundMediaResponse *result);
bool fetch_background_transport_cancel(
    uint64_t request_id, const char *reason);
/* Browser-thread snapshot of operations that still own worker/curl state.
   Teardown treats each as a network-stack lease; the bounded scan includes
   queued, running, completed-not-retired, and speculative preconnect work. */
size_t fetch_background_transport_active_operations(void);
/* Sleeps only the calling PSP thread; transport continues on its worker. */
void fetch_background_transport_wait(unsigned milliseconds);
/* Browser-owner checkpoint only. Donate a bounded PSP CPU slice during
   connection setup or polling (including lower-priority firmware service).
   No-op on host/inactive; call after input/presentation and cancellation. */
void fetch_background_transport_cooperate(uint64_t now_us);
/* Begin cancellation without waiting, then sample whether every worker/curl
   lease has retired.  Supervisors use this pair to keep teardown pumped. */
void fetch_background_transport_request_quiesce(void);
bool fetch_background_transport_is_quiesced(void);
/* One-shot ENETDOWN-class hint. Callers must confirm with an APCTL/interface
   probe before changing stack state; an origin/CDN failure is not proof. */
bool fetch_background_transport_take_network_regression_hint(void);
/* Supervisor-owned admission gate. Existing operations may drain after it
   closes; new transport leases are refused. */
void fetch_background_transport_set_admission(bool open);
/* Browser-thread lifecycle gate. Calls are idempotent; the route owner keeps
   it asserted across pipeline rebuilds and releases it only on route exit. */
void fetch_background_transport_set_media_priority(bool active);
/* Compatibility wrapper: request cancellation and wait for bounded time. */
bool fetch_background_transport_quiesce(unsigned timeout_ms);
/* Controlled-exit teardown. Must run before the owning Budget is destroyed. */
bool fetch_background_transport_shutdown(unsigned timeout_ms);

/*
 * Bounded full-duplex WebSocket lane. Policy and credential preparation stay
 * on the browser thread; the owned PSP transport deep-copies the resulting
 * immutable fields before DNS/TCP/TLS and framing move to its existing
 * worker. At most one event is published per socket, which deliberately
 * applies receive-side backpressure instead of growing a page-controlled
 * queue. Host transports expose this as unavailable; deterministic runtime
 * tests use the JavaScript native seam rather than live sockets.
 */
#define FETCH_WEBSOCKET_LIMIT 2u
#define FETCH_WEBSOCKET_MESSAGE_LIMIT (64u * 1024u)
#define FETCH_WEBSOCKET_PROTOCOLS_LIMIT 512u
#define FETCH_WEBSOCKET_CLOSE_REASON_LIMIT 123u

typedef enum {
    FETCH_WEBSOCKET_EVENT_NONE = 0,
    FETCH_WEBSOCKET_EVENT_OPEN,
    FETCH_WEBSOCKET_EVENT_MESSAGE_TEXT,
    FETCH_WEBSOCKET_EVENT_MESSAGE_BINARY,
    FETCH_WEBSOCKET_EVENT_DRAIN,
    FETCH_WEBSOCKET_EVENT_CLOSE
} FetchWebSocketEventKind;

typedef struct {
    FetchWebSocketEventKind kind;
    size_t length;
    size_t sent_bytes;
    size_t reason_length;
    uint16_t close_code;
    bool was_clean;
    char protocol[128];
    char reason[FETCH_WEBSOCKET_CLOSE_REASON_LIMIT + 1u];
} FetchWebSocketEvent;

typedef enum {
    FETCH_WEBSOCKET_CLOSE_PAYLOAD_VALID = 0,
    FETCH_WEBSOCKET_CLOSE_PAYLOAD_PROTOCOL_ERROR,
    FETCH_WEBSOCKET_CLOSE_PAYLOAD_INVALID_UTF8,
    FETCH_WEBSOCKET_CLOSE_PAYLOAD_INCOMPLETE
} FetchWebSocketClosePayloadStatus;

typedef struct {
    uint16_t code;
    bool has_code;
    size_t reason_length;
    char reason[FETCH_WEBSOCKET_CLOSE_REASON_LIMIT + 1u];
} FetchWebSocketClosePayload;

typedef struct {
    size_t length;
    bool active;
    unsigned char bytes[125u];
} FetchWebSocketCloseAccumulator;

/* Pure browser-thread admission boundary shared by the PSP sink and host
   security tests. websocket_url is canonicalized and bound to the prepared
   HTTP(S) page target before CSP/mixed-content policy and PNA are derived.
   The worker must receive only admitted_url and protect_private_network. */
bool fetch_websocket_prepare_admission(
    const char *websocket_url, const FetchRequest *request,
    char admitted_url[TILEFINCH_URL_SERIALIZED_LIMIT],
    bool *protect_private_network);
/* Whole-message validation used before an RFC 6455 text message crosses
   from the native transport into JavaScript. */
bool fetch_websocket_text_payload_valid(
    const unsigned char *payload, size_t length);
/* Bounded RFC 6455 close-payload parser. Feed it only a complete control-frame
   payload; callers must wait for the transport's bytesleft to reach zero. */
FetchWebSocketClosePayloadStatus fetch_websocket_close_payload_parse(
    const unsigned char *payload, size_t length,
    FetchWebSocketClosePayload *parsed);
FetchWebSocketClosePayloadStatus fetch_websocket_close_payload_accumulate(
    FetchWebSocketCloseAccumulator *accumulator,
    const unsigned char *chunk, size_t chunk_length,
    size_t bytes_remaining, FetchWebSocketClosePayload *parsed);

uint64_t fetch_background_websocket_open(
    Budget *budget, const char *url, const FetchRequest *request,
    const char *protocols, long timeout_ms);
bool fetch_background_websocket_send(
    uint64_t socket_id, const unsigned char *data, size_t length,
    bool binary);
bool fetch_background_websocket_close(
    uint64_t socket_id, uint16_t code, const char *reason);
bool fetch_background_websocket_abort(uint64_t socket_id);
bool fetch_background_websocket_cancel(uint64_t socket_id);
bool fetch_background_websocket_take_event(
    uint64_t socket_id, unsigned char *data, size_t capacity,
    FetchWebSocketEvent *event);

typedef struct FetchScheduler FetchScheduler;
typedef struct FetchSchedulerDomain FetchSchedulerDomain;

/*
 * A domain bounds occupied request slots across otherwise independent
 * scheduler views.  A slot remains active while a terminal result is waiting
 * for take/discard, because that result still owns the slot's bounded
 * metadata.  Domains and their telemetry are main-thread objects; individual
 * scheduler views retain their own CURLM and pump order.
 */
typedef struct {
    size_t maximum_active_slots;
    size_t active_slots;
    size_t peak_active_slots;
    size_t rejected_enqueues;
    size_t active_views;
    size_t peak_active_views;
} FetchSchedulerDomainMetrics;

/*
 * Handshake attribution accumulated over completed transport hops.
 * `transfers` counts every successful hop that was classified; a hop is
 * classified only when it reached the HTTP layer over TLS, so a connection
 * that never handshook is not silently filed as "reused".  `measured` is the
 * subset for which the backend supplied usable handshake timing, and the two
 * µs totals are drawn from exactly that subset.  A backend that reports no
 * timing therefore leaves the totals at zero with `measured` zero, which
 * reads as "not measured" rather than "measured as instantaneous".
 */
typedef struct {
    size_t transfers;
    size_t full_handshakes;
    size_t reused_connections;
    size_t measured;
    uint64_t total_handshake_us;
    uint64_t maximum_handshake_us;
} FetchTlsHandshakeCounters;

/* Process-wide totals across synchronous fetches and every scheduler. */
void fetch_tls_handshake_counters(FetchTlsHandshakeCounters *counters);
void fetch_tls_handshake_counters_reset(void);
/*
 * Renders the counters as one lowercase key=value fragment in the transport
 * log convention, without a trailing newline.  Unmeasured totals render as
 * "absent" rather than "0" so a log line never implies a measurement that
 * was not taken.  Returns false if the buffer is too small.
 */
bool fetch_tls_handshake_counters_format(
    const FetchTlsHandshakeCounters *counters, char *output,
    size_t output_size);

/*
 * Speculative preconnect (docs/engineering/PSP_TRANSPORT.md).
 *
 * A HOME tile that holds focus during the user's think-time is a host they are
 * about to open.  fetch_preconnect begins a single speculative TCP+TLS
 * connection to that host and completes one HEAD request without a response
 * body. Unlike CURLOPT_CONNECT_ONLY, completing a normal HTTP request returns
 * the live socket to curl's shared connection pool for the real navigation.
 * The bounded TLS session store can also preserve its session across boots.
 * On PSP the shared transport worker owns this request through a dedicated
 * compact descriptor; it does not consume or reduce the six response lanes.
 *
 * Privacy: the PSP caller restricts this to the built-in, adapter-owned
 * destination. Bookmarks and page-supplied hosts never receive
 * speculative authority.
 *
 * These counters describe preconnect activity itself; the navigation-side
 * payoff (a reused/resumed connection on the real fetch) is reported by the
 * FetchTlsHandshakeCounters above.
 *   started   - a new speculative connection was initiated.
 *   completed - the bodyless HTTP request finished; the live connection is
 *               eligible for reuse.
 *   reused    - a preconnect request was satisfied by the speculative
 *               connection already outstanding/warm for that same host, so no
 *               new socket was opened.
 *   cancelled - an in-flight (not-yet-completed) speculative connection was
 *               torn down before it finished (focus moved, quiesce, teardown).
 */
typedef struct {
    size_t started;
    size_t completed;
    size_t reused;
    size_t cancelled;
} FetchPreconnectCounters;

void fetch_preconnect_counters(FetchPreconnectCounters *counters);
void fetch_preconnect_counters_reset(void);

/*
 * Begins at most one speculative connection to the host of url_or_host (a full
 * URL or a bare host; only the scheme/host/port are used).  budget must be the
 * same page budget the browser's navigation transport uses, because the
 * speculative handle shares its DNS, connection, and TLS-session state with
 * later real requests. Returns true when a speculative connection is
 * outstanding for that host afterward -- freshly started, or already warm (a
 * "reused" no-op).  Inert (returns false) when the transport runtime is
 * unavailable, when handle creation fails (e.g. a build without an HTTP
 * client), or when the input is empty or not http(s).  Only one connection is
 * ever outstanding: a request for a different host replaces the current one.
 */
bool fetch_preconnect(const char *url_or_host, Budget *budget);

/* Tears down any outstanding speculative connection now.  reason is for the
   validation log only.  A no-op when nothing is outstanding. */
void fetch_preconnect_cancel(const char *reason);

/* Observes the outstanding worker-owned speculative connection on PSP, or
   drives the deterministic cooperative fallback on host builds. Its
   DNS/TCP/TLS attempt carries an eight-second total deadline; expiry is a
   transparent miss, never a navigation failure. Safe (and cheap) to call at
   every cooperative checkpoint; a no-op once the connection has completed or
   when none is outstanding. */
void fetch_preconnect_pump(void);

/* True while a speculative connection is outstanding or parked warm. */
bool fetch_preconnect_active(void);
/* True only while DNS/TCP/TLS/HTTP work is still in flight. A completed warm
   connection remains active but must not suppress unrelated idle work. */
bool fetch_preconnect_in_flight(void);

/*
 * Pure dwell/eligibility state machine for the HOME preconnect call site,
 * factored out of the PSP-only input path so its bounds are host-testable.
 * It owns no transport; it only decides, per frame, what the caller must do.
 *
 * `eligible` folds every start precondition the caller can see: the HOME
 * surface is active, a preconnectable tile holds focus, the network is READY,
 * the app is not quiescing/suspending, and there is no budget pressure.
 * `tile_key` identifies the focused target (a stable hash of its host) so a
 * focus move between two tiles of the same host does not restart the dwell.
 * `elapsed_ms` is the frame delta; `dwell_threshold_ms` is the settle time
 * (~300 ms) a tile must hold focus before its connection is worth opening.
 */
typedef struct {
    bool armed;          /* a tile is currently accumulating dwell time */
    bool started;        /* START was already emitted this dwell episode */
    uint32_t tile_key;   /* identity of the dwelled target */
    uint32_t elapsed_ms; /* accumulated dwell time on the current target */
} FetchPreconnectDwell;

typedef enum {
    /* Nothing to do this frame. */
    FETCH_PRECONNECT_DWELL_IDLE = 0,
    /* Tear down the outstanding speculative connection (focus left a settled
       tile, moved to another, or the caller became ineligible). */
    FETCH_PRECONNECT_DWELL_CANCEL,
    /* The dwell is satisfied: start the speculative connection now. */
    FETCH_PRECONNECT_DWELL_START
} FetchPreconnectDwellAction;

FetchPreconnectDwellAction fetch_preconnect_dwell_step(
    FetchPreconnectDwell *dwell, bool eligible, uint32_t tile_key,
    uint32_t elapsed_ms, uint32_t dwell_threshold_ms);

/* Convenience hash for deriving a dwell tile_key from a resolved URL/host. A
   zero result is remapped so it never collides with the "no target" sentinel
   callers may use. */
uint32_t fetch_preconnect_tile_key(const char *url_or_host);

typedef enum {
    FETCH_INJECT_NONE = 0,
    FETCH_INJECT_TIMEOUT,
    FETCH_INJECT_TLS,
    FETCH_INJECT_REDIRECT,
    FETCH_INJECT_TRUNCATED,
    FETCH_INJECT_CANCELLED
} FetchInjectedFailure;

/* Deterministic, one-shot lab fault injection. It never fabricates success. */
void fetch_inject_failure_once(FetchInjectedFailure failure);

bool fetch_url(Budget *budget, const char *url, size_t maximum_bytes,
               long timeout_ms, FetchResult *result);
bool fetch_url_cancelable(Budget *budget, const char *url,
                          size_t maximum_bytes, long timeout_ms,
                          FetchCancelCallback cancel, void *cancel_opaque,
                          FetchResult *result);
bool fetch_request_cancelable(Budget *budget, const char *url,
                              const FetchRequest *request,
                              size_t maximum_bytes, long timeout_ms,
                              FetchCancelCallback cancel,
                              void *cancel_opaque, FetchResult *result);
/* Performs exactly one HTTP transaction. A redirect response is returned to
   the caller with its Location metadata and is never followed. This narrow
   host/lab primitive is used by the credentialless trace acquisition tool;
   ordinary browser fetches must continue to use fetch_request_cancelable(). */
bool fetch_request_single_hop(
    Budget *budget, const char *url, const FetchRequest *request,
    size_t maximum_bytes, long timeout_ms, FetchResult *result);
bool fetch_request_stream_cancelable(
    Budget *budget, const char *url, const FetchRequest *request,
    size_t maximum_bytes, long timeout_ms, FetchCancelCallback cancel,
    void *cancel_opaque, const FetchStreamOptions *stream,
    FetchStreamMetrics *metrics, FetchResult *result);
/*
 * Selects an explicit PEM trust bundle for subsequent HTTPS transfers.
 * Passing NULL or an empty string restores libcurl's platform default.
 * The value is process-global like libcurl initialization and cannot change
 * while a scheduler or synchronous transfer owns the transport.
 */
bool fetch_set_ca_bundle_path(const char *path);
/*
 * Selects a user-supplied bundle that the caller validated, by the SHA-256
 * of the exact bytes it validated. The transport trusts the file only if the
 * bytes it loads have that digest; if the file cannot be read or differs, it
 * loads the bundle configured before this call (the bundled roots) instead,
 * and fetch_ca_bundle_pinned() turns false. Nothing unvalidated is trusted:
 * when the earlier bundle cannot be loaded either, HTTPS fails closed. Same
 * lifetime rule as fetch_set_ca_bundle_path, which clears the pin.
 */
bool fetch_set_pinned_ca_bundle_path(
    const char *path, const uint8_t digest[TILEFINCH_CA_BUNDLE_SHA256_BYTES]);
/* True while a pinned bundle is configured and has not been refused. */
bool fetch_ca_bundle_pinned(void);
/* While a bundle is pinned, the digest it was pinned by: the only bytes
   the transport will accept from the pinned file, whether or not it has
   loaded them yet (the load is lazy; fetch_ca_bundle_identity answers only
   after it). False when no pin is configured or it was refused. */
bool fetch_ca_bundle_pinned_digest(
    uint8_t digest[TILEFINCH_CA_BUNDLE_SHA256_BYTES]);
const char *fetch_ca_bundle_path(void);
/* Eagerly loads the configured bundle into its bounded immutable cache.
   Ordinary browsing remains lazy; validation may call this before creating
   a background transport worker whose filesystem context is more limited. */
bool fetch_prepare_ca_bundle(void);
/* Owner-thread preparation only; does not contact a server. Each PSP call
   opens, reads at most 4 KiB, or validates/publishes the fixed-size bundle.
   A demand load may finish an in-progress preparation synchronously. */
bool fetch_prepare_ca_bundle_step(bool *complete);
void fetch_cancel_ca_bundle_preparation(void);
bool fetch_prepare_tls_session_store(void);
/* Available after the first HTTPS request has loaded the configured blob.
   Computing the digest piggybacks on that one read; diagnostics never reopen
   roots.pem. */
bool fetch_ca_bundle_identity(
    uint32_t *version, size_t *length,
    uint8_t digest[TILEFINCH_CA_BUNDLE_SHA256_BYTES]);
/*
 * Selects the on-stick file backing cross-boot TLS session resumption
 * (docs/engineering/PSP_TRANSPORT.md). Transport teardown
 * updates a bounded in-memory generation; controlled exit/suspend flushes it
 * here, so scheduler churn never performs Memory Stick I/O. The blobs are
 * resumption secrets: stick-only, cleared by CLEAR HTTP CACHES.
 * Passing NULL or an empty string disables the store. Like the CA bundle, the
 * value is process-global and cannot change while the transport is owned.
 */
bool fetch_set_tls_session_store_path(const char *path);
const char *fetch_tls_session_store_path(void);
/* Controls only import/export to the cross-boot store. Disabling removes the
   persisted generation but deliberately leaves live connections and curl's
   process-local TLS cache alone. */
bool fetch_set_tls_session_persistence_enabled(bool enabled);
bool fetch_tls_session_persistence_enabled(void);
bool fetch_tls_session_store_flush(void);
bool fetch_tls_session_store_clear(void);
const char *fetch_transport_version(void);
const char *fetch_transport_tls_version(void);
const char *fetch_transport_http2_version(void);
bool fetch_transport_http2_available(void);
const char *fetch_http_version_name(long negotiated_http_version);
FetchScheduler *fetch_scheduler_create(Budget *budget,
                                       size_t maximum_concurrent,
                                       size_t maximum_reserved_bytes);
/* Diagnostic form used at user-visible navigation boundaries. The ordinary
   constructor remains the compact API for callers whose enclosing subsystem
   already has a more specific error contract. */
FetchScheduler *fetch_scheduler_create_ex(
    Budget *budget, size_t maximum_concurrent,
    size_t maximum_reserved_bytes, char *error, size_t error_size);
FetchSchedulerDomain *fetch_scheduler_domain_create(
    Budget *budget, size_t maximum_active_slots);
FetchSchedulerDomain *fetch_scheduler_domain_retain(
    FetchSchedulerDomain *domain);
void fetch_scheduler_domain_release(FetchSchedulerDomain *domain);
bool fetch_scheduler_domain_metrics(
    const FetchSchedulerDomain *domain,
    FetchSchedulerDomainMetrics *metrics);
FetchScheduler *fetch_scheduler_create_in_domain(
    FetchSchedulerDomain *domain, size_t maximum_concurrent,
    size_t maximum_reserved_bytes);
/* A held domain admits no new request on any of its schedulers: enqueue
   refuses ("page network held") and fetch_scheduler_enqueue_would_block
   reports backpressure, so callers that defer on it keep their requests
   queued until the hold is released. Requests already admitted are not
   touched; the holder cancels or requeues those itself. */
void fetch_scheduler_domain_set_held(FetchSchedulerDomain *domain,
                                     bool held);
bool fetch_scheduler_held(const FetchScheduler *scheduler);
/* Page-resource views may be empty. Retain their bounded scheduling state
   now, but acquire curl/worker state only for the first accepted request.
   A refused transport setup leaves the view reusable for a later retry. */
FetchScheduler *fetch_scheduler_create_deferred_in_domain(
    FetchSchedulerDomain *domain, size_t maximum_concurrent,
    size_t maximum_reserved_bytes);
/* PSP native-service transport is opt-in per scheduler. Replay/host builds
   remain deterministic and report false. This lets top-level navigation move
   first without silently reducing the wider page-resource concurrency. */
bool fetch_scheduler_enable_background_transport(
    FetchScheduler *scheduler, bool enabled);
/* Page media ranges: issue this scheduler's worker hops with the
   foreground-media descriptor priority (the two descriptors reserved while a
   player route is active) and the given publication quantum, so a busy page
   cannot starve its own selected video. The browser-thread hop policy is
   unchanged. Zero restores ordinary page hops. Only while idle. */
bool fetch_scheduler_set_background_media_hops(
    FetchScheduler *scheduler, size_t publication_bytes);
uint64_t fetch_scheduler_enqueue(FetchScheduler *scheduler, const char *url,
                                 const FetchRequest *request,
                                 size_t maximum_bytes, long timeout_ms);
uint64_t fetch_scheduler_enqueue_stream(
    FetchScheduler *scheduler, const char *url, const FetchRequest *request,
    size_t maximum_bytes, long timeout_ms,
    const FetchStreamOptions *stream);
/*
 * Reports transient scheduler backpressure for a request that could fit
 * after currently owned slots or reservations are released. Invalid or
 * intrinsically oversized requests return false so callers do not retry
 * them forever.
 */
bool fetch_scheduler_enqueue_would_block(
    const FetchScheduler *scheduler, size_t maximum_bytes);
const char *fetch_scheduler_last_error(const FetchScheduler *scheduler);
size_t fetch_scheduler_pump(FetchScheduler *scheduler,
                            size_t maximum_completions,
                            unsigned maximum_wait_ms);
size_t fetch_scheduler_pump_bounded(
    FetchScheduler *scheduler, size_t maximum_completions,
    unsigned maximum_wait_ms, const FetchPumpQuota *quota,
    FetchPumpMetrics *metrics);
bool fetch_scheduler_take(FetchScheduler *scheduler, uint64_t request_id,
                          bool *success, FetchResult *result);
bool fetch_scheduler_take_stream(
    FetchScheduler *scheduler, uint64_t request_id, bool *success,
    FetchStreamMetrics *metrics, FetchResult *result);
bool fetch_scheduler_stream_metrics(
    const FetchScheduler *scheduler, uint64_t request_id,
    FetchStreamMetrics *metrics);
bool fetch_scheduler_request_progress(
    const FetchScheduler *scheduler, uint64_t request_id,
    FetchRequestProgress *progress);
/* The response of a body_on_arrival request whose headers are final and whose
   body has not ended: its metadata, and in data the bytes that have arrived
   and were not consumed. NULL for any other state, and while a trace records
   or replays, whose bodies are whole. The scheduler keeps it. */
const FetchResult *fetch_scheduler_partial_result(
    FetchScheduler *scheduler, uint64_t request_id);
/* Drops the first `length` of those bytes; fetch_scheduler_take returns the
   rest. The transport waits while the unconsumed ones fill half the request's
   maximum, which so bounds what is unread, not the whole body. */
void fetch_scheduler_partial_consume(
    FetchScheduler *scheduler, uint64_t request_id, size_t length);
/* The caller takes the body whole after all, within that maximum. */
void fetch_scheduler_partial_decline(
    FetchScheduler *scheduler, uint64_t request_id);
/* How far a request the scheduler still holds has got along its redirect
   chain (FetchChainFacts), and the status of the last response it saw: a
   running request's counts as if it ended now, a completed one's as it
   ended. False when the scheduler holds no such request. */
bool fetch_scheduler_request_chain(
    const FetchScheduler *scheduler, uint64_t request_id,
    FetchChainFacts *chain, long *status_code);
bool fetch_scheduler_request(FetchScheduler *scheduler, const char *url,
                             const FetchRequest *request,
                             size_t maximum_bytes, long timeout_ms,
                             FetchResult *result);
/* fetch_scheduler_request for a request the calling thread blocks on (a
   sync XHR, its CORS preflight, a module import). It may take the one slot
   reserved past the scheduler's cap and its domain's, and its worker hops
   the descriptor kept for them, so a page's own requests holding every
   slot or descriptor cannot keep it waiting: nothing frees those while
   this thread waits. One blocking request at a time takes the reserve; a
   second competes for ordinary capacity. The byte pool is not reserved
   (fetch_scheduler_wait_for_blocking_capacity). On refusal result->error
   holds the scheduler's reason. */
bool fetch_scheduler_request_blocking(
    FetchScheduler *scheduler, const char *url, const FetchRequest *request,
    size_t maximum_bytes, long timeout_ms, FetchResult *result);
/* Cumulative owner time blocked in synchronous fetch waits (see
   fetch_scheduler_wait) and their count; fetch_sync_wait_note adds one wait
   measured by a caller (the script loader's byte-pool capacity wait). */
void fetch_sync_wait_note(uint64_t elapsed_us);
void fetch_sync_wait_totals(uint64_t *us, uint64_t *count);
/* How a blocking caller's wait for room in its scheduler ended. */
typedef enum {
    FETCH_BLOCKING_WAIT_READY = 0,
    /* The page domain is held (fetch_scheduler_domain_set_held). */
    FETCH_BLOCKING_WAIT_HELD,
    /* Only an owner's take could make room: a request slot is the blocker,
       or the byte pool is held by results that are no longer in flight. No
       owner takes while this thread waits, so nothing was waited for. */
    FETCH_BLOCKING_WAIT_FULL,
    /* The byte pool stayed full for the whole bound. */
    FETCH_BLOCKING_WAIT_TIMED_OUT,
    /* tilefinch_platform_cooperate refused (the frontend cancelled). */
    FETCH_BLOCKING_WAIT_CANCELLED
} FetchBlockingWait;
/* The shared wait of a request the calling thread blocks on (a sync XHR, its
   CORS preflight, a module import) before fetch_scheduler_request_blocking.
   Judges room as that admission does (the reserved slot included). Waits
   only when the byte pool is the blocker and this scheduler has work in
   flight whose completion returns unused reservation; pumps this scheduler
   and cooperates each turn, sleeping about 2 ms after a turn that made no
   progress, for at most limit_us. Counted by fetch_sync_wait_note. */
FetchBlockingWait fetch_scheduler_wait_for_blocking_capacity(
    FetchScheduler *scheduler, size_t maximum_bytes, uint64_t limit_us);
/* Waits for a request enqueued earlier, pumping the scheduler with the same
   cooperation as fetch_scheduler_request, and takes its result. */
bool fetch_scheduler_wait(FetchScheduler *scheduler, uint64_t request_id,
                          FetchResult *result);
bool fetch_scheduler_cancel(FetchScheduler *scheduler, uint64_t request_id,
                            const char *reason);
/* Completes every active request as cancelled while retaining each result
   for its ordinary owner to consume and reject. Returns the requests closed. */
size_t fetch_scheduler_cancel_all(
    FetchScheduler *scheduler, const char *reason);
/* Releases a completed/cancelled result in place without copying its bounded
   response object into caller storage. Useful on teardown and OOM paths. */
bool fetch_scheduler_discard(FetchScheduler *scheduler,
                             uint64_t request_id);
/* Give up the owner's handle, whether still running or already complete.
   Unlike cancel alone, no result is left to collect. Never allocates. */
void fetch_scheduler_release_request(FetchScheduler *scheduler,
                                     uint64_t *request_id, const char *reason);
size_t fetch_scheduler_pending(const FetchScheduler *scheduler);
/* An owner that gives a request up while still wanting its response (an
   image job released for a relayout) parks it under `key` instead of
   cancelling it: the transfer runs on, and the next owner asking for the
   same key adopts it (fetch_scheduler_adopt) instead of starting it again.
   A parked request nobody adopts within FETCH_SCHEDULER_PARK_PUMPS pumps
   (fetch_scheduler_release_parked counts the turns that do not pump), or
   whose slot or bytes a new request needs, is cancelled and released.
   Refused (the caller cancels) for a stream, the blocking slot, a failed
   result, or a replayed record its capture saw cancelled. */
#define FETCH_SCHEDULER_PARK_PUMPS 64u
bool fetch_scheduler_park(FetchScheduler *scheduler, uint64_t request_id,
                          uint64_t key);
/* The parked request for `key`, now the caller's to take or cancel, when it
   is for the same logical URL and was made with the same initiator,
   top-level URL and Content-Security-Policy as `request`; 0 otherwise. One
   that failed, or whose response bound exceeds `limit`, is released. */
uint64_t fetch_scheduler_adopt(FetchScheduler *scheduler, uint64_t key,
                               const char *url, const FetchRequest *request,
                               size_t limit);
/* Memory pressure (`all`): releases every parked request, returning the
   body bytes they held. Otherwise one host turn for a scheduler that was
   not pumped (nothing else in flight): it ages the parked requests as a
   pump would and releases the expired ones. */
size_t fetch_scheduler_release_parked(FetchScheduler *scheduler, bool all);
/* The response body bytes the parked requests hold. */
size_t fetch_scheduler_parked_bytes(const FetchScheduler *scheduler);
/* Whether request `request_id` has a complete result waiting to be taken:
   fetch_scheduler_take would return it now. */
bool fetch_scheduler_request_complete(const FetchScheduler *scheduler,
                                      uint64_t request_id);
/* Handshake attribution for the transport hops this scheduler completed. */
bool fetch_scheduler_tls_handshake_counters(
    const FetchScheduler *scheduler, FetchTlsHandshakeCounters *counters);
void fetch_set_blocked_origins(const char *const *hosts, size_t count);
bool fetch_origin_blocked(const char *url);
bool fetch_url_names_local_network(const char *url);
void fetch_scheduler_debug_dump(const FetchScheduler *scheduler,
                                const char *label);
void fetch_scheduler_reservation_state(const FetchScheduler *scheduler,
                                       size_t *reserved_bytes,
                                       size_t *maximum_reserved_bytes,
                                       size_t *domain_active_slots,
                                       size_t *domain_maximum_slots);
/* Reports whether `maximum_bytes` would be accepted by the byte pool right
   now AND still leave `reserve_bytes` of it free afterwards. Every request
   reserves its whole declared limit from enqueue until completion, so a
   speculative lane that only asks "does it fit" can consume the room an
   authoritative fetch is about to need. Speculation passes the headroom it
   must preserve; `reserve_bytes == 0` is the plain enqueue question. */
bool fetch_scheduler_reservation_available(const FetchScheduler *scheduler,
                                           size_t maximum_bytes,
                                           size_t reserve_bytes);
bool fetch_scheduler_uses_virtual_replay(const FetchScheduler *scheduler);
void fetch_scheduler_destroy(FetchScheduler *scheduler);
/* Ordinary PSP builds omit capture/replay. These entry points then refuse
   with an explanatory error, without accessing files or changing sessions;
   active/statistics queries report inactive/zero. Host and validation
   builds retain it by default. */
bool fetch_trace_capture_begin(const char *directory, char *error,
                               size_t error_size);
/* Arms capture to begin immediately before the Nth top-level document
   request. Preparatory traffic remains live and unrecorded; activation writes
   a redacted cookie-jar seed before record 0000. */
bool fetch_trace_capture_arm_top_level(
    const char *directory, size_t request_ordinal,
    char *error, size_t error_size);
bool fetch_trace_replay_begin(const char *directory, char *error,
                              size_t error_size);
/* Lab-only response replay for visual comparisons. Unlike the strict API
   above, this mode selects a retained response by method plus normalized
   request URL and deliberately ignores the captured request-header shape.
   Where request-body authority is retained, non-GET/HEAD routes also match
   its length and hash before ranking. Legacy body-less fixtures and explicit
   body/UUID diagnostic waivers retain their prior compatibility behavior.
   Successful nonzero HTTP records outrank retained HTTP and status-zero
   failures. The highest-rank records are claimed in record order and fail
   closed after exhaustion; a singleton is reusable. Integrity-valid retained
   failures are matched rejections and never expose their body or cookies.
   Production behavior and ordinary replay tests continue to use the strict
   API. */
bool fetch_trace_replay_begin_response_keyed(
    const char *directory, char *error, size_t error_size);
#define FETCH_TRACE_RESPONSE_KEY_ROUTE_SELECTION_VERSION \
    "ranked-occurrence-v2"
typedef struct {
    bool response_keyed;
    size_t record_count;
    size_t claimed_record_count;
    size_t request_count;
    size_t matched_request_count;
    size_t served_request_count;
    /* Matched records which completed as integrity-valid retained failures or
       whose successful response was withheld by browser policy. */
    size_t rejected_request_count;
    size_t unmatched_request_count;
    size_t conflicting_request_count;
    size_t invalid_route_request_count;
    size_t request_shape_mismatch_count;
    /* A highest-rank singleton is reusable for every matching request.
       Multiple highest-rank records are claimed once each in record order;
       exhaustion is a fail-closed route conflict. */
    size_t occurrence_claim_count;
    size_t reusable_claim_count;
    size_t occurrence_exhausted_count;
    /* Media replay: requests the background-transport replay lane took and
       served, Range requests answered by a window of a stored body, and
       media requests served through an effective-URL or query alias. Media
       records are reusable (reusable_claim_count). */
    size_t media_lane_request_count;
    size_t media_lane_served_count;
    size_t range_slice_count;
    size_t media_alias_count;
} FetchTraceReplayStats;
/* Read-only lab diagnostics for an active replay. claimed_record_count counts
   unique record IDs, while reusable_claim_count can resolve one claimed ID
   repeatedly. A rejected request either reproduced an integrity-valid
   retained failure or matched a successful retained record whose response
   browser policy withheld. Every response-keyed request has exactly one of
   the matched, unmatched, conflicting, or invalid terminal outcomes. */
bool fetch_trace_replay_stats(FetchTraceReplayStats *stats);
/* O(1) served_request_count of the active replay (0 without one), for the
   tilefinch-work record. */
size_t fetch_trace_replay_served_count(void);
/* Cumulative replay file I/O since the replay began: opens (metadata and
   bodies), reads, bytes and microseconds spent in them. Diagnostics only. */
void fetch_trace_replay_io(uint64_t *opens, uint64_t *reads,
                           uint64_t *bytes, uint64_t *us);

#if !defined(__PSP__)
/* Host recording (the lab's record-page-media): while an HTTP capture is
   active, let page media fetch through the background-transport API, each
   request performed synchronously through the captured fetch path, so the
   capture holds exactly the media requests a device replay will make. A
   nonzero byte_limit bounds the captured media bytes. False when enabling
   without an active capture. */
bool fetch_trace_media_capture(bool enabled, uint64_t byte_limit);
uint64_t fetch_trace_media_captured_bytes(void);
#endif
/* True while a hermetic HTTP replay is active.  Consumers may treat
   stale cache entries as authoritative: revalidating against a trace
   whose records are already claimed can only fail, and replay time is
   logical anyway. */
bool fetch_trace_replay_active(void);
/* An HTTP trace is recording or replaying. The background transport neither
   records nor replays, so work that needs it stays off the network then. */
bool fetch_trace_active(void);
/* Memory-study diagnostics (TILEFINCH_MEMORY_DIAGNOSTICS builds): the
   shared curl allocation pool's metrics (limit = its Budget reservation,
   peak = in-use high-water). True while curl is live; afterwards the last
   metrics taken at cleanup and false. */
bool fetch_curl_pool_metrics(BudgetConcurrentPoolMetrics *metrics);
/* Validation builds on PSP: new TLS connections configured, and leaf
   certificates verified. A resumed handshake verifies no certificate, so
   the difference counts resumptions. Zeros elsewhere. */
void fetch_tls_resumption_counters(unsigned *connections,
                                   unsigned *certificates);
/* Validation builds: leaf certificates verified for googlevideo hosts. Media
   handshakes (transport probe) minus this is the media resumption count. */
unsigned fetch_tls_media_certificates(void);
/* Validation builds on PSP: log libcurl's cached TLS sessions. */
void fetch_tls_session_census(void);
bool fetch_trace_replay_record_was_claimed(size_t sequence);
/* Applies an optional redacted initial cookie seed from an active replay to
   the empty session. Legacy traces without a seed are a successful no-op. */
bool fetch_trace_replay_seed_session(
    struct BrowserSession *session, char *error, size_t error_size);
void fetch_trace_end(void);
bool fetch_trace_clock_origin_ms(uint64_t *origin_ms);
/* Explicit trace-only civil-time snapshot. Monotonic replay time still
   advances, and traces without this declaration retain per-call wall time. */
bool fetch_trace_fixed_wall_clock(void);
FetchResult *fetch_result_create(Budget *budget);
/* Converts an owned response payload to the main-thread immutable shared-body
   representation in place.  Existing shared results are accepted only when
   their pointer/length invariant is intact.  The payload remains owned by the
   FetchResult until its shared_body reference is retained or transferred.
   The payload may relocate even on failure (a shrink can succeed before the
   shared-body descriptor is refused); reacquire borrowed pointers afterward. */
bool fetch_result_share_body(FetchResult *result);
/* Whether result answers request_url from another URL: a followed
   redirect, or a recorded response whose effective URL differs. */
bool fetch_result_was_redirected(const FetchResult *result,
                                 const char *request_url);
void fetch_result_destroy(FetchResult *result);
void fetch_result_free(FetchResult *result);
bool fetch_resolve_url(const char *base_url, const char *reference,
                       char *output, size_t output_size);
bool fetch_response_header_value(const FetchResult *result,
                                 const char *name,
                                 char *output, size_t output_size);
/* Authorizes one completed final response for its typed page-resource sink.
   cors_validated may be true only when the transport enforced CORS for this
   exact final response. mime_matches_destination is supplied by the owning
   decoder/compiler; modules should also set require_strict_mime because their
   MIME check is unconditional. Classic scripts and styles become strict when
   X-Content-Type-Options is `nosniff`. No allocation or page-visible work is
   performed. */
bool fetch_resource_grant_create(
    const FetchResult *result, const TilefinchRequestContext *context,
    bool cors_validated, bool mime_matches_destination,
    bool require_strict_mime, TilefinchResourceGrant *grant,
    TilefinchResourceDeniedReason *denied_reason);
/* Rebuilds authority for a 304 by applying any security fields present on
   the 304 over the cached representation's normalized grant. The previous
   grant is fallback metadata, never the returned authority itself. */
bool fetch_resource_grant_revalidate_304(
    const FetchResult *result, const TilefinchRequestContext *context,
    const TilefinchResourceGrant *previous_grant, bool cors_validated,
    bool mime_matches_destination, bool require_strict_mime,
    TilefinchResourceGrant *grant,
    TilefinchResourceDeniedReason *denied_reason);
/* Reads the dedicated Referrer-Policy metadata accumulated from every field
   in wire order. Legacy replay/synthetic results without that metadata fall
   back to the bounded response-header snapshot. On success, header_present
   reports whether the field occurred at all and policy holds the last
   recognized token, normalized to lowercase. A present field with only empty
   or unknown tokens succeeds with an empty policy. */
bool fetch_response_referrer_policy(
    const FetchResult *result, bool *header_present,
    char policy[FETCH_REFERRER_POLICY_LIMIT]);

/* Implements the CORS protocol's response-sharing check.  request_origin is
   the exact serialized Origin value sent on the corresponding request.  A
   wildcard is accepted only when credentials were not included.  Duplicate
   or malformed ACAO/ACAC fields fail closed. */
bool fetch_cors_response_allows(const FetchResult *result,
                                const char *request_origin,
                                bool credentials_included);
static inline const char *fetch_set_cookie_url(const FetchResult *result,
                                                size_t index,
                                                const char *fallback_url)
{
    if (result != NULL && index < result->set_cookie_count
        && index < FETCH_RESPONSE_COOKIE_CAPACITY
        && result->set_cookie_urls[index] != NULL
        && result->set_cookie_urls[index][0] != '\0') {
        return result->set_cookie_urls[index];
    }
    return fallback_url;
}
bool fetch_compute_referrer(const char *document_url,
                            const char *target_url,
                            const char *policy,
                            char *output, size_t output_size);

#endif

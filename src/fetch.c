#include "tilefinch/fetch.h"
#include "tilefinch/content_blocker.h"
#include "tilefinch/content_security_policy.h"
#include "tilefinch/diagnostics.h"
#include "tilefinch/fetch_fault.h"
#include "tilefinch/platform.h"
#include "tilefinch/psp_threads.h"
#include "tilefinch/session.h"
#include "tilefinch/sha256.h"
#include "tilefinch/tls_session_store.h"
#include "tilefinch/url.h"
#include "tilefinch/work_ledger.h"

#include <curl/curl.h>

#include "fetch_redirect_abort.h"
#include "diagnostic_trace.h"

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
#define curl_multi_poll(multi, extra, count, timeout, numfds) \
    curl_multi_wait((multi), (extra), (count), (timeout), (numfds))
#endif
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

#define FETCH_EXTRA_HEADERS_MAX 8192
/* The longest Content-Type fetch_request_validate() admits. The scheduler's
   copy and the PSP worker slot hold the same, so a valid request never
   fails on the worker over its type. */
#define FETCH_REQUEST_CONTENT_TYPE_MAX 255u
#define FETCH_EXTRA_HEADER_LINE_MAX 4096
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

static uint32_t fetch_url_identity_hash(const char *url)
{
    uint32_t hash = UINT32_C(2166136261);
    for (const unsigned char *at = (const unsigned char *) url;
         at != NULL && *at != '\0'; at++) {
        hash ^= *at;
        hash *= UINT32_C(16777619);
    }
    return hash;
}

static uint32_t fetch_redirect_transition_hash(const char *from,
                                               const char *to)
{
    uint32_t hash = fetch_url_identity_hash(from);
    hash ^= UINT8_C(0xff);
    hash *= UINT32_C(16777619);
    if (to != NULL) {
        for (const unsigned char *at = (const unsigned char *) to;
             *at != '\0'; at++) {
            hash ^= *at;
            hash *= UINT32_C(16777619);
        }
    }
    return hash;
}

typedef struct {
    bool required;
    bool blocked;
} FetchPrivateNetworkGuard;

/* The ranges a public page may not reach: this network (0/8), private
   (RFC 1918), shared (100.64/10), loopback, link-local, benchmarking
   (198.18/15), multicast (224/4, where SSDP and mDNS answer from the home
   network) and reserved (240/4, which includes limited broadcast). */
static bool fetch_private_ipv4(const unsigned char address[4])
{
    return address[0] == 0u || address[0] == 10u || address[0] == 127u
        || address[0] >= 224u
        || (address[0] == 100u && (address[1] & 0xc0u) == 0x40u)
        || (address[0] == 169u && address[1] == 254u)
        || (address[0] == 172u && address[1] >= 16u && address[1] <= 31u)
        || (address[0] == 192u && address[1] == 168u)
        || (address[0] == 198u && (address[1] & 0xfeu) == 18u);
}

#if !defined(__PSP__)
static bool fetch_private_ipv6(const unsigned char address[16])
{
    static const unsigned char unspecified[16] = {0};
    static const unsigned char loopback[16] = {
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1
    };
    static const unsigned char mapped_prefix[12] = {
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff
    };
    return memcmp(address, unspecified, sizeof(unspecified)) == 0
        || memcmp(address, loopback, sizeof(loopback)) == 0
        || (address[0] & 0xfeu) == 0xfcu
        || (address[0] == 0xfeu && (address[1] & 0xc0u) == 0x80u)
        || (memcmp(address, mapped_prefix, sizeof(mapped_prefix)) == 0
            && fetch_private_ipv4(address + sizeof(mapped_prefix)));
}
#endif

static bool fetch_private_sockaddr(const struct sockaddr *address)
{
    if (address == NULL) return true;
    if (address->sa_family == AF_INET) {
        const struct sockaddr_in *ipv4 = (const struct sockaddr_in *) address;
        return fetch_private_ipv4((const unsigned char *) &ipv4->sin_addr);
    }
#ifdef AF_INET6
    if (address->sa_family == AF_INET6) {
#if defined(__PSP__)
        /* PSPSDK exposes AF_INET6 but no sockaddr_in6, and the supported PSP
           transport cannot connect IPv6. Treat any such future callback as
           private/blocked rather than guessing at an unavailable layout. */
        return true;
#else
        const struct sockaddr_in6 *ipv6 =
            (const struct sockaddr_in6 *) address;
        return fetch_private_ipv6(
            (const unsigned char *) &ipv6->sin6_addr);
#endif
    }
#endif
    return true;
}


/* The fetch implementation is compiled as one private unit because libcurl
   callbacks and trace replay share bounded state.  Responsibility-specific
   seams keep that state reviewable without exporting it. */
#include "tilefinch/site_identity.h"
#include "tilefinch_test_faults.h"
#include "fetch/policy.inc"
#include "fetch/request_authority.inc"
#include "tilefinch/user_agent.h"
static const char *fetch_effective_user_agent(const FetchRequest *request,
                                               bool mobile_safari)
{
    if (request != NULL && request->user_agent != NULL) {
        return request->user_agent;
    }
    return mobile_safari
        ? "Mozilla/5.0 (iPhone; CPU iPhone OS 18_0 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/18.4 Mobile/15E148 Safari/604.1"
        : TILEFINCH_BROWSER_USER_AGENT;
}

static const char *fetch_accept_encoding(bool mobile_safari)
{
    /* An empty value asks libcurl to advertise every encoding it can decode.
       The diagnostic Safari profile uses an explicit browser-like inventory,
       but it must still be intersected with this libcurl build's decoders. */
    if (!mobile_safari) return "";
    const curl_version_info_data *version =
        curl_version_info(CURLVERSION_NOW);
    long features = version == NULL ? 0 : version->features;
    bool deflate = (features & CURL_VERSION_LIBZ) != 0;
    bool brotli = false;
#if defined(CURL_VERSION_BROTLI)
    brotli = (features & CURL_VERSION_BROTLI) != 0;
#endif
    if (deflate) {
        return brotli ? "gzip, deflate, br" : "gzip, deflate";
    }
    return brotli ? "br" : "identity";
}

#ifdef TILEFINCH_LIBRARY
#include "host_scope.h"
#define HOST_HTTP (tilefinch_host_scope->http.open != NULL)
#else
#define HOST_HTTP false
#endif

/* Build the same request fields for either transport. The host driver
   needs no curl allocation hooks, multi handle or connection cache. */
static bool hop_add_header(Budget *budget, struct curl_slist **headers,
                           const char *value)
{
#ifdef TILEFINCH_LIBRARY
    if (HOST_HTTP) {
        size_t n = strlen(value) + 1;
        if (n > SIZE_MAX - sizeof(struct curl_slist)) return false;
        struct curl_slist *p = budget_malloc(budget, sizeof(*p) + n);
        if (!p) return false;
        p->data = memcpy(p + 1, value, n);
        p->next = NULL;
        while (*headers) headers = &(*headers)->next;
        *headers = p;
        return true;
    }
#else
    (void)budget;
#endif
    struct curl_slist *next = curl_slist_append(*headers, value);
    if (next == NULL) return false;
    *headers = next;
    return true;
}

static bool append_extra_headers(Budget *budget, struct curl_slist **headers,
                                 const char *serialized)
{
    if (serialized == NULL || serialized[0] == '\0') return true;
    if (!serialized_headers_valid(serialized)) return false;
    char *line = budget_malloc(budget, FETCH_EXTRA_HEADER_LINE_MAX);
    if (line == NULL) return false;
    bool ok = true;
    const char *at = serialized;
    while (*at != '\0') {
        const char *end = strchr(at, '\n');
        size_t line_length = end == NULL ? strlen(at) : (size_t) (end - at);
        if (line_length == 0 || line_length >= FETCH_EXTRA_HEADER_LINE_MAX
            || memchr(at, '\r', line_length) != NULL) { ok = false; break; }
        const char *colon = memchr(at, ':', line_length);
        if (colon == NULL || colon == at) { ok = false; break; }
        for (const char *name = at; name < colon; name++) {
            if (!header_name_character((unsigned char) *name)) {
                ok = false;
                break;
            }
        }
        if (!ok) break;
        for (const char *value = colon + 1; value < at + line_length; value++) {
            unsigned char byte = (unsigned char) *value;
            if (byte < 0x20 || byte == 0x7f) {
                ok = false;
                break;
            }
        }
        if (!ok) break;
        memcpy(line, at, line_length);
        line[line_length] = '\0';
        if (!hop_add_header(budget, headers, line)) { ok = false; break; }
        if (end == NULL) break;
        at = end + 1;
    }
    budget_free(budget, line);
    return ok;
}

static bool fetch_serialized_headers_contains_name(
    const char *serialized, const char *wanted)
{
    if (serialized == NULL || wanted == NULL || wanted[0] == '\0') {
        return false;
    }
    size_t wanted_length = strlen(wanted);
    const char *at = serialized;
    while (*at != '\0') {
        const char *end = strchr(at, '\n');
        if (end == NULL) end = at + strlen(at);
        const char *colon = memchr(at, ':', (size_t) (end - at));
        if (colon != NULL && (size_t) (colon - at) == wanted_length
            && strncasecmp(at, wanted, wanted_length) == 0) return true;
        at = *end == '\0' ? end : end + 1;
    }
    return false;
}

static void fetch_cache_mode_headers(
    FetchCacheMode mode, const char *author_headers,
    const char **cache_control, const char **pragma)
{
    if (cache_control != NULL) *cache_control = NULL;
    if (pragma != NULL) *pragma = NULL;
    bool has_cache_control = fetch_serialized_headers_contains_name(
        author_headers, "Cache-Control");
    bool has_pragma = fetch_serialized_headers_contains_name(
        author_headers, "Pragma");
    if (mode == FETCH_CACHE_NO_CACHE) {
        if (!has_cache_control && cache_control != NULL) {
            *cache_control = "max-age=0";
        }
    } else if (mode == FETCH_CACHE_NO_STORE || mode == FETCH_CACHE_RELOAD) {
        if (!has_cache_control && cache_control != NULL) {
            *cache_control = "no-cache";
        }
        if (!has_pragma && pragma != NULL) *pragma = "no-cache";
    }
}

typedef struct FetchHopState FetchHopState;
/* Replay-only identifier rewrite for a served record (trace_replay.inc). */
typedef struct TraceReplayRekey TraceReplayRekey;

static const char *fetch_hop_logical_url(const FetchHopState *hop);
static const char *fetch_hop_wire_url(const FetchHopState *hop);
static void fetch_hop_clear_location(FetchHopState *hop);
static bool fetch_hop_note_location(FetchHopState *hop, const char *value,
                                    size_t length);
static bool fetch_hop_url_is_long(const FetchHopState *hop);
static bool referrer_policy_known(const char *value, size_t length);
static bool referrer_policy_normalized(const char *value);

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
} WriteContext;

static size_t receive_data(char *data, size_t size, size_t count,
                           void *opaque);

#if !defined(__PSP__) && !defined(TILEFINCH_PSP_OWNED_TRANSPORT)
#include "host_scope.h"
/* Each host owner has separate handles, session caches and connections.
   libcurl's allocator, including calls on resolver threads, is process-wide. */
#define TILEFINCH_COOPERATIVE_CURL 1
#define curl_budget (tilefinch_host_scope->transport)
#define curl_global_users (tilefinch_host_scope->transport_users)
#define curl_shared_state (tilefinch_host_scope->share)
static unsigned curl_pool_owners;
#else
static Budget *curl_budget;
static size_t curl_global_users;
/* Fetch schedulers are cooperatively pumped on the browser thread. Sharing
   DNS and TLS-session caches therefore needs no cross-thread callbacks, and
   avoids repeating expensive handheld DNS, TLS-session, and reusable
   connection setup when a document discovers same-origin resources. */
static CURLSH *curl_shared_state;
#endif
static BudgetConcurrentPool curl_concurrent_pool;
static BudgetConcurrentPoolMetrics curl_last_pool_metrics;
static char curl_global_error[96];
static char fetch_ca_bundle[1024];
/*
 * The trust bundle is configured as a path but installed as an in-memory blob
 * (CURLOPT_CAINFO_BLOB). A path-based CAINFO gives curl's session cache a
 * peer key that both realpath()-fails on ms0: (making every peer :L, which
 * curl refuses to export) and embeds the active program slot (which would
 * orphan the cross-boot store on every A/B update). Hashing the blob content
 * makes the key exportable (:G) and slot-independent. The bytes are read once
 * on first use and cached until the configured path changes; plain malloc
 * keeps them off the page budget, which frees before quiesce.
 */
#ifdef TILEFINCH_FETCH_CA_BLOB
static unsigned char *fetch_ca_blob_data;
static size_t fetch_ca_blob_length;
static uint8_t fetch_ca_blob_digest[TILEFINCH_CA_BUNDLE_SHA256_BYTES];
static bool fetch_ca_blob_digest_valid;
static char fetch_ca_blob_source[sizeof(fetch_ca_bundle)];
#if defined(__PSP__)
/* roots.pem is 34 KiB today. Keep PSP ownership fixed and outside the
   fragmented general heap; a future bundle beyond this explicit ceiling is
   a component-format change, not an invitation to allocate opportunistically
   on the transport worker. */
static unsigned char fetch_ca_blob_psp_storage[64u * 1024u];
static SceUID fetch_ca_read_file = -1;
static size_t fetch_ca_read_size, fetch_ca_read_offset;
#endif
#endif
/* Cross-boot TLS session resumption store. Empty disables it. */
static char fetch_tls_session_store_file[1024];
static atomic_bool fetch_tls_session_persistence = ATOMIC_VAR_INIT(true);
#if defined(TILEFINCH_PSP_OWNED_TRANSPORT)
/* Fixed process storage covered by BROWSER_PSP_MINIMUM_NON_PAGE_RESERVE.
   Remote tickets never grow the general heap after page admission. */
static TlsSessionStoreStorage fetch_tls_session_storage;
static TlsSessionStore *fetch_tls_session_memory;
static bool fetch_tls_session_load_attempted;
static bool fetch_tls_session_dirty;
/* Clear retires the live share's tickets without freeing the worker's arena.
   Only a fresh curl share can resume persistence. */
static atomic_bool fetch_tls_share_retired = ATOMIC_VAR_INIT(false);
static void fetch_tls_session_memory_reset(void);
#endif

static void fetch_ca_blob_reset(void)
{
#ifdef TILEFINCH_FETCH_CA_BLOB
#if defined(__PSP__)
    if (fetch_ca_read_file >= 0) (void) sceIoClose(fetch_ca_read_file);
    fetch_ca_read_file = -1;
    fetch_ca_read_size = fetch_ca_read_offset = 0;
#endif
#if !defined(__PSP__)
    free(fetch_ca_blob_data);
#endif
    fetch_ca_blob_data = NULL;
    fetch_ca_blob_length = 0;
    memset(fetch_ca_blob_digest, 0, sizeof(fetch_ca_blob_digest));
    fetch_ca_blob_digest_valid = false;
    fetch_ca_blob_source[0] = '\0';
#endif
}

#ifdef TILEFINCH_FETCH_CA_BLOB
static bool fetch_ca_blob_ensure(void);
#endif

bool fetch_set_ca_bundle_path(const char *path)
{
    if (curl_global_users != 0) return false;
    if (path == NULL || path[0] == '\0') {
        fetch_ca_bundle[0] = '\0';
        fetch_ca_blob_reset();
        return true;
    }
    size_t length = strlen(path);
    if (length >= sizeof(fetch_ca_bundle)
        || memchr(path, '\r', length) != NULL
        || memchr(path, '\n', length) != NULL) return false;
    if (strcmp(fetch_ca_bundle, path) == 0) return true;
    memcpy(fetch_ca_bundle, path, length + 1);
    /* Invalidate any blob cached from a previous path; it is re-read lazily. */
    fetch_ca_blob_reset();
    return true;
}

const char *fetch_ca_bundle_path(void)
{
    return fetch_ca_bundle[0] == '\0' ? NULL : fetch_ca_bundle;
}

bool fetch_prepare_ca_bundle(void)
{
#ifdef TILEFINCH_FETCH_CA_BLOB
    return fetch_ca_blob_ensure();
#else
    return fetch_ca_bundle[0] != '\0';
#endif
}

void fetch_cancel_ca_bundle_preparation(void)
{
#if defined(TILEFINCH_FETCH_CA_BLOB) && defined(__PSP__)
    if (fetch_ca_read_file >= 0) fetch_ca_blob_reset();
#endif
}

bool fetch_prepare_ca_bundle_step(bool *complete)
{
    if (complete == NULL) return false;
    *complete = false;
#if defined(TILEFINCH_FETCH_CA_BLOB) && defined(__PSP__)
    if (fetch_ca_bundle[0] == '\0') return false;
    if (fetch_ca_blob_data != NULL && fetch_ca_blob_digest_valid) {
        *complete = true;
        return true;
    }
    if (fetch_ca_read_file < 0) {
        SceIoStat info = {0};
        if (sceIoGetstat(fetch_ca_bundle, &info) < 0 || info.st_size <= 0
            || (uint64_t) info.st_size > sizeof(fetch_ca_blob_psp_storage)) return false;
        fetch_ca_read_file = sceIoOpen(fetch_ca_bundle, PSP_O_RDONLY, 0);
        if (fetch_ca_read_file < 0) return false;
        fetch_ca_read_size = (size_t) info.st_size;
        fetch_ca_read_offset = 0;
        return true;
    }
    if (fetch_ca_read_offset < fetch_ca_read_size) {
        size_t amount = fetch_ca_read_size - fetch_ca_read_offset;
        if (amount > 4096u) amount = 4096u;
        int received = sceIoRead(fetch_ca_read_file,
            fetch_ca_blob_psp_storage + fetch_ca_read_offset, amount);
        if (received <= 0 || (size_t) received > amount) {
            fetch_ca_blob_reset();
            return false;
        }
        fetch_ca_read_offset += (size_t) received;
        return true;
    }
    unsigned char excess;
    int tail = sceIoRead(fetch_ca_read_file, &excess, 1u);
    int closed = sceIoClose(fetch_ca_read_file);
    fetch_ca_read_file = -1;
    if (tail != 0 || closed < 0 || !tilefinch_sha256_digest(
            fetch_ca_blob_psp_storage, fetch_ca_read_size, fetch_ca_blob_digest)) {
        fetch_ca_blob_reset();
        return false;
    }
    fetch_ca_blob_data = fetch_ca_blob_psp_storage;
    fetch_ca_blob_length = fetch_ca_read_size;
    fetch_ca_blob_digest_valid = true;
    snprintf(fetch_ca_blob_source, sizeof(fetch_ca_blob_source), "%s", fetch_ca_bundle);
    *complete = true;
    return true;
#else
    *complete = fetch_prepare_ca_bundle();
    return *complete;
#endif
}

bool fetch_ca_bundle_identity(
    uint32_t *version, size_t *length,
    uint8_t digest[TILEFINCH_CA_BUNDLE_SHA256_BYTES])
{
    if (version != NULL) *version = TILEFINCH_CA_BUNDLE_VERSION;
    if (length != NULL) *length = 0;
    if (digest != NULL) memset(digest, 0, TILEFINCH_CA_BUNDLE_SHA256_BYTES);
#ifdef TILEFINCH_FETCH_CA_BLOB
    if (fetch_ca_blob_data == NULL || !fetch_ca_blob_digest_valid)
        return false;
    if (length != NULL) *length = fetch_ca_blob_length;
    if (digest != NULL)
        memcpy(digest, fetch_ca_blob_digest,
               TILEFINCH_CA_BUNDLE_SHA256_BYTES);
    return true;
#else
    return false;
#endif
}

#ifdef TILEFINCH_FETCH_CA_BLOB
/* Reads the configured trust bundle into fetch_ca_blob_data once, caching it
   until the path changes. Returns true when a blob is available. */
static bool fetch_ca_blob_ensure(void)
{
    if (fetch_ca_bundle[0] == '\0') return false;
    if (fetch_ca_blob_data != NULL
        && strcmp(fetch_ca_blob_source, fetch_ca_bundle) == 0) {
        return true;
    }
#if defined(__PSP__)
    /* Foreground demand finishes exactly the same bounded reader, including
       a partial idle read. Even a backend returning one byte per call has
       at most the fixed bundle ceiling plus open/publication steps. */
    for (size_t step = 0; step < sizeof(fetch_ca_blob_psp_storage) + 3u; step++) {
        bool complete = false;
        if (!fetch_prepare_ca_bundle_step(&complete)) return false;
        if (complete) return true;
    }
    fetch_ca_blob_reset();
    return false;
#else
    fetch_ca_blob_reset();
    FILE *file = fopen(fetch_ca_bundle, "rb");
    if (file == NULL) return false;
    if (fseek(file, 0, SEEK_END) != 0) { fclose(file); return false; }
    long size = ftell(file);
    if (size <= 0 || size > 512L * 1024L || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return false;
    }
    unsigned char *data = malloc((size_t) size);
    if (data == NULL) { fclose(file); return false; }
    bool ok = fread(data, 1, (size_t) size, file) == (size_t) size;
    fclose(file);
    if (!ok) { free(data); return false; }
    fetch_ca_blob_data = data;
    fetch_ca_blob_length = size;
    fetch_ca_blob_digest_valid = tilefinch_sha256_digest(
        data, size, fetch_ca_blob_digest);
    if (!fetch_ca_blob_digest_valid) {
        fetch_ca_blob_reset();
        return false;
    }
    snprintf(fetch_ca_blob_source, sizeof(fetch_ca_blob_source), "%s",
             fetch_ca_bundle);
    return true;
#endif
}
#endif /* TILEFINCH_FETCH_CA_BLOB */

bool fetch_set_tls_session_store_path(const char *path)
{
    if (curl_global_users != 0) return false;
    const char *next = path == NULL ? "" : path;
    if (strcmp(fetch_tls_session_store_file, next) == 0) return true;
#if defined(TILEFINCH_PSP_OWNED_TRANSPORT)
    if (!fetch_tls_session_store_flush()) return false;
    fetch_tls_session_memory_reset();
#endif
    if (path == NULL || path[0] == '\0') {
        fetch_tls_session_store_file[0] = '\0';
        return true;
    }
    size_t length = strlen(path);
    if (length >= sizeof(fetch_tls_session_store_file)) return false;
    memcpy(fetch_tls_session_store_file, path, length + 1);
    return true;
}

const char *fetch_tls_session_store_path(void)
{
    return fetch_tls_session_store_file[0] == '\0'
        ? NULL : fetch_tls_session_store_file;
}

bool fetch_set_tls_session_persistence_enabled(bool enabled)
{
    atomic_store_explicit(
        &fetch_tls_session_persistence, enabled, memory_order_release);
#if defined(TILEFINCH_PSP_OWNED_TRANSPORT)
    if (!enabled) return fetch_tls_session_store_clear();
#else
    (void) enabled;
#endif
    return true;
}

bool fetch_tls_session_persistence_enabled(void)
{
    return atomic_load_explicit(
        &fetch_tls_session_persistence, memory_order_acquire);
}

const char *fetch_transport_version(void)
{
    curl_version_info_data *info = curl_version_info(CURLVERSION_NOW);
    return info == NULL || info->version == NULL
        ? "unavailable" : info->version;
}

const char *fetch_transport_tls_version(void)
{
    curl_version_info_data *info = curl_version_info(CURLVERSION_NOW);
    return info == NULL || info->ssl_version == NULL
        ? "unavailable" : info->ssl_version;
}

const char *fetch_transport_http2_version(void)
{
    curl_version_info_data *info = curl_version_info(CURLVERSION_NOW);
#if LIBCURL_VERSION_NUM >= 0x072B00 /* 7.43.0 */
    return info == NULL || info->nghttp2_version == NULL
        ? "disabled" : info->nghttp2_version;
#else
    (void) info;
    return "disabled";
#endif
}

bool fetch_transport_http2_available(void)
{
    curl_version_info_data *info = curl_version_info(CURLVERSION_NOW);
#if defined(CURL_VERSION_HTTP2)
    return info != NULL && (info->features & CURL_VERSION_HTTP2) != 0;
#else
    (void) info;
    return false;
#endif
}

const char *fetch_http_version_name(long version)
{
    switch (version) {
        case CURL_HTTP_VERSION_1_0: return "http/1.0";
        case CURL_HTTP_VERSION_1_1: return "http/1.1";
        case CURL_HTTP_VERSION_2_0: return "h2";
        default: return "";
    }
}

static long fetch_http_version_from_status_line(
    const char *line, size_t length)
{
    if (line == NULL) return 0;
    if (length >= 9u && memcmp(line, "HTTP/1.0 ", 9u) == 0)
        return CURL_HTTP_VERSION_1_0;
    if (length >= 9u && memcmp(line, "HTTP/1.1 ", 9u) == 0)
        return CURL_HTTP_VERSION_1_1;
    if (length >= 7u && memcmp(line, "HTTP/2 ", 7u) == 0)
        return CURL_HTTP_VERSION_2_0;
    return 0;
}

static bool fetch_transport_runtime_supported(void)
{
#if defined(TILEFINCH_PSP_OWNED_TRANSPORT)
    curl_version_info_data *info = curl_version_info(CURLVERSION_NOW);
    if (info == NULL || info->version == NULL || info->ssl_version == NULL
        || strcmp(info->version, TILEFINCH_PSP_CURL_VERSION) != 0
        || strncmp(info->ssl_version, "mbedTLS/", 8) != 0
        || strcmp(info->ssl_version + 8,
                  TILEFINCH_PSP_MBEDTLS_VERSION) != 0) {
        return false;
    }
#if defined(TILEFINCH_PSP_HTTP2)
    if (!fetch_transport_http2_available()
        || info->nghttp2_version == NULL
        || strcmp(info->nghttp2_version,
                  TILEFINCH_PSP_NGHTTP2_VERSION) != 0) {
        return false;
    }
#else
    if (fetch_transport_http2_available()) return false;
#endif
#endif
    return true;
}

/* FetchRequest.icy_status_line. libcurl keeps the alias list's pointer for
   the transfer's life, so it is static; a reused handle is reset to NULL. */
static bool fetch_configure_icy_status(CURL *easy, bool enabled)
{
    static char icy_prefix[] = "ICY";
    static struct curl_slist icy_alias = {icy_prefix, NULL};
    return curl_easy_setopt(
               easy, CURLOPT_HTTP200ALIASES,
               enabled ? &icy_alias : NULL) == CURLE_OK;
}

static bool fetch_configure_http_version(CURL *easy)
{
#if defined(TILEFINCH_PSP_OWNED_TRANSPORT)
#if defined(TILEFINCH_PSP_HTTP2)
    return curl_easy_setopt(
               easy, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_2TLS) == CURLE_OK;
#else
    return curl_easy_setopt(
               easy, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1) == CURLE_OK;
#endif
#else
    (void) easy;
    return true;
#endif
}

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

static bool fetch_transport_hop_is_tls(CURL *easy)
{
    char *url = NULL;
    return curl_easy_getinfo(easy, CURLINFO_EFFECTIVE_URL, &url) == CURLE_OK
        && url != NULL && strncasecmp(url, "https://", 8) == 0;
}

static void fetch_transport_timing_sample(
    CURL *easy, FetchTransportTiming *timing)
{
    if (timing == NULL) return;
    memset(timing, 0, sizeof(*timing));
#if LIBCURL_VERSION_NUM >= 0x073D00 /* 7.61.0 introduced the _TIME_T infos */
    if (easy == NULL) return;
    curl_off_t name_lookup_us = 0;
    curl_off_t connect_us = 0;
    curl_off_t appconnect_us = 0;
    curl_off_t first_byte_us = 0;
    curl_off_t total_us = 0;
    curl_off_t encoded_body_bytes = 0;
    if (curl_easy_getinfo(
            easy, CURLINFO_NAMELOOKUP_TIME_T, &name_lookup_us) != CURLE_OK
        || curl_easy_getinfo(
               easy, CURLINFO_CONNECT_TIME_T, &connect_us) != CURLE_OK
        || curl_easy_getinfo(
               easy, CURLINFO_APPCONNECT_TIME_T, &appconnect_us) != CURLE_OK
        || curl_easy_getinfo(
               easy, CURLINFO_STARTTRANSFER_TIME_T, &first_byte_us) != CURLE_OK
        || curl_easy_getinfo(
               easy, CURLINFO_TOTAL_TIME_T, &total_us) != CURLE_OK
        || name_lookup_us < 0 || connect_us < 0 || appconnect_us < 0
        || first_byte_us < 0 || total_us < 0) return;
    /* Every Tilefinch request has a deadline far below UINT32_MAX us. Keep
       these per-slot samples compact on the 32-bit target and saturate rather
       than narrowing a backend anomaly. Aggregates widen to uint64_t. */
#define FETCH_TIMING_US(value) \
    ((uint32_t) ((value) > (curl_off_t) UINT32_MAX \
        ? UINT32_MAX : (value)))
    timing->measured = true;
    timing->name_lookup_us = FETCH_TIMING_US(name_lookup_us);
    timing->connect_us = FETCH_TIMING_US(connect_us);
    timing->appconnect_us = FETCH_TIMING_US(appconnect_us);
    timing->first_byte_us = FETCH_TIMING_US(first_byte_us);
    timing->total_us = FETCH_TIMING_US(total_us);
    if (curl_easy_getinfo(
            easy, CURLINFO_SIZE_DOWNLOAD_T, &encoded_body_bytes) == CURLE_OK
        && encoded_body_bytes >= 0) {
        timing->encoded_body_bytes_measured = true;
        timing->encoded_body_bytes = FETCH_TIMING_US(encoded_body_bytes);
    }
#undef FETCH_TIMING_US
#else
    (void) easy;
#endif
}

/* Samples the completed hop on `easy`.  Only call this for a hop that
   reached the HTTP layer: on a connection that failed to establish, the
   zeroed timers would otherwise be indistinguishable from reuse. */
static void fetch_handshake_sample(CURL *easy, FetchHandshakeSample *sample)
{
    memset(sample, 0, sizeof(*sample));
#if LIBCURL_VERSION_NUM >= 0x073D00 /* 7.61.0 introduced the _TIME_T infos */
    if (easy == NULL || !fetch_transport_hop_is_tls(easy)) return;
    curl_off_t connect_us = 0;
    curl_off_t appconnect_us = 0;
    if (curl_easy_getinfo(
            easy, CURLINFO_CONNECT_TIME_T, &connect_us) != CURLE_OK
        || curl_easy_getinfo(
               easy, CURLINFO_APPCONNECT_TIME_T, &appconnect_us) != CURLE_OK) {
        return;
    }
    sample->classified = true;
    sample->reused = appconnect_us <= 0;
    if (!sample->reused && appconnect_us > connect_us) {
        sample->measured = true;
        sample->handshake_us = (uint64_t) (appconnect_us - connect_us);
    }
#else
    (void) easy;
#endif
}

static void fetch_tls_counters_add(FetchTlsHandshakeCounters *counters,
                                   const FetchHandshakeSample *sample)
{
    if (counters == NULL || !sample->classified) return;
    counters->transfers++;
    if (sample->reused) counters->reused_connections++;
    else counters->full_handshakes++;
    if (!sample->measured) return;
    counters->measured++;
    counters->total_handshake_us += sample->handshake_us;
    if (sample->handshake_us > counters->maximum_handshake_us) {
        counters->maximum_handshake_us = sample->handshake_us;
    }
}

static FetchTlsHandshakeCounters fetch_tls_counters;

/* Records one completed transport hop into the process-wide totals and, when
   the hop belongs to a scheduler, that scheduler's own view. */
static void fetch_tls_counters_record(CURL *easy,
                                      FetchTlsHandshakeCounters *view)
{
    FetchHandshakeSample sample;
    fetch_handshake_sample(easy, &sample);
    fetch_tls_counters_add(&fetch_tls_counters, &sample);
    fetch_tls_counters_add(view, &sample);
}

void fetch_tls_handshake_counters(FetchTlsHandshakeCounters *counters)
{
    if (counters == NULL) return;
    *counters = fetch_tls_counters;
}

void fetch_tls_handshake_counters_reset(void)
{
    memset(&fetch_tls_counters, 0, sizeof(fetch_tls_counters));
}

bool fetch_tls_handshake_counters_format(
    const FetchTlsHandshakeCounters *counters, char *output,
    size_t output_size)
{
    if (counters == NULL || output == NULL || output_size == 0) return false;
    output[0] = '\0';
    char total[32] = "absent";
    char maximum[32] = "absent";
    if (counters->measured != 0) {
        (void) snprintf(total, sizeof(total), "%llu",
                        (unsigned long long) counters->total_handshake_us);
        (void) snprintf(maximum, sizeof(maximum), "%llu",
                        (unsigned long long) counters->maximum_handshake_us);
    }
    int written = snprintf(
        output, output_size,
        "transfers=%zu full=%zu reused=%zu measured=%zu total-us=%s max-us=%s",
        counters->transfers, counters->full_handshakes,
        counters->reused_connections, counters->measured, total, maximum);
    if (written < 0 || (size_t) written >= output_size) {
        output[0] = '\0';
        return false;
    }
    return true;
}

/* PSP-only: the vendored curl mbedTLS backend hands callers the live
   mbedtls_ssl_context through CURLINFO_TLS_SSL_PTR, which is the one place
   the negotiated protocol version is readable without patching curl.  It is
   valid only while the transfer owns its connection, so it is sampled from
   the response status line rather than after the transfer completes.  The
   host OpenSSL path leaves tls_version empty. */
static void fetch_capture_tls_security(
    CURL *easy, char *version, size_t version_size,
    char *issuer, size_t issuer_size, bool capture_issuer)
{
#if defined(TILEFINCH_PSP_OWNED_TRANSPORT)
    if (easy == NULL) return;
    struct curl_tlssessioninfo *session = NULL;
    if (curl_easy_getinfo(easy, CURLINFO_TLS_SSL_PTR, &session) != CURLE_OK
        || session == NULL || session->internals == NULL
        || session->backend != CURLSSLBACKEND_MBEDTLS) return;
    const mbedtls_ssl_context *ssl = session->internals;
    const char *negotiated = mbedtls_ssl_get_version(ssl);
    if (version != NULL && version_size != 0
        && negotiated != NULL && negotiated[0] != '\0'
        && strcmp(negotiated, "unknown") != 0) {
        (void) snprintf(version, version_size, "%s", negotiated);
    }
    if (capture_issuer && issuer != NULL && issuer_size != 0) {
        const mbedtls_x509_crt *peer = mbedtls_ssl_get_peer_cert(ssl);
        char candidate[TILEFINCH_TLS_PEER_ISSUER_LIMIT] = {0};
        if (peer != NULL && mbedtls_x509_dn_gets(
                candidate, sizeof(candidate), &peer->issuer) > 0) {
            /* Certificate names are peer-controlled. Keep the line-oriented
               failure snapshot parseable even for an injected local cert. */
            for (size_t at = 0; candidate[at] != '\0'; at++) {
                unsigned char value = (unsigned char) candidate[at];
                if (value < 0x20u || value == 0x7fu) candidate[at] = '?';
            }
            (void) snprintf(issuer, issuer_size, "%s", candidate);
        }
    }
#else
    (void) easy;
    (void) version;
    (void) version_size;
    (void) issuer;
    (void) issuer_size;
    (void) capture_issuer;
#endif
}

static void fetch_result_capture_tls_version(CURL *easy, FetchResult *result)
{
    if (result == NULL) return;
    fetch_capture_tls_security(
        easy, result->tls_version, sizeof(result->tls_version),
        result->tls_peer_issuer, sizeof(result->tls_peer_issuer), false);
}

static void fetch_result_set_transport_info(CURL *easy, FetchResult *result)
{
    if (easy == NULL || result == NULL) return;
    result->tls_verify_result_available = curl_easy_getinfo(
        easy, CURLINFO_SSL_VERIFYRESULT, &result->tls_verify_result)
        == CURLE_OK;
    result->tls_verification_failed =
        result->transport_code == CURLE_PEER_FAILED_VERIFICATION
        || (result->tls_verify_result_available
            && result->tls_verify_result != 0);
    (void) curl_easy_getinfo(
        easy, CURLINFO_HTTP_VERSION, &result->negotiated_http_version);
    fetch_capture_tls_security(
        easy, result->tls_version, sizeof(result->tls_version),
        result->tls_peer_issuer, sizeof(result->tls_peer_issuer),
        result->transport_code != CURLE_OK
            || result->tls_verify_result != 0);
#if LIBCURL_VERSION_NUM >= 0x073200 /* 7.50.0 */
    (void) curl_easy_getinfo(
        easy, CURLINFO_NUM_CONNECTS, &result->new_connections);
#endif
    fetch_transport_timing_sample(easy, &result->transport_timing);
    FetchHandshakeSample sample;
    fetch_handshake_sample(easy, &sample);
    /* Assign unconditionally: a handle reused across redirect hops must not
       leave an earlier hop's handshake attributed to this result. */
    result->tls_connection_reuse_known = sample.classified;
    result->tls_connection_reused = sample.classified && sample.reused;
    result->tls_handshake_measured = sample.measured;
    result->tls_handshake_us = sample.measured ? sample.handshake_us : 0;
}

static void fetch_result_log_transport(const FetchResult *result)
{
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
    if (result == NULL) return;
    char handshake[32] = "absent";
    if (result->tls_handshake_measured) {
        (void) snprintf(handshake, sizeof(handshake), "%llu",
                        (unsigned long long) result->tls_handshake_us);
    }
    /* Do not log the URL: media URLs and ordinary navigation URLs can contain
       credentials or durable query tokens.  These fields are sufficient to
       diagnose protocol selection and connection reuse on device. */
    fprintf(stdout,
            "tilefinch-transport-result: http=%s new-connections=%ld "
            "status=%ld bytes=%zu tls=%s tls-handshake-us=%s "
            "tls-version=%s tls12-retry=%d\n",
            fetch_http_version_name(result->negotiated_http_version),
            result->new_connections, result->status_code,
            result->received_body_bytes,
            result->tls_connection_reuse_known
                ? (result->tls_connection_reused ? "reused" : "full")
                : "absent",
            handshake,
            result->tls_version[0] == '\0' ? "absent" : result->tls_version,
            result->tls12_compatibility_retry ? 1 : 0);
    char counters[128];
    FetchTlsHandshakeCounters totals;
    fetch_tls_handshake_counters(&totals);
    if (fetch_tls_handshake_counters_format(
            &totals, counters, sizeof(counters))) {
        fprintf(stdout, "tilefinch-tls-handshake: %s\n", counters);
    }
#else
    (void) result;
#endif
}

#if defined(TILEFINCH_PSP_OWNED_TRANSPORT)
/*
 * ClientHello shaping (docs/engineering/PSP_TRANSPORT.md).
 *
 * Both lists below are preference orders only.  Nothing is removed from what
 * the ClientHello offers: Mbed TLS drops entries this build cannot support
 * when it writes the supported_groups and signature_algorithms extensions, so
 * a superset list advertises exactly the same set as the library default and
 * only changes the order.  Certificate validation, the verification profile,
 * and the ciphersuite floor are untouched.
 *
 * The vendored curl 8.21 mbedTLS backend ignores CURLOPT_SSL_EC_CURVES (its
 * vtls layer never reads ssl_ec_curves and never calls
 * mbedtls_ssl_conf_groups), but it does invoke CURLOPT_SSL_CTX_FUNCTION with
 * the live mbedtls_ssl_config, which is the documented seam for exactly this.
 */
static const uint16_t fetch_tls_group_preference[] = {
    /* Curve25519 first: it is several times cheaper than P-256 in portable C,
       and Mbed TLS derives the TLS 1.3 key_share from the first supported
       entry, so this also avoids a HelloRetryRequest round-trip. */
    MBEDTLS_SSL_IANA_TLS_GROUP_X25519,
    MBEDTLS_SSL_IANA_TLS_GROUP_SECP256R1,
    MBEDTLS_SSL_IANA_TLS_GROUP_SECP384R1,
    MBEDTLS_SSL_IANA_TLS_GROUP_X448,
    MBEDTLS_SSL_IANA_TLS_GROUP_SECP521R1,
    MBEDTLS_SSL_IANA_TLS_GROUP_BP256R1,
    MBEDTLS_SSL_IANA_TLS_GROUP_BP384R1,
    MBEDTLS_SSL_IANA_TLS_GROUP_BP512R1,
    /* Finite-field groups stay offered so the ciphersuite floor keeps every
       DHE key exchange it already had. */
    MBEDTLS_SSL_IANA_TLS_GROUP_FFDHE2048,
    MBEDTLS_SSL_IANA_TLS_GROUP_FFDHE3072,
    MBEDTLS_SSL_IANA_TLS_GROUP_FFDHE4096,
    MBEDTLS_SSL_IANA_TLS_GROUP_FFDHE6144,
    MBEDTLS_SSL_IANA_TLS_GROUP_FFDHE8192,
    MBEDTLS_SSL_IANA_TLS_GROUP_NONE
};

static const uint16_t fetch_tls_signature_preference[] = {
    /* RSA first so a dual-chain CDN grants the RSA chain, whose verify is
       several times cheaper than ECDSA on this CPU.  SHA-256 leads each
       family for the same reason. */
    MBEDTLS_TLS1_3_SIG_RSA_PSS_RSAE_SHA256,
    MBEDTLS_TLS1_3_SIG_RSA_PSS_RSAE_SHA384,
    MBEDTLS_TLS1_3_SIG_RSA_PSS_RSAE_SHA512,
    MBEDTLS_TLS1_3_SIG_RSA_PKCS1_SHA256,
    MBEDTLS_TLS1_3_SIG_RSA_PKCS1_SHA384,
    MBEDTLS_TLS1_3_SIG_RSA_PKCS1_SHA512,
    /* ECDSA remains advertised: single-chain ECDSA hosts must keep working,
       and dropping it would be a compatibility regression, not a speedup. */
    MBEDTLS_TLS1_3_SIG_ECDSA_SECP256R1_SHA256,
    MBEDTLS_TLS1_3_SIG_ECDSA_SECP384R1_SHA384,
    MBEDTLS_TLS1_3_SIG_ECDSA_SECP521R1_SHA512,
    MBEDTLS_TLS1_3_SIG_NONE
};

#if defined(TILEFINCH_PSP_VALIDATION_LOG)
/*
 * Does a new TLS connection resume a cached session? libcurl offers one
 * ("SSL reusing session ID") but never says whether the server took it. A
 * resumed handshake carries no certificate, so Mbed TLS never calls the
 * verify callback for it: connections set up minus leaf certificates
 * verified is the resumption count. libcurl installs the same callback on
 * every configuration before handing it to the SSL_CTX hook, with its
 * per-connection filter as the context; the wrapper keeps that context and
 * forwards every call, so verification itself is unchanged.
 */
typedef int (*FetchTlsVerify)(void *, mbedtls_x509_crt *, int, uint32_t *);
static FetchTlsVerify fetch_tls_curl_verify;
static volatile unsigned fetch_tls_probe_connections;
static volatile unsigned fetch_tls_probe_certificates;
/* Leaf certificates naming googlevideo: the media hosts' share of the above,
   so media resumptions can be told apart from page-host ones. */
static volatile unsigned fetch_tls_probe_media_certificates;

static bool fetch_tls_certificate_names_media(const mbedtls_x509_crt *crt)
{
    static const char needle[] = "googlevideo.com";
    const unsigned char *subject = crt->subject_raw.p;
    size_t length = crt->subject_raw.len;
    for (size_t i = 0; subject != NULL && i + sizeof(needle) - 1u <= length;
         i++) {
        if (memcmp(subject + i, needle, sizeof(needle) - 1u) == 0)
            return true;
    }
    return false;
}

static int fetch_tls_counting_verify(void *context, mbedtls_x509_crt *crt,
                                     int depth, uint32_t *flags)
{
    if (depth == 0) {
        (void) __sync_fetch_and_add(&fetch_tls_probe_certificates, 1u);
        if (crt != NULL && fetch_tls_certificate_names_media(crt))
            (void) __sync_fetch_and_add(
                &fetch_tls_probe_media_certificates, 1u);
    }
    return fetch_tls_curl_verify == NULL
        ? 0 : fetch_tls_curl_verify(context, crt, depth, flags);
}

static void fetch_tls_probe_install(mbedtls_ssl_config *config)
{
    FetchTlsVerify installed = config->MBEDTLS_PRIVATE(f_vrfy);
    if (installed == NULL || installed == fetch_tls_counting_verify) return;
    fetch_tls_curl_verify = installed;
    config->MBEDTLS_PRIVATE(f_vrfy) = fetch_tls_counting_verify;
    (void) __sync_fetch_and_add(&fetch_tls_probe_connections, 1u);
}
#endif

static CURLcode fetch_tls_shape_client_hello(CURL *easy, void *ssl_config,
                                             void *opaque)
{
    (void) easy;
    (void) opaque;
    if (ssl_config == NULL) return CURLE_SSL_CONNECT_ERROR;
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
    fetch_tls_probe_install((mbedtls_ssl_config *) ssl_config);
#endif
    /* libcurl turns TLS 1.2 session tickets off for every connection. Turn
       them back on: without them a TLS 1.2 session can only resume by
       session ID, which Google's servers do not keep, and googlevideo's
       TLS 1.2 ticket is the only way a media reconnect avoids a full
       handshake (it sends no TLS 1.3 tickets on /videoplayback). This runs
       after libcurl's own setting and before the ClientHello is written. */
    mbedtls_ssl_conf_session_tickets((mbedtls_ssl_config *) ssl_config,
                                     MBEDTLS_SSL_SESSION_TICKETS_ENABLED);
    /* Neither call copies its array; both lists have static storage. */
    mbedtls_ssl_conf_groups((mbedtls_ssl_config *) ssl_config,
                            fetch_tls_group_preference);
#if defined(MBEDTLS_SSL_HANDSHAKE_WITH_CERT_ENABLED)
    mbedtls_ssl_conf_sig_algs((mbedtls_ssl_config *) ssl_config,
                              fetch_tls_signature_preference);
#endif
    return CURLE_OK;
}
#endif /* TILEFINCH_PSP_OWNED_TRANSPORT */

#if defined(TILEFINCH_MEMORY_DIAGNOSTICS)
bool fetch_curl_pool_metrics(BudgetConcurrentPoolMetrics *metrics)
{
    if (metrics == NULL) return false;
    if (curl_global_users != 0)
        return budget_concurrent_pool_metrics(&curl_concurrent_pool,
                                              metrics);
    *metrics = curl_last_pool_metrics;
    return false;
}
#endif

void fetch_tls_resumption_counters(unsigned *connections,
                                   unsigned *certificates)
{
#if defined(TILEFINCH_PSP_OWNED_TRANSPORT) \
    && defined(TILEFINCH_PSP_VALIDATION_LOG)
    if (connections != NULL) *connections = fetch_tls_probe_connections;
    if (certificates != NULL) *certificates = fetch_tls_probe_certificates;
#else
    if (connections != NULL) *connections = 0;
    if (certificates != NULL) *certificates = 0;
#endif
}

unsigned fetch_tls_media_certificates(void)
{
#if defined(TILEFINCH_PSP_OWNED_TRANSPORT) \
    && defined(TILEFINCH_PSP_VALIDATION_LOG)
    return fetch_tls_probe_media_certificates;
#else
    return 0;
#endif
}


static bool fetch_configure_tls(CURL *easy)
{
    if (easy == NULL
        || curl_easy_setopt(easy, CURLOPT_SSL_VERIFYPEER, 1L) != CURLE_OK
        || curl_easy_setopt(easy, CURLOPT_SSL_VERIFYHOST, 2L) != CURLE_OK) {
        return false;
    }
#if defined(TILEFINCH_PSP_OWNED_TRANSPORT)
    if (curl_easy_setopt(easy, CURLOPT_SSL_CTX_FUNCTION,
                         fetch_tls_shape_client_hello) != CURLE_OK) {
        return false;
    }
#endif
    if (fetch_ca_bundle[0] == '\0') return true;
    /* A configured CA file does not replace libcurl's compiled-in CA
       directory (PSPDEV's curl names /etc/ssl/certs, absent on the PSP, which
       mbedTLS treats as fatal even after our bundle reads), so CAPATH is
       cleared so roots.pem is the single verified trust source. */
    if (curl_easy_setopt(easy, CURLOPT_CAPATH, NULL) != CURLE_OK) return false;
#ifdef TILEFINCH_FETCH_CA_BLOB
    /* Install the bundle as an in-memory blob rather than a path (see the
       fetch_ca_blob_* note): the path-based CAINFO key both realpath()-fails
       on ms0: (barring session export) and embeds the program slot. Failing
       to read the configured bundle fails closed, exactly as a missing CAINFO
       file did. */
    if (!fetch_ca_blob_ensure()) return false;
    struct curl_blob ca_blob = {
        .data = fetch_ca_blob_data,
        .len = fetch_ca_blob_length,
        .flags = CURL_BLOB_NOCOPY
    };
    return curl_easy_setopt(easy, CURLOPT_CAINFO_BLOB, &ca_blob) == CURLE_OK;
#else
    return curl_easy_setopt(easy, CURLOPT_CAINFO, fetch_ca_bundle) == CURLE_OK;
#endif
}

/*
 * The connect phase -- DNS, TCP, TLS -- is the part of a request that reports
 * no progress, so the cancellation callback (which libcurl invokes from the
 * progress callback) cannot run inside it. Its length is therefore the length
 * of a blind window on whichever thread called fetch. Historically that window
 * was half the request deadline, which is 7.5 s for a media range read and
 * 15 s for a resolve. FetchRequest::connect_timeout_ms lets a caller that runs
 * fetch on the interactive thread shorten it. It may only tighten: a caller
 * cannot use it to sit in connect for longer than its own deadline allows.
 */
static long fetch_connect_timeout_ms(
    const FetchRequest *request, long deadline_ms)
{
    long connect_ms = deadline_ms / 2;
    if (connect_ms <= 0) connect_ms = 1;
    if (request != NULL && request->connect_timeout_ms > 0
        && request->connect_timeout_ms < connect_ms) {
        connect_ms = request->connect_timeout_ms;
    }
    return connect_ms;
}

/*
 * A transfer that is connected but receiving nothing is the other way a
 * request spends seconds without giving the cancellation callback anything to
 * act on: libcurl keeps waiting on a socket that never becomes readable until
 * the whole request deadline expires. CURLOPT_LOW_SPEED_LIMIT/_TIME is
 * enforced inside libcurl's own wait loop (progress.c pgrs_speedcheck, armed
 * by an EXPIRE_SPEEDCHECK timer that fires every second even with no socket
 * activity), so it needs no progress callback of ours and no polling.
 *
 * The threshold stays at the floor, but the time window must tolerate the
 * multi-second gaps seen on real PSP Wi-Fi after hundreds of KiB of useful
 * response data. Transport now runs off the browser thread, so allowing six
 * seconds here does not freeze input; the request's absolute deadline remains
 * the outer bound. The scheduler's asynchronous subresource path is
 * deliberately left alone because it already has its own bounded lifecycle.
 */
#define FETCH_STALL_LOW_SPEED_BYTES_PER_SECOND 1L
#define FETCH_STALL_LOW_SPEED_SECONDS 6L

static bool fetch_configure_stall_watchdog(CURL *easy)
{
    return curl_easy_setopt(
               easy, CURLOPT_LOW_SPEED_LIMIT,
               FETCH_STALL_LOW_SPEED_BYTES_PER_SECOND) == CURLE_OK
        && curl_easy_setopt(
               easy, CURLOPT_LOW_SPEED_TIME,
               FETCH_STALL_LOW_SPEED_SECONDS) == CURLE_OK;
}

/*
 * Some production endpoints exposed a real PSP interoperability boundary in
 * the Mbed TLS 3.6 TLS 1.3 handshake: the peer returns illegal_parameter before
 * any HTTP bytes. Orion's proven PSP transport uses verified TLS 1.2, and an
 * owned-transport PPSSPP probe confirmed the same request succeeds there.
 *
 * Keep TLS 1.3 as the default path. A handshake failure may retry once, only
 * before headers or body exist, inside the original request deadline. This
 * is intentionally unavailable to host and legacy transports, whose TLS
 * behavior is different and supplied no evidence for this workaround.
 */
static bool fetch_try_tls12_compatibility(
    CURL *easy, CURLcode result, bool *attempted, long remaining_ms,
    const FetchRequest *request)
{
#if defined(TILEFINCH_PSP_OWNED_TRANSPORT)
    if (easy == NULL || attempted == NULL || *attempted
        || result != CURLE_SSL_CONNECT_ERROR || remaining_ms <= 0) {
        return false;
    }
    *attempted = true;
    long connect_ms = fetch_connect_timeout_ms(request, remaining_ms);
    return curl_easy_setopt(
               easy, CURLOPT_SSLVERSION,
               CURL_SSLVERSION_TLSv1_2 | CURL_SSLVERSION_MAX_TLSv1_2)
               == CURLE_OK
        && curl_easy_setopt(easy, CURLOPT_TIMEOUT_MS, remaining_ms)
               == CURLE_OK
        && curl_easy_setopt(easy, CURLOPT_CONNECTTIMEOUT_MS, connect_ms)
               == CURLE_OK;
#else
    (void) easy;
    (void) result;
    (void) attempted;
    (void) remaining_ms;
    (void) request;
    return false;
#endif
}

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
    /* Media replay keys (trace_replay.inc): the recorded effective URL and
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

#if defined(__PSP__) && defined(TILEFINCH_PSP_VALIDATION_LOG)
/* Device replay is validation instrumentation. Its route index is fixed
   storage (20 KiB), never a heap or page-Budget allocation; without it every
   request reopened every record's metadata over host0 (~180 opens each). */
static TraceReplayRouteIndexEntry
    trace_replay_static_route_index[FETCH_TRACE_ROUTE_INDEX_LIMIT];
#define TRACE_REPLAY_ROUTE_INDEX_FREE(index) \
    ((index) == trace_replay_static_route_index ? (void) 0 : free(index))
#else
#define TRACE_REPLAY_ROUTE_INDEX_FREE(index) free(index)
#endif

/* Replay file I/O cost, so replay measurements can separate the harness from
   the browser: over PSPLink every open and read is a USB round trip. */
static struct {
    uint64_t opens;
    uint64_t reads;
    uint64_t bytes;
    uint64_t us;
} trace_replay_io;
#define TRACE_REPLAY_IO_OPEN(started_ns) \
    (trace_replay_io.opens++, \
     trace_replay_io.us += \
         (tilefinch_platform_monotonic_time_ns() - (started_ns)) / 1000u)
#define TRACE_REPLAY_IO_READ(started_ns, byte_count) \
    (trace_replay_io.reads++, trace_replay_io.bytes += (byte_count), \
     trace_replay_io.us += \
         (tilefinch_platform_monotonic_time_ns() - (started_ns)) / 1000u)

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

static struct {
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
       UUID and are echoed into the served response (trace_replay.inc). */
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
    /* Media replay (trace_replay.inc, trace_media_lane.inc). */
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
} fetch_trace;

/* Capture/replay is a build capability, not a dormant shipping mode. Keep the
   live transport's gates constant when absent so its static trace machinery
   is unreachable and removed without adding a second networking backend. */
#ifdef TILEFINCH_NO_FETCH_TRACE
#define FETCH_TRACE_MODE FETCH_TRACE_OFF
#else
#define FETCH_TRACE_MODE fetch_trace.mode
#endif

/* The lab's diagnostic mobile-Safari identity, under the same gate as the
   realm's (runtime_creation.inc), so requests and the page's navigator agree
   in every build. Shipping builds answer without a getenv per request. */
static bool fetch_diagnostic_mobile_safari(void)
{
    return tilefinch_lab_getenv("TILEFINCH_DIAGNOSTIC_MOBILE_SAFARI") != NULL;
}

#include "fetch/security_metadata.inc"
#include "fnv1a.h"
#include "fetch/trace_capture.inc"
#include "fetch/trace_replay.inc"
#ifdef TILEFINCH_NO_FETCH_TRACE
#include "fetch/trace_disabled.inc"
#else
#include "fetch/trace_session.inc"
#endif

static void *curl_malloc_hook(size_t size)
{
    return budget_concurrent_pool_malloc(&curl_concurrent_pool, size);
}

#include "fetch/response_stream.inc"
#include "fetch/transport.inc"
#include "fetch/scheduler.inc"
#ifdef TILEFINCH_NO_FETCH_TRACE
#define FETCH_REPLAY_LANE_ROUTE(condition, call) do {} while (0)
#else
#include "fetch/trace_media_lane.inc"
#endif
#include "fetch/background_transport.inc"
#include "fetch/preconnect.inc"
#include "fetch/result.inc"

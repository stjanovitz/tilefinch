#include "fetch/fetch_internal.h"
#include "fetch/fetch_probes.h"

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

#include "fetch_peer.h"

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

/* Whether a URL names the user's own network: localhost, an mDNS .local
   name, a single-label intranet name, or an address in a private range.
   A host whose last label is a number is an address however it is spelled
   (134744072, 0x08080808 and 8.8.8.8 are one host to the resolver), so it
   is classified only by that address; the single-label rule applies to
   names alone. An IP literal the policy cannot read is not local. */
bool fetch_url_names_local_network(const char *url)
{
    TilefinchUrl parsed;
    if (url == NULL || !tilefinch_url_parse_long(url, &parsed)) return false;
    const char *host = url + parsed.host_offset;
    size_t length = parsed.host_length;
    if (parsed.ipv6_literal) {
#if defined(AF_INET6) && !defined(__PSP__)
        char literal[64];
        unsigned char ipv6[16];
        if (length < 3u || length - 2u >= sizeof(literal)) return false;
        memcpy(literal, host + 1u, length - 2u);
        literal[length - 2u] = '\0';
        return inet_pton(AF_INET6, literal, ipv6) == 1
            && fetch_private_ipv6(ipv6);
#else
        return false;
#endif
    }
    unsigned char ipv4[4];
    switch (tilefinch_host_ipv4(host, length, ipv4)) {
    case TILEFINCH_HOST_IPV4_ADDRESS:
        return fetch_private_ipv4(ipv4);
    case TILEFINCH_HOST_IPV4_INVALID:
        return false;
    case TILEFINCH_HOST_IPV4_NAME:
        break;
    }
    static const char localhost[] = "localhost";
    size_t local_length = sizeof(localhost) - 1u;
    static const char local_suffix[] = ".local";
    size_t suffix_length = sizeof(local_suffix) - 1u;
    return memchr(host, '.', length) == NULL
        || tilefinch_host_within(host, length, localhost, local_length)
        || (length > suffix_length
            && strncasecmp(host + length - suffix_length,
                           local_suffix, suffix_length) == 0);
}

const char *fetch_effective_user_agent(const FetchRequest *request,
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
    if (!fetch_serialized_headers_valid(serialized)) return false;
    char *line = budget_malloc(budget, strlen(serialized) + 1u);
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
            if (!fetch_header_name_character((unsigned char) *name)) {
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

#if defined(TILEFINCH_HOST_VIEWS) && !defined(TILEFINCH_PSP_OWNED_TRANSPORT)
static unsigned curl_pool_owners;
#else
Budget *fetch_curl_budget;
size_t curl_global_users;
/* Fetch schedulers are cooperatively pumped on the browser thread. Sharing
   DNS and TLS-session caches therefore needs no cross-thread callbacks, and
   avoids repeating expensive handheld DNS, TLS-session, and reusable
   connection setup when a document discovers same-origin resources. */
static CURLSH *curl_shared_state;
#endif
static BudgetConcurrentPool curl_concurrent_pool;
static BudgetConcurrentPoolMetrics curl_last_pool_metrics;
static char curl_global_error[96];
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

static void *curl_malloc_hook(size_t size)
{
    return budget_concurrent_pool_malloc(&curl_concurrent_pool, size);
}

/* Shared DNS-cache lifetime on PSP (curl's default is sixty seconds). */
#define PSP_FETCH_DNS_CACHE_SECONDS 600L

#if defined(__PSP__)
/*
 * The share is used from two threads: the browser thread (page fetches, the
 * scheduler, preconnects, TLS session import and export) and the transport
 * worker. Without lock callbacks libcurl updates its DNS cache, connection
 * pool and TLS session cache unprotected, and the browser thread can preempt
 * the worker in the middle of an update. One recursive lock covers every
 * category: the PSP has one core, so finer locks buy no parallelism, and a
 * single lock cannot deadlock on the order libcurl takes categories in.
 */
static SceUID curl_share_semaphore = -1;
static volatile SceUID curl_share_owner = -1;
static unsigned curl_share_depth;
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
/* Acquisitions, and the ones that found the other thread holding the lock:
   each of those was a concurrent share update before the lock existed. */
static volatile unsigned curl_share_lock_count;
static volatile unsigned curl_share_lock_contended;
#endif

static void curl_share_lock(CURL *handle, curl_lock_data data,
                            curl_lock_access access, void *userptr)
{
    (void) handle; (void) data; (void) access; (void) userptr;
    SceUID self = sceKernelGetThreadId();
    /* Only this thread ever stores its own id here, so reading it without
       the lock cannot mistake another thread's hold for ours. */
    if (curl_share_owner == self) {
        curl_share_depth++;
        return;
    }
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
    curl_share_lock_count++;
    if (sceKernelPollSema(curl_share_semaphore, 1) >= 0) {
        curl_share_owner = self;
        curl_share_depth = 1;
        return;
    }
    curl_share_lock_contended++;
#endif
    if (sceKernelWaitSema(curl_share_semaphore, 1, NULL) < 0) return;
    curl_share_owner = self;
    curl_share_depth = 1;
}

static void curl_share_unlock(CURL *handle, curl_lock_data data,
                              void *userptr)
{
    (void) handle; (void) data; (void) userptr;
    if (curl_share_depth == 0
        || curl_share_owner != sceKernelGetThreadId()) return;
    if (--curl_share_depth == 0) {
        curl_share_owner = -1;
        (void) sceKernelSignalSema(curl_share_semaphore, 1);
    }
}

static bool curl_share_install_lock(CURLSH *share)
{
    curl_share_semaphore = sceKernelCreateSema(
        "tilefinch_curl_share", 0, 1, 1, NULL);
    if (curl_share_semaphore < 0) return false;
    curl_share_owner = -1;
    curl_share_depth = 0;
    return curl_share_setopt(share, CURLSHOPT_LOCKFUNC, curl_share_lock)
               == CURLSHE_OK
        && curl_share_setopt(share, CURLSHOPT_UNLOCKFUNC, curl_share_unlock)
               == CURLSHE_OK;
}

#if defined(TILEFINCH_PSP_VALIDATION_LOG)
static void fetch_curl_share_lock_counters(unsigned *locks,
                                           unsigned *contended)
{
    if (locks != NULL) *locks = curl_share_lock_count;
    if (contended != NULL) *contended = curl_share_lock_contended;
}
#endif

static void curl_share_remove_lock(void)
{
    if (curl_share_semaphore >= 0)
        (void) sceKernelDeleteSema(curl_share_semaphore);
    curl_share_semaphore = -1;
    curl_share_owner = -1;
    curl_share_depth = 0;
}
#else
static bool curl_share_install_lock(CURLSH *share)
{
    (void) share;
    return true;
}
static void curl_share_remove_lock(void) {}
#endif

static void curl_free_hook(void *pointer)
{
    budget_concurrent_pool_free(&curl_concurrent_pool, pointer);
}

static void *curl_realloc_hook(void *pointer, size_t size)
{
    return budget_concurrent_pool_realloc(
        &curl_concurrent_pool, pointer, size);
}

static char *curl_strdup_hook(const char *source)
{
    size_t length = strlen(source);
    char *copy = budget_concurrent_pool_malloc(
        &curl_concurrent_pool, length + 1);
    if (copy != NULL) memcpy(copy, source, length + 1);
    return copy;
}

static void *curl_calloc_hook(size_t count, size_t size)
{
    return budget_concurrent_pool_calloc(
        &curl_concurrent_pool, count, size);
}

#if defined(TILEFINCH_PSP_OWNED_TRANSPORT)
/*
 * Cross-boot TLS session resumption (docs/engineering/PSP_TRANSPORT.md).
 * The share's TLS session cache is
 * seeded from one process-resident bounded store right after the share is
 * created, and exported back into that memory at transport teardown, both
 * through a throwaway share-attached easy handle. Disk is touched only at the
 * first import and an explicit suspend/exit flush. curl_easy_ssls_export/import
 * require the vendored curl built
 * with USE_SSLS_EXPORT=ON; when the store path is unset the whole feature is
 * inert. Failures at any step are silent misses -- a transparent full
 * handshake, never a transfer error. The Mbed TLS version number pins the
 * blob: a mismatched crypto build makes the file a load-side miss.
 */
typedef struct {
    TlsSessionStore *store;
    int64_t now;
    uint64_t sequence;
    size_t added;
} FetchTlsExportContext;

static CURLcode fetch_tls_session_export_cb(
    CURL *curl, void *userptr, const char *session_key,
    const unsigned char *shmac, size_t shmac_len,
    const unsigned char *sdata, size_t sdata_len,
    curl_off_t valid_until, int ietf_tls_id,
    const char *alpn, size_t earlydata_max)
{
    (void) curl; (void) shmac; (void) shmac_len;
    (void) alpn; (void) earlydata_max;
    FetchTlsExportContext *context = userptr;
    /* Suspend exports a cache that mostly holds what the store already has
       (imported at start, or exported at the previous suspend). Re-adding
       it would duplicate entries and rewrite an unchanged file. */
    if (tls_session_store_contains(
            context->store, session_key, sdata, sdata_len))
        return CURLE_OK;
    /* An incrementing sequence gives the store a deterministic recency order
       to break LRU ties within a single export. */
    if (tls_session_store_add(
            context->store, session_key, sdata, sdata_len,
            (int64_t) valid_until, (int32_t) ietf_tls_id,
            context->now, ++context->sequence))
        context->added++;
    return CURLE_OK;
}

static CURL *fetch_tls_share_attached_easy(void)
{
    if (curl_shared_state == NULL) return NULL;
    CURL *easy = curl_easy_init();
    if (easy == NULL) return NULL;
    if (curl_easy_setopt(easy, CURLOPT_SHARE, curl_shared_state) != CURLE_OK) {
        curl_easy_cleanup(easy);
        return NULL;
    }
    return easy;
}

static int64_t fetch_tls_now_seconds(void)
{
    time_t seconds = time(NULL);
    return seconds > 0 ? (int64_t) seconds : 0;
}

static void fetch_tls_import_apply(void *context, const char *key,
                                   const unsigned char *blob,
                                   size_t blob_length, int32_t ietf_tls_id)
{
    (void) ietf_tls_id; /* curl recovers it from the packed session */
    (void) curl_easy_ssls_import((CURL *) context, key, NULL, 0,
                                 blob, blob_length);
}

static void fetch_tls_session_memory_reset(void)
{
    tls_session_store_free(fetch_tls_session_memory);
    fetch_tls_session_memory = NULL;
    fetch_tls_session_load_attempted = false;
    fetch_tls_session_dirty = false;
}

static TlsSessionStore *fetch_tls_session_memory_ensure(void)
{
    if (!fetch_tls_session_load_attempted) {
        fetch_tls_session_load_attempted = true;
        if (fetch_tls_session_store_file[0] != '\0') {
            fetch_tls_session_memory = tls_session_store_load_in(
                &fetch_tls_session_storage,
                fetch_tls_session_store_file,
                (uint32_t) MBEDTLS_VERSION_NUMBER,
                fetch_tls_now_seconds());
        }
    }
    if (fetch_tls_session_memory == NULL)
        fetch_tls_session_memory = tls_session_store_create_in(
            &fetch_tls_session_storage);
    return fetch_tls_session_memory;
}

static void fetch_tls_sessions_import(void)
{
    /* Called once on acquiring the first user, before any transfers. */
    if (atomic_exchange(&fetch_tls_share_retired, false)) {
        fetch_tls_session_memory_reset();
        fetch_tls_session_load_attempted = true;
    }
    if (!fetch_tls_session_persistence_enabled()
        || fetch_tls_session_store_file[0] == '\0') return;
    int64_t now = fetch_tls_now_seconds();
    TlsSessionStore *store = fetch_tls_session_memory_ensure();
    if (store == NULL) return;
    CURL *easy = fetch_tls_share_attached_easy();
    if (easy != NULL) {
        (void) tls_session_store_for_each(
            store, now, fetch_tls_import_apply, easy);
        curl_easy_cleanup(easy);
    }
}

bool fetch_prepare_tls_session_store(void)
{
    return atomic_load(&fetch_tls_share_retired)
        || !fetch_tls_session_persistence_enabled()
        || fetch_tls_session_store_file[0] == '\0'
        || fetch_tls_session_memory_ensure() != NULL;
}

static size_t fetch_tls_sessions_export(void)
{
    if (atomic_load(&fetch_tls_share_retired) || !fetch_tls_session_persistence_enabled()
        || fetch_tls_session_store_file[0] == '\0') return 0;
    CURL *easy = fetch_tls_share_attached_easy();
    if (easy == NULL) return 0;
    size_t added = 0;
    TlsSessionStore *store = fetch_tls_session_memory_ensure();
    if (store != NULL) {
        int64_t now = fetch_tls_now_seconds();
        FetchTlsExportContext context = {
            .store = store, .now = now,
            .sequence = (uint64_t) (now > 0 ? now : 1) << 16
        };
        if (curl_easy_ssls_export(
                easy, fetch_tls_session_export_cb, &context) == CURLE_OK
            && context.added != 0) {
            fetch_tls_session_dirty = true;
            added = context.added;
        }
    }
    curl_easy_cleanup(easy);
    return added;
}

#if defined(TILEFINCH_PSP_VALIDATION_LOG)
/* Validation census of libcurl's shared session cache: which hosts have a
   resumable session. Paired with tilefinch-tls-resumption, it separates "no
   session was ever cached" from "a cached session was not resumed". */
static CURLcode fetch_tls_census_cb(
    CURL *curl, void *userptr, const char *session_key,
    const unsigned char *shmac, size_t shmac_len,
    const unsigned char *sdata, size_t sdata_len,
    curl_off_t valid_until, int ietf_tls_id,
    const char *alpn, size_t earlydata_max)
{
    (void) curl; (void) shmac; (void) shmac_len; (void) sdata;
    (void) earlydata_max;
    unsigned *count = userptr;
    (*count)++;
    psp_log_printf("tilefinch-tls-session: key=%.96s bytes=%u tls=0x%04x "
                   "alpn=%s valid-until=%lld\n",
                   session_key == NULL ? "-" : session_key,
                   (unsigned) sdata_len, (unsigned) ietf_tls_id,
                   alpn == NULL ? "-" : alpn, (long long) valid_until);
    return CURLE_OK;
}
#endif

void fetch_tls_session_census(void)
{
#if defined(TILEFINCH_PSP_VALIDATION_LOG)
    CURL *easy = fetch_tls_share_attached_easy();
    if (easy == NULL) {
        psp_log_printf("tilefinch-tls-session-census: share=absent\n");
        return;
    }
    unsigned count = 0;
    CURLcode code = curl_easy_ssls_export(easy, fetch_tls_census_cb, &count);
    psp_log_printf("tilefinch-tls-session-census: sessions=%u code=%d "
                   "persistence=%d\n", count, (int) code,
                   fetch_tls_session_persistence_enabled() ? 1 : 0);
    curl_easy_cleanup(easy);
#endif
}

bool fetch_tls_session_store_flush(void)
{
    if (atomic_load(&fetch_tls_share_retired)) return true;
    /* A live share holds sessions made since the last export (suspend runs
       with the transport worker still up). Take them first; the share lock
       makes this safe while the worker is using the share. */
    size_t exported = curl_shared_state != NULL
        ? fetch_tls_sessions_export() : 0;
    TF_PROBE(fetch_tls_session_flush(
        curl_shared_state != NULL, exported, fetch_tls_session_dirty));
    (void) exported;
    if (!fetch_tls_session_persistence_enabled()
        || !fetch_tls_session_dirty
        || fetch_tls_session_store_file[0] == '\0')
        return true;
    if (fetch_tls_session_memory == NULL) return false;
    int64_t now = fetch_tls_now_seconds();
    if (tls_session_store_save(
            fetch_tls_session_memory, fetch_tls_session_store_file,
            (uint32_t) MBEDTLS_VERSION_NUMBER, now) != 0) return false;
    fetch_tls_session_dirty = false;
    return true;
}

#endif /* TILEFINCH_PSP_OWNED_TRANSPORT */

bool fetch_tls_session_store_clear(void)
{
#if defined(TILEFINCH_PSP_OWNED_TRANSPORT)
    atomic_store(&fetch_tls_share_retired, true);
#endif
    return fetch_tls_session_store_file[0] == '\0'
        || tls_session_store_remove(fetch_tls_session_store_file) == 0;
}

#if !defined(TILEFINCH_PSP_OWNED_TRANSPORT)
bool fetch_prepare_tls_session_store(void) { return true; }
bool fetch_tls_session_store_flush(void) { return true; }
void fetch_tls_session_census(void) {}
#endif

static bool curl_global_acquire(Budget *budget)
{
    curl_global_error[0] = '\0';
    if (budget == NULL) {
        snprintf(curl_global_error, sizeof(curl_global_error), "%s",
                 "curl received no memory budget");
        return false;
    }
    if (curl_global_users != 0 && fetch_curl_budget != budget) {
        snprintf(curl_global_error, sizeof(curl_global_error), "%s",
                 "curl is active under a different page budget");
        return false;
    }
    if (curl_global_users == 0) {
        if (!fetch_transport_runtime_supported()) {
            snprintf(curl_global_error, sizeof(curl_global_error), "%s",
                     "curl transport is unavailable in this build");
            return false;
        }
#if !defined(__PSP__) || defined(TILEFINCH_PSP_OWNED_TRANSPORT)
        /* TLS seeds from the platform's secure random source (on the PSP,
           the credited entropy pool). Ask it first: curl 8.22 keeps a
           failed TLS init as done, so a refused draw must stop here, where
           the next first user gathers again (the pool keeps its credit).
           The hermetic replay stub and the legacy SDK transport do not seed
           from this source. */
        unsigned char random_probe;
        if (!tilefinch_platform_secure_random(&random_probe, 1u)) {
            snprintf(curl_global_error, sizeof(curl_global_error), "%s",
                     "secure random source is not ready");
            return false;
        }
#endif
#ifdef TILEFINCH_COOPERATIVE_CURL
        if (curl_pool_owners) {
            if (!budget_concurrent_pool_join(&curl_concurrent_pool, budget)) {
                snprintf(curl_global_error, sizeof(curl_global_error), "%s",
                         "curl memory pool admission failed");
                return false;
            }
            fetch_curl_budget = budget;
        } else
#endif
        {
            if (!budget_concurrent_pool_init(
                    &curl_concurrent_pool, budget, BUDGET_CATEGORY_RESOURCE,
                    FETCH_CURL_CONCURRENT_POOL_BYTES)) {
                snprintf(curl_global_error, sizeof(curl_global_error), "%s",
                         "curl 1 MiB memory pool reservation failed");
                return false;
            }
            fetch_curl_budget = budget;
            CURLcode code = curl_global_init_mem(
                CURL_GLOBAL_DEFAULT, curl_malloc_hook, curl_free_hook,
                curl_realloc_hook, curl_strdup_hook, curl_calloc_hook);
            if (code != CURLE_OK) {
                snprintf(curl_global_error, sizeof(curl_global_error),
                         "curl global initialization failed (%d)", (int) code);
                (void) budget_concurrent_pool_metrics(
                    &curl_concurrent_pool, &curl_last_pool_metrics);
                if (budget_concurrent_pool_destroy(&curl_concurrent_pool))
                    fetch_curl_budget = NULL;
                return false;
            }
        }
#ifdef TILEFINCH_COOPERATIVE_CURL
        ++curl_pool_owners;
#endif
        curl_shared_state = curl_share_init();
        /* Every share category is an optimization. A PSP curl build that
           cannot create or configure the share can still perform correct
           transfers through each easy/multi handle's own caches. Never turn
           an unavailable cache into "network request could not start." */
        /* A share that cannot be locked is not shared safely: go without. */
        if (curl_shared_state != NULL
            && !curl_share_install_lock(curl_shared_state)) {
            (void) curl_share_cleanup(curl_shared_state);
            curl_shared_state = NULL;
            curl_share_remove_lock();
        }
        if (curl_shared_state != NULL) {
            CURLSHcode dns_share = curl_share_setopt(
                curl_shared_state, CURLSHOPT_SHARE, CURL_LOCK_DATA_DNS);
            CURLSHcode tls_share = curl_share_setopt(
                curl_shared_state, CURLSHOPT_SHARE,
                CURL_LOCK_DATA_SSL_SESSION);
            if (dns_share != CURLSHE_OK || tls_share != CURLSHE_OK) {
                TF_PROBE(fetch_curl_share_disabled(
                    (int) dns_share, (int) tls_share));
                (void) curl_share_cleanup(curl_shared_state);
                curl_shared_state = NULL;
                curl_share_remove_lock();
            } else {
                CURLSHcode connection_share = curl_share_setopt(
                    curl_shared_state, CURLSHOPT_SHARE,
                    CURL_LOCK_DATA_CONNECT);
                TF_PROBE(fetch_curl_connect_share(
                    (int) connection_share));
                (void) connection_share;
            }
        }
#if defined(TILEFINCH_PSP_OWNED_TRANSPORT)
        /* Seed the fresh share's TLS session cache from the on-stick store so
           the first connection to a previously-visited host can resume. */
        fetch_tls_sessions_import();
#endif
    }
    curl_global_users++;
    return true;
}

static bool curl_easy_attach_shared_state(CURL *easy)
{
    if (easy == NULL) return false;
#if defined(__PSP__)
    /* The PSP network ABI is IPv4-only. Letting libcurl attempt an AAAA
       address asks sceNetInetInetPton() for AF_INET6, which real firmware
       cannot service and PPSSPP rejects before the IPv4 candidate is tried.
       Keep this at the shared easy-handle boundary so document requests,
       resources, media, preconnects, and WebSockets cannot diverge. */
    if (curl_easy_setopt(easy, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4)
        != CURLE_OK) return false;
    /* The firmware resolver hangs on roughly one lookup in fifteen (see
       psp_network_dns_guard). libcurl's default sixty-second cache made
       every video open repeat the same few lookups; a resolved address
       for these hosts stays valid far longer than one browsing session
       step, so each hang we avoid is a stall the user never sees. */
    if (curl_easy_setopt(
            easy, CURLOPT_DNS_CACHE_TIMEOUT, PSP_FETCH_DNS_CACHE_SECONDS)
        != CURLE_OK) return false;
#endif
    return curl_shared_state == NULL
        || curl_easy_setopt(
               easy, CURLOPT_SHARE, curl_shared_state) == CURLE_OK;
}

static bool curl_global_release(void)
{
    if (curl_global_users == 0) return false;
    curl_global_users--;
    if (curl_global_users == 0) {
#if defined(TILEFINCH_PSP_OWNED_TRANSPORT)
        /* Retain the session cache in bounded process memory. Controlled
           suspend/exit owns the only Memory Stick flush. */
        (void) fetch_tls_sessions_export();
#endif
        if (curl_shared_state != NULL) {
            (void) curl_share_cleanup(curl_shared_state);
            curl_shared_state = NULL;
        }
        curl_share_remove_lock();
#ifdef TILEFINCH_COOPERATIVE_CURL
        if (curl_pool_owners > 1) {
            if (!budget_concurrent_pool_leave(&curl_concurrent_pool, fetch_curl_budget)) return false;
            --curl_pool_owners;
            fetch_curl_budget = NULL;
            return true;
        }
        curl_pool_owners = 0;
#endif
        curl_global_cleanup();
        (void) budget_concurrent_pool_metrics(
            &curl_concurrent_pool, &curl_last_pool_metrics);
#if !defined(__PSP__)
        if (tilefinch_trace_curl_pool()) {
            fprintf(stderr,
                    "tilefinch-curl-pool: limit=%zu peak=%zu current=%zu "
                    "active=%zu allocations=%zu frees=%zu failures=%zu\n",
                    curl_last_pool_metrics.limit,
                    curl_last_pool_metrics.peak,
                    curl_last_pool_metrics.current,
                    curl_last_pool_metrics.active_allocations,
                    curl_last_pool_metrics.allocation_count,
                    curl_last_pool_metrics.free_count,
                    curl_last_pool_metrics.failure_count);
        }
#endif
        if (!budget_concurrent_pool_destroy(&curl_concurrent_pool)) {
            char cleanup_error[192];
            snprintf(
                cleanup_error, sizeof(cleanup_error),
                "curl-memory-cleanup current=%zu active=%zu allocs=%zu "
                "frees=%zu status=FAIL",
                curl_last_pool_metrics.current,
                curl_last_pool_metrics.active_allocations,
                curl_last_pool_metrics.allocation_count,
                curl_last_pool_metrics.free_count);
            tilefinch_platform_log_message(cleanup_error);
            return false;
        }
        fetch_curl_budget = NULL;
    }
    return true;
}

bool fetch_enforce_response_credential_policy(WriteContext *context)
{
    if (context == NULL
        || context->credentials == FETCH_CREDENTIALS_INCLUDE) return true;
    const char *response_url = context->result->effective_url;
    bool response_eligible =
        context->credentials == FETCH_CREDENTIALS_SAME_ORIGIN
        && context->credential_origin != NULL
        && context->credential_origin[0] != '\0'
        && !context->credentials_tainted
        && response_url[0] != '\0'
        && tilefinch_url_same_origin(context->credential_origin, response_url);
    if (response_eligible) return true;
    context->credentials_tainted = true;
    fetch_result_discard_cookies_from(
        context->result, context->response_cookie_start);
    return true;
}

struct FetchHopState {
    Budget *budget;
    const FetchRequest *base;
    /* HSTS is session authority, not cookie mutation state. Scheduled fetches
       discard their live cookie-session field after snapshotting cookies, so
       retain this engine-lifetime pointer separately for redirect admission. */
    BrowserSession *security_session;
    /* url is the fragmentless HTTP/cache identity; logical_url is the
       normalized browser-visible URL whose fragment follows redirect rules. */
    char *url;
    char *logical_url;
    char *initiator;
    char *method;
    char *extra_headers;
    char *referer;
    char *referrer_source;
    char referrer_policy[FETCH_REFERRER_POLICY_LIMIT];
    char *origin;
    char *fetch_site;
    /* This hop's User-Agent, NULL for the shipping one. A top-level
       navigation's hop takes its target's identity (site_identity.h). */
    const char *user_agent;
    BrowserCookieOverlay *cookie_overlay;
    char *cookie_initiator;
    char *cookie_top_level;
    TilefinchRequestMode cookie_mode;
    TilefinchCredentialsMode cookie_credentials;
    TilefinchRequestDestination cookie_destination;
    bool cookie_top_level_navigation;
    bool cookie_user_activated;
    bool cookie_initiator_opaque;
    /* This hop's Cookie header, NULL when it sends none. */
    char *cookie_header;
    size_t redirects;
    uint32_t redirect_transition_hashes[FETCH_REDIRECT_LIMIT];
    uint8_t redirect_transition_count;
    bool redirect_loop_detected;
    /* fetch_hop_advance() found the redirect's Location too long for a hop
       of this request, or not kept whole by the transport. */
    bool location_too_long;
    /* The current response's Location as it arrived, whole (budget-owned;
       an empty string for an empty field) and NULL without one; or that it
       was TILEFINCH_URL_LONG_LIMIT bytes or more, which nothing follows.
       Cleared at the next response's status line. */
    char *response_location;
    bool response_location_oversize;
    uint64_t deadline_ns;
    long timeout_ms;
    bool body_enabled;
    bool fetch_site_none;
    /* The chain has left the initiator's origin: no later hop is same-origin. */
    bool fetch_site_crossed;
    /* An opaque initiator (e.g. sandboxed iframe) is never same-origin with
       any URL, even its nominal host. */
    bool initiator_opaque;
    /* A POST became GET on a navigation, which carries no Origin. */
    bool origin_dropped;
    bool origin_tainted;
    bool credentials_tainted;
    bool client_hints_tainted;
    FetchPrivateNetworkGuard private_network;
};

const char *fetch_hop_logical_url(const FetchHopState *hop)
{
    return hop == NULL ? NULL : hop->logical_url;
}

const char *fetch_hop_wire_url(const FetchHopState *hop)
{
    return hop == NULL ? NULL : hop->url;
}

void fetch_hop_clear_location(FetchHopState *hop)
{
    if (hop == NULL) return;
    budget_free(hop->budget, hop->response_location);
    hop->response_location = NULL;
    hop->response_location_oversize = false;
}

/* False only when memory for the copy is refused. A response's first
   Location counts, as in the header snapshot. */
bool fetch_hop_note_location(FetchHopState *hop, const char *value,
                                    size_t length)
{
    if (hop == NULL || hop->response_location != NULL
        || hop->response_location_oversize) return true;
    if (length >= TILEFINCH_URL_LONG_LIMIT) {
        hop->response_location_oversize = true;
        return true;
    }
    hop->response_location = budget_malloc(hop->budget, length + 1u);
    if (hop->response_location == NULL) return false;
    memcpy(hop->response_location, value, length);
    hop->response_location[length] = '\0';
    return true;
}

/* The hop's address is one only a redirect chain's intermediate hop, or a
   script's request that was not redirected, may have. */
bool fetch_hop_ends_on_long_url(const FetchHopState *hop)
{
    return hop != NULL
        && (hop->redirects != 0 || fetch_request_is_navigation(hop->base))
        && ((hop->url != NULL
             && strlen(hop->url) >= TILEFINCH_URL_SERIALIZED_LIMIT)
            || (hop->logical_url != NULL
                && strlen(hop->logical_url)
                       >= TILEFINCH_URL_SERIALIZED_LIMIT));
}

static bool fetch_hop_cors_response_required(const FetchHopState *hop)
{
    return hop != NULL && hop->base != NULL && hop->base->enforce_cors
        && (hop->initiator_opaque || hop->origin_tainted
            || !tilefinch_url_same_origin(hop->initiator, hop->url));
}

static bool fetch_hop_credentials_included(const FetchHopState *hop)
{
    if (hop == NULL || hop->base == NULL) return true;
    return hop->base->credentials == FETCH_CREDENTIALS_INCLUDE
        || (hop->base->credentials == FETCH_CREDENTIALS_SAME_ORIGIN
            && !hop->credentials_tainted);
}

bool fetch_enforce_response_cors_policy(WriteContext *context)
{
    if (context == NULL || context->result == NULL) return false;
    FetchHopState *hop = context->hop;
    if (hop == NULL) return true;
    context->result->redirect_origin_tainted = hop->origin_tainted;
    if (!fetch_hop_cors_response_required(hop)) return true;
    bool cached_response_validated = hop->base != NULL
        && hop->base->cors_cached_response_validated
        && context->result->status_code == 304
        && !hop->origin_tainted && hop->redirects == 0;
    if (fetch_cors_response_allows_with_cached_304(
            context->result, hop->origin,
            fetch_hop_credentials_included(hop),
            cached_response_validated)) return true;
    context->cors_rejected = true;
    snprintf(context->result->error, sizeof(context->result->error),
             "CORS response denied by access-control policy");
    return false;
}

static char *hop_copy(Budget *budget, const char *value, size_t limit)
{
    if (value == NULL || value[0] == '\0') return NULL;
    size_t length = strlen(value);
    if (length > limit) return NULL;
    char *copy = budget_malloc(budget, length + 1);
    if (copy != NULL) memcpy(copy, value, length + 1);
    return copy;
}

static char *hop_normalized_url(Budget *budget, const char *value)
{
    if (budget == NULL || value == NULL) return NULL;
    /* Longer than TILEFINCH_URL_SERIALIZED_LIMIT for a script's request. */
    size_t capacity = strlen(value) < TILEFINCH_URL_SERIALIZED_LIMIT
        ? TILEFINCH_URL_SERIALIZED_LIMIT : TILEFINCH_URL_LONG_LIMIT;
    char *copy = budget_malloc(budget, capacity);
    if (copy == NULL) return NULL;
    if (!tilefinch_url_normalize_long(value, copy, capacity)) {
        budget_free(budget, copy);
        return NULL;
    }
    size_t length = strlen(copy);
    char *trimmed = budget_realloc(budget, copy, length + 1);
    return trimmed == NULL ? copy : trimmed;
}
#include "fetch/transport.inc"
#include "fetch/scheduler.inc"
#include "fetch/background_transport.inc"
#include "fetch/preconnect.inc"

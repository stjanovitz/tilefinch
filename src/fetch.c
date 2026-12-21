#include "fetch/fetch_internal.h"

char fetch_ca_bundle[1024];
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
/* A pinned bundle is a user file the app validated: the published blob must
   have the digest of the bytes it validated, or the transport publishes the
   fallback (the bundle configured before the pin) instead. */
static uint8_t fetch_ca_pin_digest[TILEFINCH_CA_BUNDLE_SHA256_BYTES];
static bool fetch_ca_pinned;
static char fetch_ca_pin_fallback[sizeof(fetch_ca_bundle)];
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

static void fetch_ca_pin_clear(void)
{
#ifdef TILEFINCH_FETCH_CA_BLOB
    fetch_ca_pinned = false;
    fetch_ca_pin_fallback[0] = '\0';
#endif
}

bool fetch_set_ca_bundle_path(const char *path)
{
    if (curl_global_users != 0) return false;
    if (path == NULL || path[0] == '\0') {
        fetch_ca_bundle[0] = '\0';
        fetch_ca_pin_clear();
        fetch_ca_blob_reset();
        return true;
    }
    size_t length = strlen(path);
    if (length >= sizeof(fetch_ca_bundle)
        || memchr(path, '\r', length) != NULL
        || memchr(path, '\n', length) != NULL) return false;
    fetch_ca_pin_clear();
    if (strcmp(fetch_ca_bundle, path) == 0) return true;
    memcpy(fetch_ca_bundle, path, length + 1);
    /* Invalidate any blob cached from a previous path; it is re-read lazily. */
    fetch_ca_blob_reset();
    return true;
}

bool fetch_set_pinned_ca_bundle_path(
    const char *path, const uint8_t digest[TILEFINCH_CA_BUNDLE_SHA256_BYTES])
{
#ifdef TILEFINCH_FETCH_CA_BLOB
    /* The pin needs the configured bundle as its fallback; a CAINFO path
       (no blob, no digest) cannot be held to it. */
    if (curl_global_users != 0 || digest == NULL || fetch_ca_bundle[0] == '\0'
        || fetch_ca_pinned || path == NULL || strcmp(path, fetch_ca_bundle) == 0)
        return false;
    char fallback[sizeof(fetch_ca_bundle)];
    memcpy(fallback, fetch_ca_bundle, sizeof(fallback));
    if (!fetch_set_ca_bundle_path(path)) return false;
    memcpy(fetch_ca_pin_fallback, fallback, sizeof(fallback));
    memcpy(fetch_ca_pin_digest, digest, sizeof(fetch_ca_pin_digest));
    fetch_ca_pinned = true;
    return true;
#else
    (void) path;
    (void) digest;
    return false;
#endif
}

bool fetch_ca_bundle_pinned(void)
{
#ifdef TILEFINCH_FETCH_CA_BLOB
    return fetch_ca_pinned;
#else
    return false;
#endif
}

bool fetch_ca_bundle_pinned_digest(
    uint8_t digest[TILEFINCH_CA_BUNDLE_SHA256_BYTES])
{
#ifdef TILEFINCH_FETCH_CA_BLOB
    if (!fetch_ca_pinned) return false;
    memcpy(digest, fetch_ca_pin_digest, TILEFINCH_CA_BUNDLE_SHA256_BYTES);
    return true;
#else
    (void) digest;
    return false;
#endif
}

#ifdef TILEFINCH_FETCH_CA_BLOB
/* The pinned file could not be read or is not the bytes that were
   validated: drop it for the fallback. False when nothing is left to load,
   so the caller fails closed. */
static bool fetch_ca_pin_refuse(void)
{
    fetch_ca_blob_reset();
    if (!fetch_ca_pinned) return false;
    fetch_ca_pinned = false;
    memcpy(fetch_ca_bundle, fetch_ca_pin_fallback, sizeof(fetch_ca_bundle));
    fetch_ca_pin_fallback[0] = '\0';
    return fetch_ca_bundle[0] != '\0';
}

static bool fetch_ca_pin_matches(void)
{
    return !fetch_ca_pinned
        || memcmp(fetch_ca_blob_digest, fetch_ca_pin_digest,
                  sizeof(fetch_ca_pin_digest)) == 0;
}
#endif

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
    /* Every refusal of a pinned file moves to its fallback; the next step
       opens that one. */
    if (fetch_ca_read_file < 0) {
        SceIoStat info = {0};
        if (sceIoGetstat(fetch_ca_bundle, &info) < 0 || info.st_size <= 0
            || (uint64_t) info.st_size > sizeof(fetch_ca_blob_psp_storage))
            return fetch_ca_pin_refuse();
        fetch_ca_read_file = sceIoOpen(fetch_ca_bundle, PSP_O_RDONLY, 0);
        if (fetch_ca_read_file < 0) return fetch_ca_pin_refuse();
        fetch_ca_read_size = (size_t) info.st_size;
        fetch_ca_read_offset = 0;
        return true;
    }
    if (fetch_ca_read_offset < fetch_ca_read_size) {
        size_t amount = fetch_ca_read_size - fetch_ca_read_offset;
        if (amount > 4096u) amount = 4096u;
        int received = sceIoRead(fetch_ca_read_file,
            fetch_ca_blob_psp_storage + fetch_ca_read_offset, amount);
        if (received <= 0 || (size_t) received > amount)
            return fetch_ca_pin_refuse();
        fetch_ca_read_offset += (size_t) received;
        return true;
    }
    unsigned char excess;
    int tail = sceIoRead(fetch_ca_read_file, &excess, 1u);
    int closed = sceIoClose(fetch_ca_read_file);
    fetch_ca_read_file = -1;
    if (tail != 0 || closed < 0 || !tilefinch_sha256_digest(
            fetch_ca_blob_psp_storage, fetch_ca_read_size, fetch_ca_blob_digest)
        || !fetch_ca_pin_matches()) {
        return fetch_ca_pin_refuse();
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
#if !defined(__PSP__)
static bool fetch_ca_blob_read_file(void)
{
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
}
#endif

/* Reads the configured trust bundle into fetch_ca_blob_data once, caching it
   until the path changes. Returns true when a blob is available. */
bool fetch_ca_blob_ensure(void)
{
    if (fetch_ca_bundle[0] == '\0') return false;
    if (fetch_ca_blob_data != NULL
        && strcmp(fetch_ca_blob_source, fetch_ca_bundle) == 0) {
        return true;
    }
#if defined(__PSP__)
    /* Foreground demand finishes exactly the same bounded reader, including
       a partial idle read. Even a backend returning one byte per call has
       at most the fixed bundle ceiling plus open/publication steps, for the
       pinned file and then its fallback. */
    for (size_t step = 0; step < 2u * (sizeof(fetch_ca_blob_psp_storage) + 3u);
         step++) {
        bool complete = false;
        if (!fetch_prepare_ca_bundle_step(&complete)) return false;
        if (complete) return true;
    }
    fetch_ca_blob_reset();
    return false;
#else
    /* A pinned file, then at most its fallback. */
    for (unsigned attempt = 0; attempt < 2u; attempt++) {
        if (fetch_ca_blob_read_file() && fetch_ca_pin_matches()) return true;
        if (!fetch_ca_pin_refuse()) return false;
    }
    return false;
#endif
}
#endif /* TILEFINCH_FETCH_CA_BLOB */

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

long fetch_http_version_from_status_line(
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

bool fetch_transport_runtime_supported(void)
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
bool fetch_configure_icy_status(CURL *easy, bool enabled)
{
    static char icy_prefix[] = "ICY";
    static struct curl_slist icy_alias = {icy_prefix, NULL};
    return curl_easy_setopt(
               easy, CURLOPT_HTTP200ALIASES,
               enabled ? &icy_alias : NULL) == CURLE_OK;
}

bool fetch_configure_http_version(CURL *easy)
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

static bool fetch_transport_hop_is_tls(CURL *easy)
{
    char *url = NULL;
    return curl_easy_getinfo(easy, CURLINFO_EFFECTIVE_URL, &url) == CURLE_OK
        && url != NULL && strncasecmp(url, "https://", 8) == 0;
}

void fetch_transport_timing_sample(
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
void fetch_handshake_sample(CURL *easy, FetchHandshakeSample *sample)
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

void fetch_tls_counters_add(FetchTlsHandshakeCounters *counters,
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

FetchTlsHandshakeCounters fetch_tls_counters;

/* Records one completed transport hop into the process-wide totals and, when
   the hop belongs to a scheduler, that scheduler's own view. */
void fetch_tls_counters_record(CURL *easy,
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
void fetch_capture_tls_security(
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

void fetch_result_capture_tls_version(CURL *easy, FetchResult *result)
{
    if (result == NULL) return;
    fetch_capture_tls_security(
        easy, result->tls_version, sizeof(result->tls_version),
        result->tls_peer_issuer, sizeof(result->tls_peer_issuer), false);
}

void fetch_result_set_transport_info(CURL *easy, FetchResult *result)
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

void fetch_result_log_transport(const FetchResult *result)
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


bool fetch_configure_tls(CURL *easy)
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

/* The lab's diagnostic mobile-Safari identity, under the same gate as the
   realm's (js_runtime_host.c), so requests and the page's navigator agree
   in every build. Shipping builds answer without a getenv per request. */
bool fetch_diagnostic_mobile_safari(void)
{
    return tilefinch_lab_getenv("TILEFINCH_DIAGNOSTIC_MOBILE_SAFARI") != NULL;
}

#include "fetch/result.inc"

/* Page-visible networking: fetch/XHR bindings, the CORS request/response
   engine, response cookie/header recording, and the dynamic-script network
   machinery (task lifecycle, caches, admission, ready execution).  Split
   from js_runtime.c; shares the runtime internals through
   js_runtime_internal.h. */
#include "js_runtime_internal.h"
#include "data_url.h"

#include "tilefinch/script_admission.h"
#include "tilefinch/script_split.h"
#include "tilefinch/content_blocker.h"
#include "tilefinch/media_discovery.h"
#ifndef TILEFINCH_LIBRARY
#include "tilefinch/multiplayer.h"
#endif
#include "tilefinch/platform.h"
#include "fnv1a.h"
#include "tilefinch/url.h"
#include "tilefinch/resource_integrity.h"
#include "tilefinch/script_loader.h"
#include "tilefinch/text_encoding.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>

/* Connect budget for optional dynamic script requests (see the request
   literal in the dynamic task fetch). */
#define JS_DYNAMIC_SCRIPT_CONNECT_TIMEOUT_MS 8000L

void js_rt_remember_media_json(DomBridge *bridge, const FetchResult *fetched,
                               TilefinchRequestDestination destination)
{
    if (destination == TILEFINCH_DESTINATION_FETCH && !bridge->opaque_origin
        && bridge->host != NULL
        && bridge->host->document_scope == SCRIPT_DOCUMENT_SCOPE_TOP_LEVEL)
        media_json_response_remember(
            bridge->document, bridge->document_url, fetched->effective_url,
            fetched->status_code, fetched->data, fetched->length,
            bridge->session != NULL && content_blocker_player_page(
                bridge->session->content_blocker, bridge->document_url));
}

#if !defined(TILEFINCH_NO_TRACE) || defined(TILEFINCH_PSP_VALIDATION_LOG)
static void copy_response_header_value(const FetchResult *fetched,
                                       const char *wanted, char *output,
                                       size_t capacity)
{
    if (fetched == NULL || wanted == NULL || output == NULL || capacity == 0) {
        return;
    }
    output[0] = '\0';
    size_t wanted_length = strlen(wanted);
    size_t offset = 0;
    while (offset < fetched->response_headers_length) {
        const char *line = fetched->response_headers + offset;
        const char *end = memchr(line, '\n',
                                 fetched->response_headers_length - offset);
        size_t length = end == NULL
            ? fetched->response_headers_length - offset
            : (size_t) (end - line);
        const char *colon = memchr(line, ':', length);
        if (colon != NULL && (size_t) (colon - line) == wanted_length
            && strncasecmp(line, wanted, wanted_length) == 0) {
            const char *value = colon + 1;
            const char *limit = line + length;
            while (value < limit && isspace((unsigned char) *value)) value++;
            while (limit > value
                   && isspace((unsigned char) limit[-1])) limit--;
            size_t value_length = (size_t) (limit - value);
            if (value_length >= capacity) value_length = capacity - 1;
            memcpy(output, value, value_length);
            output[value_length] = '\0';
            return;
        }
        offset += length + (end == NULL ? 0 : 1);
    }
}

void js_rt_record_network_response(ScriptResult *result,
                             const FetchResult *fetched)
{
    if (result == NULL || fetched == NULL) return;
#ifndef TILEFINCH_NO_TRACE
    if (getenv("TILEFINCH_TRACE_NETWORK_RESPONSES") != NULL) {
        size_t shown = fetched->length < 64u ? fetched->length : 64u;
        fprintf(stderr,
                "tilefinch-network-response: status=%ld bytes=%zu "
                "url=\"%s\" body-prefix-hex=\"",
                fetched->status_code, fetched->length,
                fetched->effective_url);
        for (size_t i = 0; i < shown; i++) {
            fprintf(stderr, "%02x", (unsigned char) fetched->data[i]);
        }
        fprintf(stderr, "\" truncated=%d\n",
                fetched->length > shown ? 1 : 0);
    }
#endif
    result->last_network_status = fetched->status_code;
    snprintf(result->last_network_url, sizeof(result->last_network_url), "%s",
             fetched->effective_url);
    result->last_network_response_bytes = fetched->length;
    /* The body hash is a lab diagnostic (interactive_main prints it). A
       64-bit multiply per byte is soft work on the PSP, so trace-free
       builds leave the field zero. */
#ifndef TILEFINCH_NO_TRACE
    result->last_network_body_hash =
        fnv1a64(FNV1A64_SEED, fetched->data, fetched->length);
#else
    result->last_network_body_hash = 0;
#endif
    snprintf(result->last_network_content_type,
             sizeof(result->last_network_content_type), "%s",
             fetched->content_type);
    copy_response_header_value(fetched, "content-encoding",
                               result->last_network_content_encoding,
                               sizeof(result->last_network_content_encoding));
    snprintf(result->last_network_server,
             sizeof(result->last_network_server), "%s", fetched->server);
    snprintf(result->last_network_cf_ray,
             sizeof(result->last_network_cf_ray), "%s", fetched->cf_ray);
    snprintf(result->last_network_cf_mitigated,
             sizeof(result->last_network_cf_mitigated), "%s",
             fetched->cf_mitigated);
    size_t shown = fetched->length < 16 ? fetched->length : 16;
    size_t at = 0;
    for (size_t i = 0;
         i < shown && at + 2 < sizeof(result->last_network_body_prefix); i++) {
        int written = snprintf(result->last_network_body_prefix + at,
                               sizeof(result->last_network_body_prefix) - at,
                               "%02x", (unsigned char) fetched->data[i]);
        if (written != 2) break;
        at += 2;
    }
    result->last_network_body_prefix[at] = '\0';
}
#endif

#define JS_FETCH_MAXIMUM_BYTES (1024u * 1024u)
#define JS_FETCH_RESPONSE_CEILING (8u * 1024u * 1024u)
/* The request body a page may send while its Budget has no room beyond the
   response floor: native code copies a body twice on its way out. */
#define JS_FETCH_REQUEST_FLOOR (256u * 1024u)

/* Keep exactly one eager JavaScript representation of a native response.
   Fetch bodies are byte sequences regardless of MIME type.  Decoding here
   would irreversibly replace invalid UTF-8 before arrayBuffer()/bytes()/Blob
   consumers can observe the transport payload. */
bool js_rt_script_set_response_body(JSContext *context, JSValue response,
                                    const FetchResult *fetched,
                                    bool prefer_text)
{
    if (context == NULL || fetched == NULL || JS_IsException(response)) {
        return false;
    }
    if (js_rt_define_field(context, response, "bodyLength",
            JS_NewInt64(context, (int64_t) fetched->length)) < 0) {
        return false;
    }
    /* XMLHttpRequest's default/text representations need only the decoded
       string. Building an ArrayBuffer copy first can consume the remaining
       per-realm heap and make the subsequent string fail, even though the
       native response and final string each fit independently. Keep Fetch
       byte-canonical, and keep malformed XHR input on the JavaScript
       decoder so its replacement behavior remains exact. */
    /* Admission has already enforced the configured/Budget-derived limit.
       The 1 MiB floor is not a decoding ceiling: a larger admitted text XHR
       otherwise becomes byte-backed and fails the public decoder's bound. */
    if (prefer_text && fetched->length <= JS_FETCH_RESPONSE_CEILING
        && tilefinch_utf8_valid((const unsigned char *) fetched->data,
                                fetched->length)) {
        const uint8_t *bytes = (const uint8_t *) fetched->data;
        size_t length = fetched->length;
        if (length >= 3u && bytes[0] == 0xefu && bytes[1] == 0xbbu
            && bytes[2] == 0xbfu) {
            bytes += 3u;
            length -= 3u;
        }
        return js_rt_define_field(context, response, "body",
            JS_NewStringLen(context, (const char *) bytes, length)) >= 0;
    }
    return js_rt_define_field(context, response, "bodyBytes",
        JS_NewArrayBufferCopy(context, (const uint8_t *) fetched->data,
                              fetched->length)) >= 0;
}

/* Modern SPA API payloads such as custom emoji inventories and trending
   timelines run to several megabytes.  The per-response cap scales with the
   configured script file budget so constrained profiles keep their
   small reservations while SPA-sized budgets admit real payloads. */
size_t js_fetch_response_limit(const DomBridge *bridge)
{
    size_t limit = JS_FETCH_MAXIMUM_BYTES;
    if (bridge != NULL && bridge->maximum_script_file_bytes > limit) {
        limit = bridge->maximum_script_file_bytes;
        if (limit > JS_FETCH_RESPONSE_CEILING) limit = JS_FETCH_RESPONSE_CEILING;
        /* The script ceiling is a sanity bound now, not a memory budget:
           above the 1 MiB floor, a response may use only what the page
           Budget can stage beside its presentation reserve. Unlike a
           dynamic script's bound, this one does not evict optional caches
           up front: pages poll fetch() far more often than they load
           scripts, most responses never approach the bound, and the 1 MiB
           floor already covers ordinary payloads (the Budget's reclaim
           hook still frees caches when a large body really arrives). */
        if (bridge->budget != NULL) {
            size_t affordable = script_admission_affordable_bytes(
                bridge->budget, JS_FETCH_MAXIMUM_BYTES, false);
            if (limit > affordable) limit = affordable;
        }
    }
    return limit;
}
size_t js_fetch_request_limit(const DomBridge *bridge)
{
    size_t limit = js_fetch_response_limit(bridge);
    if (limit <= JS_FETCH_MAXIMUM_BYTES) limit = JS_FETCH_REQUEST_FLOOR;
    return limit < FETCH_REQUEST_BODY_LIMIT ? limit : FETCH_REQUEST_BODY_LIMIT;
}
/* What one in-flight fetch() holds of the realm's fetch pool: its response
   bound, but never more than the share that keeps
   SCRIPT_RUNTIME_FETCH_POOL_MINIMUM_REQUESTS of them admissible together. */
static size_t js_fetch_pool_charge(size_t pool, size_t bound)
{
    size_t share = pool / SCRIPT_RUNTIME_FETCH_POOL_MINIMUM_REQUESTS;
    return share != 0 && bound > share ? share : bound;
}
#define JS_FETCH_OPAQUE_MAXIMUM_BYTES (64u * 1024u)
#define JS_FETCH_MAXIMUM_ACCEPT_BYTES 511u

typedef struct {
    TilefinchRequestContext context;
    const TilefinchContentSecurityPolicy *content_security_policy;
    const char *referrer_source;
    const char *referrer_policy;
} ScriptRequestPolicy;

static bool script_request_policy_prepare(
    DomBridge *bridge, const char *target_url, const char *method,
    TilefinchRequestMode mode, TilefinchCredentialsMode credentials,
    TilefinchRequestDestination destination, bool allow_cross_origin,
    ScriptRequestPolicy *policy)
{
    if (bridge == NULL || target_url == NULL || policy == NULL) return false;
    memset(policy, 0, sizeof(*policy));
    policy->context = (TilefinchRequestContext) {
        .target_url = target_url,
        .initiator_url = bridge->document_url,
        .top_level_url = bridge->top_level_url,
        .method = method,
        .mode = mode,
        .credentials = credentials,
        .destination = destination,
        .initiator_opaque = bridge->opaque_origin
    };
    /* An opaque origin is never same-origin with its committed URL. Fetch's
       default SAME_ORIGIN credentials mode therefore becomes an actual OMIT
       request; explicit INCLUDE remains available subject to CORS/SameSite. */
    if (policy->context.initiator_opaque
        && policy->context.credentials
               == TILEFINCH_CREDENTIALS_SAME_ORIGIN) {
        policy->context.credentials = TILEFINCH_CREDENTIALS_OMIT;
    }
    policy->referrer_source = bridge->document_url;
    policy->referrer_policy = bridge->referrer_policy;
    policy->content_security_policy =
        &bridge->document->content_security_policy;
    if (!tilefinch_request_context_valid(&policy->context)
        || (!allow_cross_origin
            && !tilefinch_request_same_origin(&policy->context))) {
        return false;
    }
    return true;
}

static const FetchRequest *script_request_policy_apply(
    const ScriptRequestPolicy *policy, const BrowserSession *session,
    const FetchRequest *transport, FetchPreparedPageRequest *prepared)
{
    if (policy == NULL || prepared == NULL
        || !fetch_prepare_page_request_context(
            &policy->context, policy->referrer_source,
            policy->referrer_policy, session,
            policy->content_security_policy, NULL, transport,
            prepared, NULL)) return NULL;
    return fetch_prepared_page_request(prepared);
}

/* Read the author-controlled Request referrer knobs only after the ordinary
   request shape has passed its cheap validation.  The prepared-page builder
   remains authoritative for the actual Referer field and redirect updates;
   this helper merely selects its immutable source and policy inputs. */
static bool script_request_policy_read_referrer(
    JSContext *context, DomBridge *bridge, int argc, JSValueConst *argv,
    int referrer_index, int policy_index, ScriptRequestPolicy *policy,
    const char **referrer_text_out, const char **policy_text_out)
{
    if (context == NULL || bridge == NULL || policy == NULL
        || referrer_text_out == NULL || policy_text_out == NULL) return false;
    *referrer_text_out = NULL;
    *policy_text_out = NULL;
    if (argc > referrer_index && !JS_IsUndefined(argv[referrer_index])) {
        size_t length = 0;
        const char *value = JS_ToCStringLen(
            context, &length, argv[referrer_index]);
        if (value == NULL) return false;
        *referrer_text_out = value;
        if (strlen(value) != length) return false;
        if (value[0] == '\0') {
            policy->referrer_source = NULL;
        } else if (strcmp(value, "about:client") == 0) {
            policy->referrer_source = bridge->document_url;
        } else {
            TilefinchUrl parsed;
            if (!tilefinch_url_parse(value, &parsed)
                || bridge->document_url == NULL) return false;
            policy->referrer_source = tilefinch_url_same_origin(
                bridge->document_url, value) ? value : bridge->document_url;
        }
    }
    if (argc > policy_index && !JS_IsUndefined(argv[policy_index])) {
        size_t length = 0;
        const char *value = JS_ToCStringLen(
            context, &length, argv[policy_index]);
        if (value == NULL) return false;
        *policy_text_out = value;
        if (strlen(value) != length
            || !tilefinch_referrer_policy_valid(value)) return false;
        if (value[0] != '\0') policy->referrer_policy = value;
    }
    return true;
}

static void script_request_policy_free_referrer(
    JSContext *context, const char *referrer_text, const char *policy_text)
{
    if (referrer_text != NULL) JS_FreeCString(context, referrer_text);
    if (policy_text != NULL) JS_FreeCString(context, policy_text);
}

void js_rt_script_store_response_cookies(
DomBridge *bridge, const FetchResult *fetched, const char *fallback_url,
TilefinchRequestMode mode, TilefinchCredentialsMode credentials,
TilefinchRequestDestination destination)
{
    if (bridge == NULL || bridge->session == NULL || fetched == NULL
        || credentials == TILEFINCH_CREDENTIALS_OMIT) return;
    for (size_t i = 0; i < fetched->set_cookie_count; i++) {
        const char *cookie_url = fetch_set_cookie_url(
            fetched, i, fallback_url);
        TilefinchRequestContext response = {
            .target_url = cookie_url,
            .initiator_url = bridge->document_url,
            .top_level_url = bridge->top_level_url,
            .method = "GET",
            .mode = mode,
            .credentials = credentials,
            .destination = destination,
            .initiator_opaque = bridge->opaque_origin
        };
        (void) browser_session_cookie_set_http_context(
            bridge->session, &response, fetched->set_cookies[i]);
    }
}

#define SCRIPT_CORS_HEADER_NAME_COUNT 32
#define SCRIPT_CORS_HEADER_NAME_LENGTH 64

typedef struct {
    bool required;
    bool method_requires_permission;
    char header_names[SCRIPT_CORS_HEADER_NAME_COUNT]
                     [SCRIPT_CORS_HEADER_NAME_LENGTH];
    size_t header_count;
    char serialized_header_names[1024];
} ScriptCorsPreflight;

static bool script_cors_method_safelisted(const char *method)
{
    return method != NULL
        && (strcasecmp(method, "GET") == 0
            || strcasecmp(method, "HEAD") == 0
            || strcasecmp(method, "POST") == 0);
}

static bool script_cors_unsafe_request_header_byte(unsigned char value)
{
    return (value < 0x20 && value != '\t') || value == 0x7f
        || strchr("\"():<>?@[\\]{}", value) != NULL;
}

static bool script_cors_language_value_safelisted(const char *value,
                                                  size_t length)
{
    if (length > 128) return false;
    for (size_t i = 0; i < length; i++) {
        unsigned char byte = (unsigned char) value[i];
        if (!isalnum(byte) && strchr(" *,-.;=", byte) == NULL) return false;
    }
    return true;
}

static bool script_cors_content_type_safelisted(const char *value)
{
    if (value == NULL || value[0] == '\0') return true;
    size_t length = strlen(value);
    if (length > 128) return false;
    for (size_t i = 0; i < length; i++) {
        if (script_cors_unsafe_request_header_byte(
                (unsigned char) value[i])) return false;
    }
    const char *start = value;
    const char *end = strchr(value, ';');
    if (end == NULL) end = value + length;
    while (start < end && isspace((unsigned char) *start)) start++;
    while (end > start && isspace((unsigned char) end[-1])) end--;
    static const char *const allowed[] = {
        "application/x-www-form-urlencoded", "multipart/form-data",
        "text/plain"
    };
    size_t essence_length = (size_t) (end - start);
    for (size_t i = 0; i < sizeof(allowed) / sizeof(allowed[0]); i++) {
        if (strlen(allowed[i]) == essence_length
            && strncasecmp(start, allowed[i], essence_length) == 0) {
            return true;
        }
    }
    return false;
}

static bool script_cors_range_value_safelisted(const char *value,
                                                size_t length)
{
    /* Fetch CORS-safelisted Range header: exact lowercase "bytes=",
       non-empty start digits, '-', optional end digits with start <= end. */
    if (length > 128 || length < 8
        || strncmp(value, "bytes=", 6) != 0) return false;
    const char *at = value + 6;
    const char *end = value + length;
    const char *start_begin = at;
    while (at < end && isdigit((unsigned char) *at)) at++;
    const char *start_end = at;
    if (start_end == start_begin || at == end || *at++ != '-') return false;
    const char *finish_begin = at;
    while (at < end && isdigit((unsigned char) *at)) at++;
    const char *finish_end = at;
    if (at != end) return false;
    if (finish_end != finish_begin) {
        while (start_begin + 1 < start_end && *start_begin == '0') start_begin++;
        while (finish_begin + 1 < finish_end && *finish_begin == '0') finish_begin++;
        size_t start_len = (size_t) (start_end - start_begin);
        size_t finish_len = (size_t) (finish_end - finish_begin);
        if (start_len > finish_len
            || (start_len == finish_len
                && memcmp(start_begin, finish_begin, start_len) > 0)) {
            return false;
        }
    }
    return true;
}

static bool script_cors_add_header_name(
    ScriptCorsPreflight *preflight, const char *name, size_t length)
{
    if (preflight == NULL || name == NULL || length == 0
        || length >= SCRIPT_CORS_HEADER_NAME_LENGTH) return false;
    char normalized[SCRIPT_CORS_HEADER_NAME_LENGTH];
    for (size_t i = 0; i < length; i++) {
        normalized[i] = (char) tolower((unsigned char) name[i]);
    }
    normalized[length] = '\0';
    for (size_t i = 0; i < preflight->header_count; i++) {
        if (strcmp(preflight->header_names[i], normalized) == 0) return true;
    }
    if (preflight->header_count >= SCRIPT_CORS_HEADER_NAME_COUNT) return false;
    memcpy(preflight->header_names[preflight->header_count++], normalized,
           length + 1);
    return true;
}

static int script_cors_header_name_compare(const void *left,
                                           const void *right)
{
    return strcmp((const char *) left, (const char *) right);
}

static bool script_cors_analyze_request(
    const char *method, const char *content_type, const char *extra_headers,
    ScriptCorsPreflight *preflight)
{
    if (method == NULL || preflight == NULL) return false;
    memset(preflight, 0, sizeof(*preflight));
    if (!script_cors_method_safelisted(method)) {
        preflight->required = true;
        preflight->method_requires_permission = true;
    }
    if (!script_cors_content_type_safelisted(content_type)) {
        preflight->required = true;
        if (!script_cors_add_header_name(
                preflight, "content-type", strlen("content-type"))) {
            return false;
        }
    }
    for (const char *at = extra_headers; at != NULL && *at != '\0';) {
        const char *end = strchr(at, '\n');
        if (end == NULL) end = at + strlen(at);
        const char *colon = memchr(at, ':', (size_t) (end - at));
        if (colon == NULL || colon == at) return false;
        const char *value = colon + 1;
        const char *limit = end;
        while (value < limit && (*value == ' ' || *value == '\t')) value++;
        while (limit > value
               && (limit[-1] == ' ' || limit[-1] == '\t')) limit--;
        size_t name_length = (size_t) (colon - at);
        size_t value_length = (size_t) (limit - value);
        bool safelisted = false;
        if (name_length == strlen("accept-language")
            && strncasecmp(at, "accept-language", name_length) == 0) {
            safelisted = script_cors_language_value_safelisted(
                value, value_length);
        } else if (name_length == strlen("content-language")
                   && strncasecmp(
                          at, "content-language", name_length) == 0) {
            safelisted = script_cors_language_value_safelisted(
                value, value_length);
        } else if (name_length == strlen("range")
                   && strncasecmp(at, "range", name_length) == 0) {
            safelisted = script_cors_range_value_safelisted(
                value, value_length);
        }
        if (!safelisted) {
            preflight->required = true;
            if (!script_cors_add_header_name(
                    preflight, at, name_length)) return false;
        }
        at = *end == '\0' ? end : end + 1;
    }
    qsort(preflight->header_names, preflight->header_count,
          sizeof(preflight->header_names[0]),
          script_cors_header_name_compare);
    size_t used = 0;
    for (size_t i = 0; i < preflight->header_count; i++) {
        size_t length = strlen(preflight->header_names[i]);
        size_t separator = i == 0 ? 0 : 2;
        if (separator + length
            >= sizeof(preflight->serialized_header_names) - used) {
            return false;
        }
        if (separator != 0) {
            preflight->serialized_header_names[used++] = ',';
            preflight->serialized_header_names[used++] = ' ';
        }
        memcpy(preflight->serialized_header_names + used,
               preflight->header_names[i], length);
        used += length;
    }
    preflight->serialized_header_names[used] = '\0';
    return true;
}

static bool script_response_header_token_contains(
    const FetchResult *fetched, const char *header, const char *wanted,
    bool case_insensitive, bool *wildcard)
{
    if (wildcard != NULL) *wildcard = false;
    if (fetched == NULL || header == NULL || wanted == NULL) return false;
    size_t header_length = strlen(header), wanted_length = strlen(wanted);
    size_t offset = 0;
    while (offset < fetched->response_headers_length) {
        const char *line = fetched->response_headers + offset;
        const char *newline = memchr(
            line, '\n', fetched->response_headers_length - offset);
        size_t length = newline == NULL
            ? fetched->response_headers_length - offset
            : (size_t) (newline - line);
        const char *colon = memchr(line, ':', length);
        if (colon != NULL && (size_t) (colon - line) == header_length
            && strncasecmp(line, header, header_length) == 0) {
            const char *at = colon + 1;
            const char *end = line + length;
            while (at < end) {
                while (at < end
                       && (*at == ' ' || *at == '\t' || *at == ',')) at++;
                const char *start = at;
                while (at < end && *at != ',') at++;
                const char *limit = at;
                while (limit > start
                       && (limit[-1] == ' ' || limit[-1] == '\t'
                           || limit[-1] == '\r')) limit--;
                size_t token_length = (size_t) (limit - start);
                if (token_length == 1 && start[0] == '*'
                    && wildcard != NULL) *wildcard = true;
                if (token_length == wanted_length
                    && (case_insensitive
                          ? strncasecmp(start, wanted, wanted_length) == 0
                          : strncmp(start, wanted, wanted_length) == 0)) {
                    return true;
                }
            }
        }
        offset += length + (newline == NULL ? 0 : 1);
    }
    return false;
}

/* Resource Timing exposes only start/end for cross-origin responses unless
   the response explicitly opts the initiator origin in.  CORS admission is
   deliberately not a substitute for Timing-Allow-Origin: the latter guards
   connection phase and transfer-size information. */
bool js_rt_script_resource_timing_allowed(
    const DomBridge *bridge, const FetchResult *fetched,
    const char *response_url)
{
    if (bridge == NULL || fetched == NULL || response_url == NULL
        || bridge->document_url == NULL) return false;
    /* Fetch's TAO check covers every redirect response.  FetchResult retains
       only the final header block, so a cross-origin redirect chain cannot be
       proven to have opted in at every hop and must fail closed. */
    if (fetched->redirect_origin_tainted) return false;
    if (!bridge->opaque_origin && !fetched->redirect_origin_tainted
        && tilefinch_url_same_origin(bridge->document_url, response_url)) {
        return true;
    }
    char initiator_origin[TILEFINCH_ORIGIN_SERIALIZED_LIMIT];
    if (bridge->opaque_origin) {
        memcpy(initiator_origin, "null", sizeof("null"));
    } else if (!tilefinch_url_origin(
                   bridge->document_url, initiator_origin,
                   sizeof(initiator_origin))) {
        return false;
    }
    bool wildcard = false;
    return script_response_header_token_contains(
               fetched, "timing-allow-origin", initiator_origin, false,
               &wildcard)
        || wildcard;
}

uint8_t js_rt_script_resource_timing_protocol(long version)
{
    const char *name = fetch_http_version_name(version);
    if (strcmp(name, "http/1.0") == 0) return 1;
    if (strcmp(name, "http/1.1") == 0) return 2;
    if (strcmp(name, "h2") == 0) return 3;
    return 0;
}

static bool resource_timing_mime_token_byte(unsigned char value)
{
    return (value >= '0' && value <= '9')
        || (value >= 'A' && value <= 'Z')
        || (value >= 'a' && value <= 'z')
        || value == '!' || value == '#' || value == '$' || value == '%'
        || value == '&' || value == '\'' || value == '*' || value == '+'
        || value == '-' || value == '.' || value == '^' || value == '_'
        || value == '`' || value == '|' || value == '~';
}

/* Resource Timing exposes a minimized MIME type rather than the complete
   Content-Type field. Keep this parser bounded by FetchResult::content_type. */
bool js_rt_resource_timing_minimize_content_type(
    const char *source, char *output, size_t capacity)
{
    if (output == NULL || capacity == 0) return false;
    output[0] = '\0';
    if (source == NULL) return true;
    const char *start = source;
    while (*start == ' ' || *start == '\t' || *start == '\r'
           || *start == '\n') start++;
    const char *end = strchr(start, ';');
    if (end == NULL) end = start + strlen(start);
    while (end > start && (end[-1] == ' ' || end[-1] == '\t'
                           || end[-1] == '\r' || end[-1] == '\n')) end--;
    const char *slash = memchr(start, '/', (size_t) (end - start));
    if (slash == NULL || slash == start || slash + 1 == end) return true;
    for (const char *at = start; at < end; at++) {
        if (at == slash) continue;
        if (!resource_timing_mime_token_byte((unsigned char) *at)) return true;
    }
    size_t length = (size_t) (end - start);
    if (length >= capacity) return true;
    for (size_t i = 0; i < length; i++) {
        unsigned char value = (unsigned char) start[i];
        output[i] = value >= 'A' && value <= 'Z'
            ? (char) (value + ('a' - 'A')) : (char) value;
    }
    output[length] = '\0';
    if (script_module_mime_type_allowed(output)) {
        if (sizeof("text/javascript") > capacity) {
            output[0] = '\0';
            return true;
        }
        memcpy(output, "text/javascript", sizeof("text/javascript"));
    } else {
        const char *subtype = output + (slash - start) + 1;
        size_t subtype_length = strlen(subtype);
        if (strcmp(output, "application/json") == 0
            || strcmp(output, "text/json") == 0
            || (subtype_length > 5
                && strcmp(subtype + subtype_length - 5, "+json") == 0)) {
            if (sizeof("application/json") > capacity) {
                output[0] = '\0';
                return true;
            }
            memcpy(output, "application/json", sizeof("application/json"));
        } else if (strcmp(output, "image/svg+xml") != 0
                   && (strcmp(output, "text/xml") == 0
                       || strcmp(output, "application/xml") == 0
                       || (subtype_length > 4
                           && strcmp(subtype + subtype_length - 4,
                                     "+xml") == 0))) {
            if (sizeof("application/xml") > capacity) {
                output[0] = '\0';
                return true;
            }
            memcpy(output, "application/xml", sizeof("application/xml"));
        }
    }
    return true;
}

bool js_rt_resource_timing_body_info_visible(
    const DomBridge *bridge, TilefinchRequestMode mode,
    const char *response_url, bool redirect_origin_tainted)
{
    if (bridge == NULL || response_url == NULL
        || bridge->opaque_origin || bridge->document_url == NULL) return false;
    if (tilefinch_url_same_origin(bridge->document_url, response_url)) {
        return mode != TILEFINCH_REQUEST_MODE_NO_CORS
            || !redirect_origin_tainted;
    }
    return mode == TILEFINCH_REQUEST_MODE_CORS;
}

static bool dynamic_resource_timing_body_info_visible(
    const DomBridge *bridge, const ScriptDynamicTask *task,
    const char *response_url, bool redirect_origin_tainted)
{
    return task != NULL && js_rt_resource_timing_body_info_visible(
        bridge, task->mode, response_url, redirect_origin_tainted);
}

static void dynamic_resource_timing_set_content_type(
    DomBridge *bridge, ScriptDynamicTask *task, const char *content_type)
{
    if (bridge == NULL || task == NULL) return;
    budget_free(bridge->budget, task->resource_timing_content_type);
    task->resource_timing_content_type = NULL;
    task->resource_timing.content_type = NULL;
    char minimized[128];
    if (!js_rt_resource_timing_minimize_content_type(
            content_type, minimized, sizeof(minimized))
        || minimized[0] == '\0') return;
    task->resource_timing_content_type =
        js_rt_dynamic_copy_text(bridge->budget, minimized);
    task->resource_timing.content_type =
        task->resource_timing_content_type;
}

/* A preflight's response is small; this bounds what its body may hold. */
#define SCRIPT_CORS_PREFLIGHT_BYTES (64u * 1024u)
/* Fetch's default and a cap on Access-Control-Max-Age (Chromium caps at two
   hours; ten minutes keeps a stale grant short on a device that sleeps). */
#define SCRIPT_CORS_PREFLIGHT_DEFAULT_MAX_AGE_S 5u
#define SCRIPT_CORS_PREFLIGHT_MAXIMUM_MAX_AGE_S 600u
/* How long a decided result waits for the request that asked for it. Its
   owner retries from a 10 ms timer, so this only bounds an abandoned one. */
#define SCRIPT_CORS_PREFLIGHT_CLAIM_US UINT64_C(5000000)
/* A blocking request waits at most this long, cooperatively, for room in
   the realm scheduler's byte pool, and then fails. */
#define SCRIPT_FETCH_BLOCKING_CAPACITY_WAIT_US UINT64_C(2000000)

static long script_fetch_timeout_ms(const DomBridge *bridge)
{
    return bridge->fetch_timeout_ms < 5000 ? 5000
                                           : (long) bridge->fetch_timeout_ms;
}

/* A request a page script waits for (sync XHR and its preflight). It runs
   on the realm scheduler, which on the PSP is the transport worker, while
   this thread pumps and cooperates: the UI keeps presenting and the
   frontend can cancel it, which it cannot do inside a curl transfer on
   this thread. It takes the slot and the worker descriptor reserved for
   blocking requests (fetch_scheduler_request_blocking), so the page's own
   requests holding every slot or descriptor cannot keep it waiting: no
   owner takes a result, and no other scheduler is pumped, while this
   thread waits. Only the byte pool is not reserved: when it is full this
   waits up to SCRIPT_FETCH_BLOCKING_CAPACITY_WAIT_US for in-flight
   responses to return their unused bound, and then fails. It also fails
   without a scheduler, while the page domain is held by the native player
   (which stops the page's network work), and with a NULL budget (no
   script result to account it to). It never runs a transfer on this
   thread: on the PSP that is DNS, TCP and TLS on the browser thread
   (NW-04). */
static bool script_fetch_blocking(DomBridge *bridge, Budget *budget,
                                  const char *url,
                                  const FetchRequest *request,
                                  size_t maximum_bytes, long timeout_ms,
                                  FetchResult *fetched)
{
    if (bridge->fetch_scheduler == NULL) {
        bridge->fetch_scheduler = script_runtime_fetch_scheduler(bridge->host);
    }
    FetchScheduler *scheduler = bridge->fetch_scheduler;
    const char *refusal = budget == NULL || scheduler == NULL
        ? "network scheduler unavailable"
        : fetch_scheduler_held(scheduler) ? "page network held" : NULL;
    if (refusal == NULL) {
        switch (fetch_scheduler_wait_for_blocking_capacity(
                    scheduler, maximum_bytes,
                    SCRIPT_FETCH_BLOCKING_CAPACITY_WAIT_US)) {
        case FETCH_BLOCKING_WAIT_READY:
            return fetch_scheduler_request_blocking(
                scheduler, url, request, maximum_bytes, timeout_ms, fetched);
        case FETCH_BLOCKING_WAIT_HELD:
            refusal = "page network held";
            break;
        case FETCH_BLOCKING_WAIT_CANCELLED:
            refusal = "request cancelled by platform";
            break;
        case FETCH_BLOCKING_WAIT_TIMED_OUT:
            refusal = "page response memory stayed full";
            break;
        case FETCH_BLOCKING_WAIT_FULL:
        default:
            refusal = "page request capacity full";
            break;
        }
    }
    snprintf(fetched->error, sizeof(fetched->error), "%s", refusal);
    return false;
}

/* The OPTIONS request for a preflight, authorized like any page request.
   headers and prepared back the returned request's strings. */
static bool script_cors_preflight_prepare(
    DomBridge *bridge, const char *url, const char *method,
    const ScriptCorsPreflight *preflight, char *headers, size_t headers_size,
    FetchPreparedPageRequest *prepared, FetchRequest *request)
{
    ScriptRequestPolicy policy;
    if (!script_request_policy_prepare(
            bridge, url, "OPTIONS", TILEFINCH_REQUEST_MODE_CORS,
            TILEFINCH_CREDENTIALS_SAME_ORIGIN, TILEFINCH_DESTINATION_FETCH, true,
            &policy)) return false;
    int written = snprintf(
        headers, headers_size, "Access-Control-Request-Method: %s%s%s",
        method, preflight->header_count == 0 ? "" : "\nAccess-Control-Request-Headers: ",
        preflight->header_count == 0
          ? "" : preflight->serialized_header_names);
    if (written <= 0 || (size_t) written >= headers_size) return false;
    FetchRequest options = {
        .method = "OPTIONS", .extra_headers = headers,
        .cors_preflight = true, .allow_http_errors = true,
        .send_low_client_hints = true, .accept = "*/*",
        .page_redirect_mode = FETCH_PAGE_REDIRECT_ERROR,
        .redirect_same_origin_only = true
    };
    const FetchRequest *authorized = script_request_policy_apply(
        &policy, bridge->session, &options, prepared);
    if (authorized == NULL || authorized->origin == NULL
        || authorized->origin[0] == '\0') return false;
    *request = *authorized;
    FetchRequestValidationError validation = FETCH_REQUEST_VALIDATION_OK;
    return fetch_request_validate(request, &validation);
}

/* Whether a completed preflight grants the request. header_names is the
   preflight's sorted ", "-separated list (no name holds a comma or space). */
static bool script_cors_preflight_allows(
    const FetchResult *fetched, bool ok, const char *url, const char *method,
    const char *origin, TilefinchCredentialsMode credentials,
    const char *header_names)
{
    bool credentials_included = credentials == TILEFINCH_CREDENTIALS_INCLUDE;
    bool allowed = ok && fetched->status_code >= 200
        && fetched->status_code < 300
        && !fetched->redirected && fetched->chain.redirects == 0
        && fetched->effective_url[0] != '\0'
        && tilefinch_url_same_origin(url, fetched->effective_url)
        && fetch_cors_response_allows(fetched, origin, credentials_included);
    bool wildcard = false;
    if (allowed && !script_cors_method_safelisted(method)) {
        allowed = script_response_header_token_contains(
            fetched, "access-control-allow-methods", method, false,
            &wildcard)
            || (wildcard && !credentials_included);
    }
    char name[SCRIPT_CORS_HEADER_NAME_LENGTH];
    for (const char *at = header_names; allowed && *at != '\0';) {
        const char *end = strchr(at, ',');
        if (end == NULL) end = at + strlen(at);
        size_t length = (size_t) (end - at);
        if (length == 0 || length >= sizeof(name)) return false;
        memcpy(name, at, length);
        name[length] = '\0';
        wildcard = false;
        bool listed = script_response_header_token_contains(
            fetched, "access-control-allow-headers", name, true, &wildcard);
        allowed = listed || (wildcard && !credentials_included
                             && strcasecmp(name, "authorization") != 0);
        at = *end == '\0' ? end : end + 1;
        while (*at == ' ') at++;
    }
    return allowed;
}

/* Access-Control-Max-Age in microseconds: 5 s when absent or invalid,
   capped at SCRIPT_CORS_PREFLIGHT_MAXIMUM_MAX_AGE_S. */
static uint64_t script_cors_preflight_lifetime_us(const FetchResult *fetched)
{
    char value[32];
    if (!fetch_response_header_value(fetched, "access-control-max-age",
                                     value, sizeof(value))) {
        return (uint64_t) SCRIPT_CORS_PREFLIGHT_DEFAULT_MAX_AGE_S * 1000000u;
    }
    const char *at = value;
    while (*at == ' ' || *at == '\t') at++;
    uint32_t seconds = 0;
    bool digits = false;
    for (; *at >= '0' && *at <= '9'; at++) {
        digits = true;
        if (seconds < SCRIPT_CORS_PREFLIGHT_MAXIMUM_MAX_AGE_S) {
            seconds = seconds * 10u + (uint32_t) (*at - '0');
        }
    }
    while (*at == ' ' || *at == '\t' || *at == '\r') at++;
    if (!digits || *at != '\0') {
        seconds = SCRIPT_CORS_PREFLIGHT_DEFAULT_MAX_AGE_S;
    }
    if (seconds > SCRIPT_CORS_PREFLIGHT_MAXIMUM_MAX_AGE_S) {
        seconds = SCRIPT_CORS_PREFLIGHT_MAXIMUM_MAX_AGE_S;
    }
    return (uint64_t) seconds * 1000000u;
}

/* Key fields, in order. */
enum {
    SCRIPT_CORS_KEY_CREDENTIALS,
    SCRIPT_CORS_KEY_METHOD,
    SCRIPT_CORS_KEY_ORIGIN,
    SCRIPT_CORS_KEY_HEADERS,
    SCRIPT_CORS_KEY_URL,
    SCRIPT_CORS_KEY_FIELDS
};

static char *script_cors_preflight_key(
    DomBridge *bridge, const char *url, const char *method,
    const char *origin, TilefinchCredentialsMode credentials,
    const ScriptCorsPreflight *preflight, size_t *key_length)
{
    char mode[2] = {(char) ('0' + (int) credentials), '\0'};
    const char *fields[SCRIPT_CORS_KEY_FIELDS] = {
        mode, method, origin, preflight->serialized_header_names, url
    };
    size_t lengths[SCRIPT_CORS_KEY_FIELDS];
    size_t total = 0;
    for (size_t i = 0; i < SCRIPT_CORS_KEY_FIELDS; i++) {
        lengths[i] = strlen(fields[i]);
        if (lengths[i] >= SIZE_MAX - total) return NULL;
        total += lengths[i] + 1u;
    }
    char *key = budget_malloc(bridge->budget, total);
    if (key == NULL) return NULL;
    size_t used = 0;
    for (size_t i = 0; i < SCRIPT_CORS_KEY_FIELDS; i++) {
        memcpy(key + used, fields[i], lengths[i] + 1u);
        used += lengths[i] + 1u;
    }
    *key_length = total;
    return key;
}

static const char *script_cors_key_field(const ScriptCorsPreflightEntry *entry,
                                         size_t field)
{
    const char *at = entry->key;
    for (size_t i = 0; i < field; i++) at += strlen(at) + 1u;
    return at;
}

static void script_cors_preflight_clear(DomBridge *bridge,
                                        ScriptCorsPreflightEntry *entry)
{
    if (entry->state == SCRIPT_CORS_PREFLIGHT_PENDING
        && entry->request_id != 0) {
        fetch_scheduler_release_request(bridge->fetch_scheduler, &entry->request_id,
            "CORS preflight abandoned");
    }
    budget_free(bridge->budget, entry->key);
    memset(entry, 0, sizeof(*entry));
}

void js_rt_cors_preflights_destroy(DomBridge *bridge)
{
    if (bridge == NULL) return;
    for (size_t i = 0; i < SCRIPT_CORS_PREFLIGHT_SLOTS; i++) {
        if (bridge->cors_preflights[i].state != SCRIPT_CORS_PREFLIGHT_FREE)
            script_cors_preflight_clear(bridge, &bridge->cors_preflights[i]);
    }
}

/* Decides every completed preflight (releasing its scheduler entry, which
   holds one of the page domain's transfer slots until taken) and drops
   decided entries past their time. */
static void script_cors_preflights_settle(DomBridge *bridge, uint64_t now_us)
{
    for (size_t i = 0; i < SCRIPT_CORS_PREFLIGHT_SLOTS; i++) {
        ScriptCorsPreflightEntry *entry = &bridge->cors_preflights[i];
        if (entry->state == SCRIPT_CORS_PREFLIGHT_FREE) continue;
        if (entry->state != SCRIPT_CORS_PREFLIGHT_PENDING) {
            if (now_us >= entry->expires_us)
                script_cors_preflight_clear(bridge, entry);
            continue;
        }
        if (!fetch_scheduler_request_complete(bridge->fetch_scheduler,
                                              entry->request_id)) continue;
        FetchResult *fetched = fetch_result_create(bridge->document->budget);
        if (fetched == NULL) return;
        bool ok = false;
        if (!fetch_scheduler_take(bridge->fetch_scheduler, entry->request_id,
                                  &ok, fetched)) {
            fetch_result_free(fetched);
            continue;
        }
        entry->request_id = 0;
        const char *mode = script_cors_key_field(
            entry, SCRIPT_CORS_KEY_CREDENTIALS);
        bool allowed = script_cors_preflight_allows(
            fetched, ok, script_cors_key_field(entry, SCRIPT_CORS_KEY_URL),
            script_cors_key_field(entry, SCRIPT_CORS_KEY_METHOD),
            script_cors_key_field(entry, SCRIPT_CORS_KEY_ORIGIN),
            (TilefinchCredentialsMode) (mode[0] - '0'),
            script_cors_key_field(entry, SCRIPT_CORS_KEY_HEADERS));
        uint64_t lifetime = allowed
            ? script_cors_preflight_lifetime_us(fetched) : 0;
        fetch_result_free(fetched);
        entry->state = allowed ? SCRIPT_CORS_PREFLIGHT_ALLOWED
                               : SCRIPT_CORS_PREFLIGHT_REFUSED;
        entry->single_use = lifetime == 0;
        entry->expires_us = now_us
            + (lifetime != 0 ? lifetime : SCRIPT_CORS_PREFLIGHT_CLAIM_US);
        if (!allowed && bridge->result != NULL)
            bridge->result->network_failures++;
        bridge->cors_preflight_decisions++;
    }
}

void js_rt_cors_preflights_settle(DomBridge *bridge)
{
    if (bridge == NULL || bridge->document == NULL) return;
    for (size_t i = 0; i < SCRIPT_CORS_PREFLIGHT_SLOTS; i++) {
        if (bridge->cors_preflights[i].state != SCRIPT_CORS_PREFLIGHT_FREE) {
            script_cors_preflights_settle(
                bridge, tilefinch_platform_monotonic_time_us());
            return;
        }
    }
}

static ScriptCorsPreflightEntry *script_cors_preflight_find(
    DomBridge *bridge, const char *key, size_t key_length)
{
    for (size_t i = 0; i < SCRIPT_CORS_PREFLIGHT_SLOTS; i++) {
        ScriptCorsPreflightEntry *entry = &bridge->cors_preflights[i];
        if (entry->state != SCRIPT_CORS_PREFLIGHT_FREE
            && entry->key_length == key_length
            && memcmp(entry->key, key, key_length) == 0) return entry;
    }
    return NULL;
}

/* A free entry, else the least recently used decided one. An in-flight
   preflight is never evicted: its owner is waiting for it, and it ends by
   its own timeout. NULL when all are in flight. */
static ScriptCorsPreflightEntry *script_cors_preflight_claim_slot(
    DomBridge *bridge)
{
    ScriptCorsPreflightEntry *victim = NULL;
    for (size_t i = 0; i < SCRIPT_CORS_PREFLIGHT_SLOTS; i++) {
        ScriptCorsPreflightEntry *entry = &bridge->cors_preflights[i];
        if (entry->state == SCRIPT_CORS_PREFLIGHT_FREE) return entry;
        if (entry->state == SCRIPT_CORS_PREFLIGHT_PENDING) continue;
        if (victim == NULL || entry->last_use < victim->last_use)
            victim = entry;
    }
    if (victim != NULL) script_cors_preflight_clear(bridge, victim);
    return victim;
}

static uint32_t script_cors_preflight_use(DomBridge *bridge)
{
    if (++bridge->cors_preflight_uses == 0u) bridge->cors_preflight_uses = 1u;
    return bridge->cors_preflight_uses;
}

/* The synchronous preflight: a blocking request (see script_fetch_blocking),
   or a still-valid grant this realm already holds for the same request. */
static bool script_cors_preflight_blocking(
    DomBridge *bridge, const char *url, const char *method,
    TilefinchCredentialsMode credentials,
    const ScriptCorsPreflight *preflight)
{
    if (bridge == NULL || url == NULL || method == NULL
        || preflight == NULL || !preflight->required) return true;
    char headers[1400];
    FetchPreparedPageRequest prepared;
    FetchRequest request;
    if (!script_cors_preflight_prepare(bridge, url, method, preflight,
                                       headers, sizeof(headers), &prepared,
                                       &request)) return false;
    uint64_t now_us = tilefinch_platform_monotonic_time_us();
    script_cors_preflights_settle(bridge, now_us);
    size_t key_length = 0;
    char *key = script_cors_preflight_key(bridge, url, method, request.origin,
                                          credentials, preflight,
                                          &key_length);
    ScriptCorsPreflightEntry *cached = key == NULL ? NULL
        : script_cors_preflight_find(bridge, key, key_length);
    if (cached != NULL && cached->state == SCRIPT_CORS_PREFLIGHT_ALLOWED) {
        budget_free(bridge->budget, key);
        if (cached->single_use) script_cors_preflight_clear(bridge, cached);
        else cached->last_use = script_cors_preflight_use(bridge);
        return true;
    }
    FetchResult *fetched = fetch_result_create(bridge->document->budget);
    if (fetched == NULL) {
        budget_free(bridge->budget, key);
        return false;
    }
    if (bridge->result != NULL) bridge->result->network_requests++;
    bool ok = script_fetch_blocking(
        bridge, bridge->document->budget, url, &request,
        SCRIPT_CORS_PREFLIGHT_BYTES, script_fetch_timeout_ms(bridge),
        fetched);
    bool allowed = script_cors_preflight_allows(
        fetched, ok, url, method, request.origin, credentials,
        preflight->serialized_header_names);
    uint64_t lifetime = allowed ? script_cors_preflight_lifetime_us(fetched)
                                : 0;
    fetch_result_free(fetched);
    /* Another entry for this key is an async request's own; leave it. */
    ScriptCorsPreflightEntry *slot = key != NULL && lifetime != 0
            && cached == NULL
        ? script_cors_preflight_claim_slot(bridge) : NULL;
    if (slot != NULL) {
        *slot = (ScriptCorsPreflightEntry) {
            .key = key, .key_length = key_length,
            .expires_us = tilefinch_platform_monotonic_time_us() + lifetime,
            .last_use = script_cors_preflight_use(bridge),
            .state = SCRIPT_CORS_PREFLIGHT_ALLOWED
        };
    } else {
        budget_free(bridge->budget, key);
    }
    if (!allowed && bridge->result != NULL) {
        bridge->result->network_failures++;
    }
    return allowed;
}

typedef enum {
    SCRIPT_CORS_PREFLIGHT_GRANTED,
    /* Retry the same request soon (the reserved 0 deferral). */
    SCRIPT_CORS_PREFLIGHT_WAIT,
    /* Retry it once a preflight of this realm is decided (the -2
       deferral): its own is in flight, or every preflight slot is. */
    SCRIPT_CORS_PREFLIGHT_WAIT_DECISION,
    /* Retry it once this realm frees capacity (the -1 deferral). */
    SCRIPT_CORS_PREFLIGHT_WAIT_REALM,
    SCRIPT_CORS_PREFLIGHT_DENIED
} ScriptCorsPreflightOutcome;

/* The preflight for an asynchronous request, which never waits for the
   network. The first call enqueues the OPTIONS request on the realm
   scheduler and asks the JavaScript FIFO to park the request; the FIFO
   resubmits the same immutable request only after a preflight of this
   realm is decided (cors_preflight_decisions moved), and meanwhile starts
   the requests behind it. A resubmission finds the entry decided, or still
   pending if another preflight was decided first. A grant is reused until its max-age; one that allowed only
   this request (max-age 0) is consumed when the request is enqueued
   (*grant is set for that). A refusal is consumed by the retry that
   throws it. */
static ScriptCorsPreflightOutcome script_cors_preflight_async(
    DomBridge *bridge, const char *url, const char *method,
    TilefinchCredentialsMode credentials,
    const ScriptCorsPreflight *preflight, ScriptCorsPreflightEntry **grant)
{
    *grant = NULL;
    if (!preflight->required) return SCRIPT_CORS_PREFLIGHT_GRANTED;
    char headers[1400];
    FetchPreparedPageRequest prepared;
    FetchRequest request;
    if (!script_cors_preflight_prepare(bridge, url, method, preflight,
                                       headers, sizeof(headers), &prepared,
                                       &request)) {
        return SCRIPT_CORS_PREFLIGHT_DENIED;
    }
    if (bridge->fetch_scheduler == NULL) {
        bridge->fetch_scheduler = script_runtime_fetch_scheduler(bridge->host);
    }
    FetchScheduler *scheduler = bridge->fetch_scheduler;
    if (scheduler == NULL) return SCRIPT_CORS_PREFLIGHT_DENIED;
    uint64_t now_us = tilefinch_platform_monotonic_time_us();
    script_cors_preflights_settle(bridge, now_us);
    size_t key_length = 0;
    char *key = script_cors_preflight_key(bridge, url, method, request.origin,
                                          credentials, preflight,
                                          &key_length);
    if (key == NULL) return SCRIPT_CORS_PREFLIGHT_DENIED;
    ScriptCorsPreflightEntry *entry =
        script_cors_preflight_find(bridge, key, key_length);
    if (entry != NULL) {
        budget_free(bridge->budget, key);
        if (entry->state == SCRIPT_CORS_PREFLIGHT_PENDING)
            return SCRIPT_CORS_PREFLIGHT_WAIT_DECISION;
        if (entry->state == SCRIPT_CORS_PREFLIGHT_REFUSED) {
            script_cors_preflight_clear(bridge, entry);
            return SCRIPT_CORS_PREFLIGHT_DENIED;
        }
        entry->last_use = script_cors_preflight_use(bridge);
        *grant = entry;
        return SCRIPT_CORS_PREFLIGHT_GRANTED;
    }
    /* As for the request itself: a held page domain admits nothing until
       the native player releases it. */
    if (fetch_scheduler_held(scheduler)) {
        budget_free(bridge->budget, key);
        return SCRIPT_CORS_PREFLIGHT_WAIT_REALM;
    }
    entry = script_cors_preflight_claim_slot(bridge);
    if (entry == NULL) {
        budget_free(bridge->budget, key);
        return SCRIPT_CORS_PREFLIGHT_WAIT_DECISION;
    }
    uint64_t id = fetch_scheduler_enqueue(
        scheduler, url, &request, SCRIPT_CORS_PREFLIGHT_BYTES,
        script_fetch_timeout_ms(bridge));
    if (id == 0) {
        budget_free(bridge->budget, key);
        if (fetch_scheduler_enqueue_would_block(
                scheduler, SCRIPT_CORS_PREFLIGHT_BYTES)) {
            return SCRIPT_CORS_PREFLIGHT_WAIT;
        }
        if (bridge->result != NULL) bridge->result->network_failures++;
        return SCRIPT_CORS_PREFLIGHT_DENIED;
    }
    *entry = (ScriptCorsPreflightEntry) {
        .key = key, .key_length = key_length, .request_id = id,
        .last_use = script_cors_preflight_use(bridge),
        .state = SCRIPT_CORS_PREFLIGHT_PENDING
    };
    if (bridge->result != NULL) bridge->result->network_requests++;
    return SCRIPT_CORS_PREFLIGHT_WAIT_DECISION;
}

bool js_rt_script_response_origin_allowed(
const DomBridge *bridge, const FetchResult *fetched,
const char *request_url_or_origin,
TilefinchRequestDestination destination, TilefinchRequestMode mode,
TilefinchCredentialsMode credentials)
{
    if (destination != TILEFINCH_DESTINATION_FETCH
        && destination != TILEFINCH_DESTINATION_SCRIPT
        && destination != TILEFINCH_DESTINATION_WORKER) return true;
    if (bridge == NULL || bridge->document_url == NULL || fetched == NULL) {
        return false;
    }
    const char *response_url = fetched->effective_url[0] == '\0'
        ? request_url_or_origin : fetched->effective_url;
    char target_origin[TILEFINCH_ORIGIN_SERIALIZED_LIMIT];
    char response_origin[TILEFINCH_ORIGIN_SERIALIZED_LIMIT];
    if (response_url == NULL || request_url_or_origin == NULL
        || !tilefinch_url_origin(request_url_or_origin, target_origin,
                              sizeof(target_origin))
        || !tilefinch_url_origin(response_url, response_origin,
                              sizeof(response_origin))
        || strcmp(target_origin, response_origin) != 0) return false;
    if (!bridge->opaque_origin && !fetched->redirect_origin_tainted
        && tilefinch_url_same_origin(bridge->document_url, response_url)) {
        return true;
    }
    if (destination == TILEFINCH_DESTINATION_FETCH
        && mode == TILEFINCH_REQUEST_MODE_NO_CORS) {
        /* Fetch §4.9: route cross-origin no-cors CORP evaluation through the
           single security policy gate. */
        bool has_structured = fetched->security.version
            == FETCH_RESPONSE_SECURITY_METADATA_VERSION;
        bool structured_invalid = has_structured
            && (fetched->security.snapshot_truncated
                || (fetched->security.corp_state
                        != FETCH_SECURITY_FIELD_ABSENT
                    && fetched->security.corp_state
                           != FETCH_SECURITY_FIELD_VALID));
        TilefinchSecurityCorpCheck corp_check = {
            .initiator_url = bridge->document_url,
            .response_url = response_url,
            .initiator_opaque = bridge->opaque_origin,
            .credentials = credentials,
            .use_structured_corp = has_structured,
            .structured_corp_invalid = structured_invalid,
            .structured_corp = has_structured
                    && fetched->security.corp_state
                           == FETCH_SECURITY_FIELD_VALID
                ? fetched->security.corp : TILEFINCH_CORP_UNSPECIFIED,
            .response_headers = fetched->response_headers,
            .response_headers_length = fetched->response_headers_length,
            .response_headers_truncated =
                fetched->response_security_headers_truncated
        };
        if (!tilefinch_security_gate_corp_allows(&corp_check)) return false;
        /* Fetch exposes this completion only through an opaque filtered
           response.  The native delivery path below removes status, URL,
           headers, and body before author JavaScript can observe it. */
        return true;
    }
    if (mode != TILEFINCH_REQUEST_MODE_CORS) return false;
    char document_origin[TILEFINCH_ORIGIN_SERIALIZED_LIMIT];
    if (bridge->opaque_origin) {
        memcpy(document_origin, "null", sizeof("null"));
    } else if (!tilefinch_url_origin(bridge->document_url, document_origin,
                                    sizeof(document_origin))) {
        return false;
    }
    return fetch_cors_response_allows(
        fetched, document_origin,
        credentials == TILEFINCH_CREDENTIALS_INCLUDE);
}

static bool script_cors_response_header_safelisted(const char *name,
                                                    size_t length)
{
    static const char *const safelisted[] = {
        "cache-control", "content-language", "content-length",
        "content-type", "expires", "last-modified", "pragma"
    };
    for (size_t i = 0;
         i < sizeof(safelisted) / sizeof(safelisted[0]); i++) {
        if (strlen(safelisted[i]) == length
            && strncasecmp(name, safelisted[i], length) == 0) return true;
    }
    return false;
}

size_t js_rt_script_visible_response_headers(
const DomBridge *bridge, const FetchResult *fetched,
TilefinchCredentialsMode credentials, char *output, size_t capacity)
{
    if (output == NULL || capacity == 0 || fetched == NULL) return 0;
    output[0] = '\0';
    const char *response_url = fetched->effective_url;
    bool same_origin = bridge != NULL && !bridge->opaque_origin
        && !fetched->redirect_origin_tainted
        && bridge->document_url != NULL
        && response_url[0] != '\0'
        && tilefinch_url_same_origin(bridge->document_url, response_url);
    if (same_origin) {
        size_t length = fetched->response_headers_length;
        if (length >= capacity) length = capacity - 1;
        memcpy(output, fetched->response_headers, length);
        output[length] = '\0';
        return length;
    }
    size_t used = 0, offset = 0;
    while (offset < fetched->response_headers_length) {
        const char *line = fetched->response_headers + offset;
        const char *newline = memchr(
            line, '\n', fetched->response_headers_length - offset);
        size_t length = newline == NULL
            ? fetched->response_headers_length - offset
            : (size_t) (newline - line);
        const char *colon = memchr(line, ':', length);
        bool exposed = false;
        if (colon != NULL) {
            size_t name_length = (size_t) (colon - line);
            exposed = script_cors_response_header_safelisted(
                line, name_length);
            if (!exposed && name_length < 128) {
                char name[128];
                memcpy(name, line, name_length);
                name[name_length] = '\0';
                bool wildcard = false;
                exposed = script_response_header_token_contains(
                    fetched, "access-control-expose-headers", name, true,
                    &wildcard);
                if (!exposed && wildcard
                    && credentials != TILEFINCH_CREDENTIALS_INCLUDE) {
                    exposed = true;
                }
            }
        }
        if (exposed) {
            size_t copied = length + (newline == NULL ? 0 : 1);
            if (copied >= capacity - used) break;
            memcpy(output + used, line, length);
            used += length;
            if (newline != NULL) output[used++] = '\n';
        }
        offset += length + (newline == NULL ? 0 : 1);
    }
    output[used] = '\0';
    return used;
}

static bool script_parse_request_policy(
    JSContext *context, int argc, JSValueConst *argv, int mode_index,
    int credentials_index, TilefinchRequestMode *mode,
    TilefinchCredentialsMode *credentials)
{
    if (mode == NULL || credentials == NULL) return false;
    *mode = TILEFINCH_REQUEST_MODE_CORS;
    *credentials = TILEFINCH_CREDENTIALS_SAME_ORIGIN;
    const char *mode_name = NULL;
    const char *credentials_name = NULL;
    if (argc > mode_index && !JS_IsUndefined(argv[mode_index])) {
        mode_name = JS_ToCString(context, argv[mode_index]);
        if (mode_name == NULL) return false;
        if (strcmp(mode_name, "same-origin") == 0) {
            *mode = TILEFINCH_REQUEST_MODE_SAME_ORIGIN;
        } else if (strcmp(mode_name, "cors") == 0) {
            *mode = TILEFINCH_REQUEST_MODE_CORS;
        } else if (strcmp(mode_name, "no-cors") == 0) {
            *mode = TILEFINCH_REQUEST_MODE_NO_CORS;
        } else {
            JS_FreeCString(context, mode_name);
            return false;
        }
        JS_FreeCString(context, mode_name);
    }
    if (argc > credentials_index
        && !JS_IsUndefined(argv[credentials_index])) {
        credentials_name = JS_ToCString(context, argv[credentials_index]);
        if (credentials_name == NULL) return false;
        if (strcmp(credentials_name, "omit") == 0) {
            *credentials = TILEFINCH_CREDENTIALS_OMIT;
        } else if (strcmp(credentials_name, "same-origin") == 0) {
            *credentials = TILEFINCH_CREDENTIALS_SAME_ORIGIN;
        } else if (strcmp(credentials_name, "include") == 0) {
            *credentials = TILEFINCH_CREDENTIALS_INCLUDE;
        } else {
            JS_FreeCString(context, credentials_name);
            return false;
        }
        JS_FreeCString(context, credentials_name);
    }
    return true;
}

static JSValue script_throw_request_validation(
    JSContext *context, FetchRequestValidationError error)
{
    const char *message = "Invalid request";
    if (error == FETCH_REQUEST_VALIDATION_METHOD) {
        message = "Invalid HTTP method";
    } else if (error == FETCH_REQUEST_VALIDATION_HEADER_VALUE
               || error == FETCH_REQUEST_VALIDATION_EXTRA_HEADERS) {
        message = "Invalid HTTP header name or value";
    } else if (error == FETCH_REQUEST_VALIDATION_BODY) {
        message = "Invalid request body";
    } else if (error == FETCH_REQUEST_VALIDATION_CREDENTIALS
               || error == FETCH_REQUEST_VALIDATION_CONTEXT) {
        message = "Invalid request security context";
    }
    return JS_ThrowTypeError(context, "%s", message);
}

/* Releases the strings the fetch bindings borrow from their arguments. A
   body is borrowed only when it arrived as a string (body_is_cstring); a
   buffer body belongs to its ArrayBuffer. */
static void script_fetch_strings_free(
    JSContext *context, const char *method, const char *reference,
    const char *body, bool body_is_cstring, const char *content_type,
    const char *extra_headers)
{
    JS_FreeCString(context, method);
    JS_FreeCString(context, reference);
    if (body_is_cstring) JS_FreeCString(context, body);
    JS_FreeCString(context, content_type);
    JS_FreeCString(context, extra_headers);
}

/* A non-string body is borrowed from the caller's ArrayBuffer, not copied.
   The header, mode, timeout and referrer coercions that follow its first
   read can run author code that detaches or resizes that buffer, so re-read
   it after the last of them and refuse a body that moved or changed length
   rather than send freed memory. */
static bool script_fetch_body_still_borrowed(
    JSContext *context, int argc, JSValueConst *argv, const char *body,
    bool body_is_cstring, size_t body_length)
{
    if (body_is_cstring || body == NULL || argc <= 2) return true;
    size_t length = 0;
    const uint8_t *current = JS_GetArrayBuffer(context, &length, argv[2]);
    if (current == NULL) JS_FreeValue(context, JS_GetException(context));
    return current == (const uint8_t *) body && length == body_length;
}

/* The absolute address a script's request names, which may be longer than a
   document's: budget text, or NULL when no request can go there. */
static char *script_request_url(JSContext *context, DomBridge *bridge,
                                JSValueConst value)
{
    size_t length = 0;
    const char *reference = JS_ToCStringLen(context, &length, value);
    if (reference == NULL) return NULL;
    char *url = NULL;
    if (strlen(reference) == length) {
        url = budget_malloc(bridge->budget, TILEFINCH_URL_SERIALIZED_LIMIT);
        if (url != NULL
            && !tilefinch_url_resolve(bridge->document_url, reference, url,
                                      TILEFINCH_URL_SERIALIZED_LIMIT)) {
            budget_free(bridge->budget, url);
            /* Refused, or longer than that once it is written out. */
            url = budget_malloc(bridge->budget, TILEFINCH_URL_LONG_LIMIT);
            if (url != NULL
                && !tilefinch_url_resolve_long(
                       bridge->document_url, reference, url,
                       TILEFINCH_URL_LONG_LIMIT)) {
                budget_free(bridge->budget, url);
                url = NULL;
            }
        }
    }
    JS_FreeCString(context, reference);
    return url;
}

static JSValue js_fetch_sync_with(JSContext *context, DomBridge *bridge,
                                  int argc, JSValueConst *argv,
                                  const char *url);

static JSValue js_fetch_sync(JSContext *context, JSValueConst this_value,
                             int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || bridge->document == NULL || argc < 2) {
        return JS_ThrowTypeError(context, "fetch requires method and URL");
    }
    char *url = script_request_url(context, bridge, argv[1]);
    if (url == NULL && JS_HasException(context)) return JS_EXCEPTION;
    JSValue value = js_fetch_sync_with(context, bridge, argc, argv, url);
    budget_free(bridge->budget, url);
    return value;
}

static JSValue js_fetch_sync_with(JSContext *context, DomBridge *bridge,
                                  int argc, JSValueConst *argv,
                                  const char *url)
{
    size_t method_length = 0, reference_length = 0;
    const char *method = JS_ToCStringLen(
        context, &method_length, argv[0]);
    const char *reference = method != NULL
        ? JS_ToCStringLen(context, &reference_length, argv[1]) : NULL;
    const char *body = NULL;
    size_t body_length = 0;
    bool body_is_cstring = false;
    bool body_provided = argc > 2 && !JS_IsUndefined(argv[2]);
    bool body_ok = true;
    if (reference != NULL && body_provided) {
        if (JS_IsString(argv[2])) {
            body = JS_ToCStringLen(context, &body_length, argv[2]);
            body_is_cstring = true;
            body_ok = body != NULL;
        } else {
            body = (const char *) JS_GetArrayBuffer(context, &body_length,
                                                    argv[2]);
            body_ok = body != NULL || (body_length == 0 && !JS_HasException(context));
            if (body == NULL && body_ok) body = "";
        }
    }
    size_t content_type_length = 0, extra_headers_length = 0;
    const char *content_type = reference != NULL && body_ok
            && argc > 3 && !JS_IsUndefined(argv[3])
        ? JS_ToCStringLen(context, &content_type_length, argv[3]) : NULL;
    bool content_type_ok = argc <= 3 || JS_IsUndefined(argv[3])
        || content_type != NULL;
    const char *extra_headers = reference != NULL && body_ok && content_type_ok
            && argc > 4 && !JS_IsUndefined(argv[4])
        ? JS_ToCStringLen(context, &extra_headers_length, argv[4]) : NULL;
    if (method == NULL || reference == NULL || !body_ok || !content_type_ok
        || (argc > 4 && !JS_IsUndefined(argv[4]) && extra_headers == NULL)) {
        script_fetch_strings_free(
            context, method, reference, body, body_is_cstring,
            content_type, extra_headers);
        return JS_HasException(context)
            ? JS_EXCEPTION
            : JS_ThrowTypeError(context, "Invalid fetch arguments");
    }
    TilefinchRequestMode request_mode;
    TilefinchCredentialsMode credentials;
    bool valid_policy = script_parse_request_policy(
        context, argc, argv, 5, 6, &request_mode, &credentials);
    if (!valid_policy && JS_HasException(context)) {
        script_fetch_strings_free(
            context, method, reference, body, body_is_cstring,
            content_type, extra_headers);
        return JS_EXCEPTION;
    }
    int32_t special_destination = 0;
    bool destination_valid = argc <= 7
        || JS_IsUndefined(argv[7])
        || JS_ToInt32(context, &special_destination, argv[7]) == 0;
    if (!destination_valid) {
        script_fetch_strings_free(
            context, method, reference, body, body_is_cstring,
            content_type, extra_headers);
        return JS_EXCEPTION;
    }
    bool method_exact = strlen(method) == method_length;
    bool reference_exact = strlen(reference) == reference_length;
    bool content_type_exact = content_type == NULL
        || strlen(content_type) == content_type_length;
    bool extra_headers_exact = extra_headers == NULL
        || strlen(extra_headers) == extra_headers_length;
    FetchRequest request = {
        .method = method, .body = body,
        .body_length = body_length,
        .content_type = content_type, .extra_headers = extra_headers,
        .allow_http_errors = true, .send_low_client_hints = true,
        .accept = "*/*"
    };
    FetchRequestValidationError validation = FETCH_REQUEST_VALIDATION_OK;
    bool request_valid = method_exact && content_type_exact
        && extra_headers_exact;
    if (!method_exact) validation = FETCH_REQUEST_VALIDATION_METHOD;
    else if (!content_type_exact) {
        validation = FETCH_REQUEST_VALIDATION_HEADER_VALUE;
    } else if (!extra_headers_exact) {
        validation = FETCH_REQUEST_VALIDATION_EXTRA_HEADERS;
    } else {
        request_valid = fetch_request_validate(&request, &validation);
    }
    bool valid = valid_policy && destination_valid
                 && special_destination >= 0 && special_destination <= 2
                 && request_valid && reference_exact
                 && body_length <= js_fetch_request_limit(bridge)
                 && url != NULL;
    ScriptRequestPolicy policy;
    TilefinchRequestDestination destination = special_destination == 1
        ? TILEFINCH_DESTINATION_WORKER
        : special_destination == 2
            ? TILEFINCH_DESTINATION_SCRIPT : TILEFINCH_DESTINATION_FETCH;
    valid = valid && script_request_policy_prepare(
        bridge, url, method, request_mode, credentials,
        destination,
        request_mode == TILEFINCH_REQUEST_MODE_CORS, &policy);
    if (!valid) {
        script_fetch_strings_free(
            context, method, reference, body, body_is_cstring,
            content_type, extra_headers);
        if (!request_valid) {
            return script_throw_request_validation(context, validation);
        }
        if (!reference_exact) {
            return JS_ThrowTypeError(context, "Invalid request URL");
        }
        return JS_ThrowTypeError(
            context, "request rejected by origin, context, or quota policy");
    }
    FetchPreparedPageRequest prepared;
    const char *author_referrer = NULL;
    const char *author_referrer_policy = NULL;
    bool referrer_valid = script_request_policy_read_referrer(
        context, bridge, argc, argv, 9, 10, &policy,
        &author_referrer, &author_referrer_policy);
    if (!referrer_valid && JS_HasException(context)) {
        script_request_policy_free_referrer(
            context, author_referrer, author_referrer_policy);
        script_fetch_strings_free(
            context, method, reference, body, body_is_cstring,
            content_type, extra_headers);
        return JS_EXCEPTION;
    }
    if (!script_fetch_body_still_borrowed(
            context, argc, argv, body, body_is_cstring, body_length)) {
        script_request_policy_free_referrer(
            context, author_referrer, author_referrer_policy);
        script_fetch_strings_free(
            context, method, reference, body, body_is_cstring,
            content_type, extra_headers);
        return JS_ThrowTypeError(context, "request body was detached");
    }
    const FetchRequest *authorized = script_request_policy_apply(
        referrer_valid ? &policy : NULL, bridge->session, &request, &prepared);
    if (authorized != NULL) request = *authorized;
    request.redirect_same_origin_only = true;
    bool authorized_valid = authorized != NULL
        && fetch_request_validate(&request, &validation);
    if (!authorized_valid) {
        script_request_policy_free_referrer(
            context, author_referrer, author_referrer_policy);
        script_fetch_strings_free(
            context, method, reference, body, body_is_cstring,
            content_type, extra_headers);
        return script_throw_request_validation(context, validation);
    }
    bool cross_origin = !tilefinch_request_same_origin(&policy.context);
    if (cross_origin && request_mode == TILEFINCH_REQUEST_MODE_CORS) {
        ScriptCorsPreflight preflight;
        bool preflight_ok = script_cors_analyze_request(
                method, content_type, extra_headers, &preflight)
            && script_cors_preflight_blocking(
                bridge, url, method, credentials, &preflight);
        if (!preflight_ok) {
            script_request_policy_free_referrer(
                context, author_referrer, author_referrer_policy);
            script_fetch_strings_free(
                context, method, reference, body, body_is_cstring,
                content_type, extra_headers);
            return JS_ThrowTypeError(context, "CORS preflight failed");
        }
    }
    if (tilefinch_trace_request_body() && body != NULL
        && body_length <= 256 && memchr(body, '\0', body_length) == NULL) {
        fprintf(stderr, "page-request-body method=%s url=%s bytes=%zu value=\"%s\"\n",
                method, url, body_length, body);
    }
    FetchResult *fetched = fetch_result_create(bridge->document->budget);
    if (fetched == NULL) {
        script_request_policy_free_referrer(
            context, author_referrer, author_referrer_policy);
        script_fetch_strings_free(
            context, method, reference, body, body_is_cstring,
            content_type, extra_headers);
        return JS_ThrowInternalError(context, "network result allocation failed");
    }
    if (bridge->result != NULL) bridge->result->network_requests++;
    bool ok = script_fetch_blocking(bridge, bridge->result == NULL ? NULL
                                    : bridge->document->budget,
                                    url, &request,
                                    js_fetch_response_limit(bridge),
                                    script_fetch_timeout_ms(bridge), fetched);
    script_request_policy_free_referrer(
        context, author_referrer, author_referrer_policy);
    script_fetch_strings_free(
        context, method, reference, body, body_is_cstring,
        content_type, extra_headers);
    bool response_allowed = ok && js_rt_script_response_origin_allowed(
        bridge, fetched, url, policy.context.destination,
        policy.context.mode, policy.context.credentials);
    if (!response_allowed) {
        if (bridge->result != NULL) bridge->result->network_failures++;
        JSValue error = JS_ThrowInternalError(
            context, "network request failed: %s",
            ok ? "CORS or cross-origin redirect response blocked"
               : fetched->error);
        fetch_result_free(fetched);
        return error;
    }
    if (bridge->result != NULL) js_rt_record_network_response(bridge->result,
                                                       fetched);
    js_rt_remember_media_json(bridge, fetched, policy.context.destination);
    js_rt_script_store_response_cookies(
        bridge, fetched,
        fetched->effective_url[0] == '\0' ? url : fetched->effective_url,
        policy.context.mode, policy.context.credentials,
        policy.context.destination);
    char visible_headers[FETCH_RESPONSE_HEADERS_LIMIT];
    size_t visible_headers_length = js_rt_script_visible_response_headers(
        bridge, fetched, policy.context.credentials, visible_headers,
        sizeof(visible_headers));
    JSValue response = JS_NewObject(context);
    if (!JS_IsException(response)) {
        if (js_rt_define_field(context, response, "status",
                               JS_NewInt64(context, fetched->status_code)) < 0
            || js_rt_define_field(context, response, "statusText",
                                  JS_NewString(context, fetched->status_text)) < 0
            || js_rt_define_field(context, response, "url",
                                  JS_NewString(context,
                                    fetched->effective_url[0] == '\0'
                                    ? url : fetched->effective_url)) < 0
            || js_rt_define_field(context, response, "contentType",
                                  JS_NewString(context, fetched->content_type)) < 0
            || js_rt_define_field(context, response, "headers",
                                  JS_NewStringLen(
                                      context, visible_headers,
                                      visible_headers_length)) < 0
            || !js_rt_script_set_response_body(
                    context, response, fetched, false)) {
            JS_FreeValue(context, response);
            response = JS_EXCEPTION;
        }
    }
    fetch_result_free(fetched);
    return response;
}

static JSValue js_fetch_async_setup(JSContext *context, DomBridge *bridge,
                                    int argc, JSValueConst *argv,
                                    char **url_slot);

/* __tilefinchFetchAsync: request setup is fetch time in the script split
   (script_split.h). */
static JSValue js_fetch_async(JSContext *context, JSValueConst this_value,
                              int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || bridge->document == NULL || argc < 2) {
        return JS_ThrowTypeError(context, "fetch requires method and URL");
    }
    unsigned split = script_split_enter(SCRIPT_SPLIT_FETCH);
    char *url = script_request_url(context, bridge, argv[1]);
    JSValue value = url == NULL && JS_HasException(context) ? JS_EXCEPTION
        : js_fetch_async_setup(context, bridge, argc, argv, &url);
    budget_free(bridge->budget, url);
    script_split_leave(split);
    return value;
}

/* Takes *url_slot when the request is admitted. */
static JSValue js_fetch_async_setup(JSContext *context, DomBridge *bridge,
                                    int argc, JSValueConst *argv,
                                    char **url_slot)
{
    char *url = *url_slot;
    size_t method_length = 0, reference_length = 0;
    const char *method = JS_ToCStringLen(
        context, &method_length, argv[0]);
    const char *reference = method != NULL
        ? JS_ToCStringLen(context, &reference_length, argv[1]) : NULL;
    const char *body = NULL;
    size_t body_length = 0;
    bool body_is_cstring = false;
    if (method != NULL && reference != NULL
        && argc > 2 && !JS_IsUndefined(argv[2])) {
        if (JS_IsString(argv[2])) {
            body = JS_ToCStringLen(context, &body_length, argv[2]);
            body_is_cstring = true;
        } else {
            body = (const char *) JS_GetArrayBuffer(context, &body_length,
                                                    argv[2]);
        }
    }
    bool body_ok = argc <= 2 || JS_IsUndefined(argv[2]) || body != NULL;
    size_t content_type_length = 0, extra_headers_length = 0;
    const char *content_type = method != NULL && reference != NULL && body_ok
        && argc > 3 && !JS_IsUndefined(argv[3])
        ? JS_ToCStringLen(context, &content_type_length, argv[3]) : NULL;
    bool content_type_ok = argc <= 3 || JS_IsUndefined(argv[3])
        || content_type != NULL;
    const char *extra_headers = method != NULL && reference != NULL && body_ok
        && content_type_ok && argc > 4 && !JS_IsUndefined(argv[4])
        ? JS_ToCStringLen(context, &extra_headers_length, argv[4]) : NULL;
    bool extra_headers_ok = argc <= 4 || JS_IsUndefined(argv[4])
        || extra_headers != NULL;
    bool args_ok = method != NULL && reference != NULL && body_ok
        && content_type_ok && extra_headers_ok;
    bool legacy_timeout = args_ok && argc == 6 && !JS_IsUndefined(argv[5])
        && JS_IsNumber(argv[5]);
    TilefinchRequestMode request_mode = TILEFINCH_REQUEST_MODE_CORS;
    TilefinchCredentialsMode credentials = TILEFINCH_CREDENTIALS_SAME_ORIGIN;
    bool valid_policy = !args_ok || legacy_timeout || script_parse_request_policy(
        context, argc, argv, 5, 6, &request_mode, &credentials);
    args_ok = args_ok && valid_policy;
    int timeout_index = legacy_timeout ? 5 : 7;
    int64_t requested_timeout_ms = 0;
    bool valid_timeout = !args_ok || argc <= timeout_index
        || JS_IsUndefined(argv[timeout_index])
        || JS_ToInt64(context, &requested_timeout_ms,
                      argv[timeout_index]) == 0;
    args_ok = args_ok && valid_timeout;
    int worker_destination_value = args_ok && argc > 8
        ? JS_ToBool(context, argv[8]) : 0;
    bool worker_destination = worker_destination_value > 0;
    args_ok = args_ok && worker_destination_value >= 0;
    FetchPageRedirectMode page_redirect_mode = FETCH_PAGE_REDIRECT_FOLLOW;
    bool redirect_mode_valid = true;
    bool redirect_conversion_failed = false;
    if (args_ok && argc > 11 && !JS_IsUndefined(argv[11])) {
        size_t length = 0;
        const char *value = JS_ToCStringLen(context, &length, argv[11]);
        if (value == NULL) {
            redirect_mode_valid = false;
            redirect_conversion_failed = true;
        } else if (length == 6u && memcmp(value, "follow", 6u) == 0) {
            page_redirect_mode = FETCH_PAGE_REDIRECT_FOLLOW;
        } else if (length == 5u && memcmp(value, "error", 5u) == 0) {
            page_redirect_mode = FETCH_PAGE_REDIRECT_ERROR;
        } else if (length == 6u && memcmp(value, "manual", 6u) == 0) {
            page_redirect_mode = FETCH_PAGE_REDIRECT_MANUAL;
        } else {
            redirect_mode_valid = false;
        }
        JS_FreeCString(context, value);
    }
    args_ok = args_ok && redirect_mode_valid;
    size_t integrity_length = 0;
    const char *integrity = args_ok && argc > 12 && !JS_IsUndefined(argv[12])
        ? JS_ToCStringLen(context, &integrity_length, argv[12]) : NULL;
    bool integrity_valid = !args_ok || argc <= 12 || JS_IsUndefined(argv[12])
        || (integrity != NULL
            && strlen(integrity) == integrity_length
            && integrity_length <= TILEFINCH_INTEGRITY_METADATA_LIMIT);
    args_ok = args_ok && integrity_valid;
    size_t accept_length = 3u;
    bool accept_allocated = args_ok && argc > 13 && !JS_IsUndefined(argv[13]);
    const char *accept = accept_allocated
        ? JS_ToCStringLen(context, &accept_length, argv[13]) : "*/*";
    bool accept_valid = !args_ok || (accept != NULL && strlen(accept) == accept_length
        && accept_length <= JS_FETCH_MAXIMUM_ACCEPT_BYTES);
    args_ok = args_ok && accept_valid;
    int prefer_text_value = args_ok && argc > 15 && !JS_IsUndefined(argv[15])
        ? JS_ToBool(context, argv[15]) : 0;
    bool prefer_text_response = prefer_text_value > 0;
    args_ok = args_ok && prefer_text_value >= 0;
    FetchCacheMode cache_mode = FETCH_CACHE_DEFAULT;
    bool cache_mode_valid = true;
    bool cache_mode_conversion_failed = false;
    if (args_ok && argc > 14 && !JS_IsUndefined(argv[14])) {
        size_t length = 0;
        const char *value = JS_ToCStringLen(context, &length, argv[14]);
        if (value == NULL) {
            cache_mode_valid = false;
            cache_mode_conversion_failed = true;
        } else if (strlen(value) != length) {
            cache_mode_valid = false;
        } else if ((length == 7u && memcmp(value, "default", 7u) == 0)
                   || (length == 11u
                       && memcmp(value, "force-cache", 11u) == 0)) {
            cache_mode = FETCH_CACHE_DEFAULT;
        } else if (length == 8u && memcmp(value, "no-cache", 8u) == 0) {
            cache_mode = FETCH_CACHE_NO_CACHE;
        } else if (length == 8u && memcmp(value, "no-store", 8u) == 0) {
            cache_mode = FETCH_CACHE_NO_STORE;
        } else if (length == 6u && memcmp(value, "reload", 6u) == 0) {
            cache_mode = FETCH_CACHE_RELOAD;
        } else {
            cache_mode_valid = false;
        }
        JS_FreeCString(context, value);
    }
    if (method == NULL || reference == NULL
        || (argc > 2 && !JS_IsUndefined(argv[2]) && body == NULL)
        || (argc > 3 && !JS_IsUndefined(argv[3]) && content_type == NULL)
        || (argc > 4 && !JS_IsUndefined(argv[4])
            && extra_headers == NULL) || !valid_policy || !valid_timeout
        || worker_destination_value < 0 || !redirect_mode_valid
        || !integrity_valid || !accept_valid || !cache_mode_valid
        || prefer_text_value < 0) {
        script_fetch_strings_free(
            context, method, reference, body, body_is_cstring,
            content_type, extra_headers);
        if (integrity != NULL) JS_FreeCString(context, integrity);
        if (accept_allocated && accept != NULL) {
            JS_FreeCString(context, accept);
        }
        if (!redirect_mode_valid && !redirect_conversion_failed) {
            return JS_ThrowTypeError(context, "Invalid redirect mode");
        }
        if (!integrity_valid && integrity != NULL) {
            return JS_ThrowTypeError(context, "Invalid integrity metadata");
        }
        if (!cache_mode_valid && !cache_mode_conversion_failed) {
            return JS_ThrowTypeError(context, "Invalid cache mode");
        }
        return JS_HasException(context)
            ? JS_EXCEPTION
            : JS_ThrowTypeError(context, "Invalid fetch arguments");
    }
    bool method_exact = strlen(method) == method_length;
    bool reference_exact = strlen(reference) == reference_length;
    bool content_type_exact = content_type == NULL
        || strlen(content_type) == content_type_length;
    bool extra_headers_exact = extra_headers == NULL
        || strlen(extra_headers) == extra_headers_length;
    /* A digest is of the whole body, and an opaque response shows none. */
    bool on_arrival = argc > 16 && JS_ToBool(context, argv[16]) > 0
        && integrity_length == 0
        && request_mode != TILEFINCH_REQUEST_MODE_NO_CORS;
    FetchRequest request = {
        .method = method, .body = body,
        .body_length = body_length,
        .content_type = content_type, .extra_headers = extra_headers,
        .cache_mode = cache_mode,
        .allow_http_errors = true,
        .send_low_client_hints = true,
        .accept = accept,
        .body_on_arrival = on_arrival,
        .page_redirect_mode = page_redirect_mode
    };
    FetchRequestValidationError validation = FETCH_REQUEST_VALIDATION_OK;
    bool request_valid = method_exact && content_type_exact
        && extra_headers_exact;
    if (!method_exact) validation = FETCH_REQUEST_VALIDATION_METHOD;
    else if (!content_type_exact) {
        validation = FETCH_REQUEST_VALIDATION_HEADER_VALUE;
    } else if (!extra_headers_exact) {
        validation = FETCH_REQUEST_VALIDATION_EXTRA_HEADERS;
    } else {
        request_valid = fetch_request_validate(&request, &validation);
    }
    bool valid = request_valid && reference_exact
                 && body_length <= js_fetch_request_limit(bridge)
                 && url != NULL;
    /* Every native slot belongs to a request already on the wire, so a full
       table always drains.  It is backpressure for the JavaScript FIFO in
       front of this function, exactly like a full shared page scheduler
       below, never a failed Fetch. */
    bool native_slots_full = bridge->async_fetch_count
        >= sizeof(bridge->async_fetches) / sizeof(bridge->async_fetches[0]);
    ScriptRequestPolicy policy;
    TilefinchRequestDestination destination = worker_destination
        ? TILEFINCH_DESTINATION_WORKER : TILEFINCH_DESTINATION_FETCH;
    /* Fetch admits a cross-origin no-cors request and filters its response
       to an opaque one (status 0, no URL, headers or body) on delivery.  It
       is the script form of an <img> or a form post, so it is limited below
       to a CORS-safelisted method and headers: anything that would need a
       preflight under CORS is refused rather than sent unannounced. */
    bool no_cors_fetch = request_mode == TILEFINCH_REQUEST_MODE_NO_CORS
        && destination == TILEFINCH_DESTINATION_FETCH;
    valid = valid && script_request_policy_prepare(
        bridge, url, method, request_mode, credentials,
        destination,
        request_mode == TILEFINCH_REQUEST_MODE_CORS || no_cors_fetch,
        &policy);
    FetchPreparedPageRequest prepared;
    const char *author_referrer = NULL;
    const char *author_referrer_policy = NULL;
    bool body_detached = false;
    if (valid) {
        bool referrer_valid = script_request_policy_read_referrer(
            context, bridge, argc, argv, 9, 10, &policy,
            &author_referrer, &author_referrer_policy);
        body_detached = !script_fetch_body_still_borrowed(
            context, argc, argv, body, body_is_cstring, body_length);
        const FetchRequest *authorized = body_detached ? NULL
            : script_request_policy_apply(
                  referrer_valid ? &policy : NULL,
                  bridge->session, &request, &prepared);
        if (authorized != NULL) request = *authorized;
        request.redirect_same_origin_only = true;
        request_valid = authorized != NULL
            && fetch_request_validate(&request, &validation);
        valid = request_valid;
    }
    char target_origin[TILEFINCH_ORIGIN_SERIALIZED_LIMIT] = {0};
    bool target_origin_valid = valid
        && tilefinch_url_origin(url, target_origin, sizeof(target_origin));
    bool cross_origin = target_origin_valid
        && !tilefinch_request_same_origin(&policy.context);
    if (valid && !target_origin_valid) valid = false;
    if (valid && cross_origin && no_cors_fetch) {
        ScriptCorsPreflight simple;
        valid = script_cors_analyze_request(
                method, content_type, extra_headers, &simple)
            && !simple.required;
    }
    bool slot_deferred = valid && native_slots_full;
    if (slot_deferred) valid = false;
    /* The preflight never blocks here: while it is in flight the request
       is deferred like a full scheduler (see script_cors_preflight_async). */
    bool preflight_deferred = false, preflight_realm_deferred = false,
         preflight_decision_deferred = false;
    ScriptCorsPreflightEntry *preflight_grant = NULL;
    if (valid && cross_origin
        && request_mode == TILEFINCH_REQUEST_MODE_CORS) {
        ScriptCorsPreflight preflight;
        ScriptCorsPreflightOutcome outcome = script_cors_analyze_request(
                method, content_type, extra_headers, &preflight)
            ? script_cors_preflight_async(
                  bridge, url, method, credentials, &preflight,
                  &preflight_grant)
            : SCRIPT_CORS_PREFLIGHT_DENIED;
        preflight_deferred = outcome == SCRIPT_CORS_PREFLIGHT_WAIT;
        preflight_realm_deferred =
            outcome == SCRIPT_CORS_PREFLIGHT_WAIT_REALM;
        preflight_decision_deferred =
            outcome == SCRIPT_CORS_PREFLIGHT_WAIT_DECISION;
        if (preflight_deferred || preflight_realm_deferred
            || preflight_decision_deferred) valid = false;
        if (outcome == SCRIPT_CORS_PREFLIGHT_DENIED) {
            script_request_policy_free_referrer(
                context, author_referrer, author_referrer_policy);
            script_fetch_strings_free(
                context, method, reference, body, body_is_cstring,
                content_type, extra_headers);
            if (integrity != NULL) JS_FreeCString(context, integrity);
            if (accept_allocated && accept != NULL) {
                JS_FreeCString(context, accept);
            }
            return JS_ThrowTypeError(context, "CORS preflight failed");
        }
    }
    if (valid && bridge->fetch_scheduler == NULL) {
        bridge->fetch_scheduler = script_runtime_fetch_scheduler(bridge->host);
    }
    long scheduler_timeout_ms = bridge->fetch_timeout_ms < 5000
        ? 5000 : (long) bridge->fetch_timeout_ms;
    if (requested_timeout_ms > 0
        && requested_timeout_ms < scheduler_timeout_ms) {
        scheduler_timeout_ms = (long) requested_timeout_ms;
    }
    size_t response_limit = js_fetch_response_limit(bridge);
    /* A cross-origin no-cors body is discarded on delivery (the response is
       opaque), so it reserves a beacon-sized share of the shared scheduler's
       response bytes, not a full fetch's: ad and analytics pixels then no
       longer hold the reservations that the page's own requests wait for.
       A larger opaque body is a network error. */
    if (cross_origin && no_cors_fetch
        && response_limit > JS_FETCH_OPAQUE_MAXIMUM_BYTES) {
        response_limit = JS_FETCH_OPAQUE_MAXIMUM_BYTES;
    }
    char *integrity_copy = NULL;
    bool integrity_copy_failed = false;
    if (valid && integrity_length != 0u) {
        integrity_copy = budget_malloc(bridge->budget, integrity_length + 1u);
        integrity_copy_failed = integrity_copy == NULL;
        if (!integrity_copy_failed) {
            memcpy(integrity_copy, integrity, integrity_length);
            integrity_copy[integrity_length] = '\0';
        }
    }
    if (integrity_copy_failed) valid = false;
    /* fetch() keeps the response pool it had before the realm's scheduler
       was widened for dynamic scripts (SCRIPT_DYNAMIC_INFLIGHT_REQUESTS):
       its in-flight bounds share at most the 2 MiB that pool held, so page
       requests stay as concurrent as before. */
    bool fetch_pool_deferred = false;
    if (valid && bridge->fetch_scheduler != NULL) {
        size_t pool = bridge->maximum_script_bytes
                < SCRIPT_RUNTIME_FETCH_POOL_BYTES
            ? bridge->maximum_script_bytes : SCRIPT_RUNTIME_FETCH_POOL_BYTES;
        /* The pool bounds concurrency, not memory (each response is still
           capped by response_limit and staged through the Budget).  A
           response bound above the pool's share used to fill it alone, so
           every later fetch() waited for the one in flight; one long-lived
           request (a streamed RPC, a long poll) then starved the realm's
           whole FIFO for as long as it stayed open. */
        size_t reserved = 0;
        for (size_t i = 0; i < bridge->async_fetch_count; i++) {
            size_t charge = js_fetch_pool_charge(
                pool, bridge->async_fetches[i].response_bound);
            reserved = charge > SIZE_MAX - reserved ? SIZE_MAX
                                                    : reserved + charge;
        }
        size_t charge = js_fetch_pool_charge(pool, response_limit);
        fetch_pool_deferred = reserved != 0
            && (charge > pool || reserved > pool - charge);
    }
    /* A held page domain (the native player owns the screen) admits
       nothing until it is released: wait on the slow fallback timer below
       rather than re-running admission every 10 ms for the whole video. */
    if (valid && fetch_scheduler_held(bridge->fetch_scheduler))
        fetch_pool_deferred = true;
    uint64_t id = valid && !fetch_pool_deferred
            && bridge->fetch_scheduler != NULL
        ? fetch_scheduler_enqueue(
            bridge->fetch_scheduler, url, &request,
            response_limit, scheduler_timeout_ms)
        : 0;
    /* The JavaScript layer already owns a bounded FIFO in front of this
       scheduler.  A full shared page domain is therefore backpressure, not a
       failed Fetch: return the reserved zero sentinel so it can retain the
       logical request and retry from a timer turn (other realms, images and
       media free shared capacity without telling this one).  A full native
       table or fetch pool belongs to this realm alone and is freed only by
       one of its own requests completing or being cancelled, both of which
       pump the FIFO: return -1 so it waits for that instead of polling.  All
       policy, URL and request-shape failures continue to throw below. */
    if (id != 0 && preflight_grant != NULL && preflight_grant->single_use)
        script_cors_preflight_clear(bridge, preflight_grant);
    bool realm_deferred = slot_deferred || fetch_pool_deferred
        || preflight_realm_deferred;
    bool scheduler_deferred = realm_deferred || preflight_deferred
        || (id == 0 && valid
        && fetch_scheduler_enqueue_would_block(
               bridge->fetch_scheduler, response_limit));
    script_request_policy_free_referrer(
        context, author_referrer, author_referrer_policy);
#ifndef TILEFINCH_NO_TRACE
    if (getenv("TILEFINCH_TRACE_NETWORK_RESPONSES") != NULL) {
        fprintf(stderr,
                "tilefinch-network-request: id=%llu method=%.*s "
                "mode=%d credentials=%d body-bytes=%zu outcome=%s "
                "scheduler-error=\"%s\" url=\"%s\"\n",
                (unsigned long long) id, (int) method_length, method,
                (int) request_mode, (int) credentials, body_length,
                id != 0 ? "admitted"
                    : slot_deferred ? "deferred-slots"
                    : fetch_pool_deferred ? "deferred-pool"
                    : preflight_deferred || preflight_realm_deferred
                            || preflight_decision_deferred
                        ? "deferred-preflight"
                    : scheduler_deferred ? "deferred" : "refused",
                /* Only an attempted enqueue owns the scheduler's last
                   error; a realm deferral never reached it. */
                id != 0 || !valid || realm_deferred
                        || preflight_decision_deferred
                        || bridge->fetch_scheduler == NULL ? ""
                    : fetch_scheduler_last_error(bridge->fetch_scheduler),
                url == NULL ? "<invalid>" : url);
    }
#endif
    script_fetch_strings_free(
        context, method, reference, body, body_is_cstring,
        content_type, extra_headers);
    if (integrity != NULL) JS_FreeCString(context, integrity);
    if (accept_allocated && accept != NULL) {
        JS_FreeCString(context, accept);
    }
    if (id == 0) {
        budget_free(bridge->budget, integrity_copy);
        if (JS_HasException(context)) return JS_EXCEPTION;
        /* -2: waiting for a preflight decision. The FIFO parks this
           request and starts the ones behind it (see
           __tilefinchCorsPreflightDecisions). */
        if (preflight_decision_deferred) return JS_NewInt32(context, -2);
        if (scheduler_deferred)
            return JS_NewInt32(context, realm_deferred ? -1 : 0);
        if (integrity_copy_failed) {
            return JS_ThrowRangeError(
                context, "integrity metadata exceeded memory budget");
        }
        if (body_detached)
            return JS_ThrowTypeError(context, "request body was detached");
        if (!request_valid) {
            return script_throw_request_validation(context, validation);
        }
        if (!reference_exact) {
            return JS_ThrowTypeError(context, "Invalid request URL");
        }
        if (bridge->result != NULL) {
            bridge->result->async_network_quota_rejected++;
        }
        /* An origin, CSP, content-blocking, address-space or memory refusal
           is a Fetch network error: fetch() rejects with a TypeError and XHR
           fires error.  Concurrency never reaches here (see the deferrals
           above). */
        return JS_ThrowTypeError(
            context, "async request refused by origin, policy, or quota");
    }
    ScriptAsyncFetch *async_fetch =
        &bridge->async_fetches[bridge->async_fetch_count++];
    *async_fetch = (ScriptAsyncFetch) {
        .id = id, .mode = request_mode, .credentials = credentials,
        .destination = destination,
        .prefer_text_response = prefer_text_response,
        .integrity = integrity_copy,
        .integrity_length = integrity_length,
        .on_arrival = on_arrival,
        .response_bound = response_limit
    };
    url[strcspn(url, "#")] = '\0';
    async_fetch->url = budget_realloc(bridge->budget, url, strlen(url) + 1u);
    if (async_fetch->url == NULL) async_fetch->url = url;
    *url_slot = NULL;
    if (bridge->result != NULL) {
        bridge->result->network_requests++;
        bridge->result->async_network_queued++;
        if (bridge->async_fetch_count
            > bridge->result->async_network_peak_inflight) {
            bridge->result->async_network_peak_inflight =
                bridge->async_fetch_count;
        }
    }
    return JS_NewInt64(context, (int64_t) id);
}

static bool script_event_source_headers(void *opaque,
                                        const FetchResult *metadata)
{
    ScriptEventSource *source = opaque;
    if (source == NULL || !source->active || metadata == NULL) return false;
    static const char event_stream[] = "text/event-stream";
    source->headers_valid = metadata->status_code == 200
        && strncasecmp(metadata->content_type, event_stream,
                       sizeof(event_stream) - 1u) == 0
        && strchr(" \t;", metadata->content_type[sizeof(event_stream) - 1u]) != NULL
        && js_rt_script_response_origin_allowed(
            source->bridge, metadata, source->target_origin,
            TILEFINCH_DESTINATION_FETCH, TILEFINCH_REQUEST_MODE_CORS,
            source->credentials);
    source->headers_pending = source->headers_valid;
    if (metadata->effective_url[0] != '\0') {
        (void) tilefinch_url_origin(
            metadata->effective_url, source->response_origin,
            sizeof(source->response_origin));
    }
    if (!source->headers_valid) {
        source->terminal_response = true;
        snprintf(source->error, sizeof(source->error),
                 "EventSource requires HTTP 200 text/event-stream");
    }
    return source->headers_valid;
}

/* The scheduler hands the stream no more than the pending buffer has room
   for and keeps the rest until script takes the buffer, so a page busy
   between two pumps (a synchronous XHR, a long script) does not fail the
   stream. */
static size_t script_event_source_capacity(void *opaque)
{
    const ScriptEventSource *source = opaque;
    if (source == NULL || !source->active || !source->headers_valid
        || source->pending_length > SCRIPT_EVENT_SOURCE_PENDING_BYTES)
        return SIZE_MAX;
    return SCRIPT_EVENT_SOURCE_PENDING_BYTES - source->pending_length;
}

static bool script_event_source_body(void *opaque,
                                     const unsigned char *data,
                                     size_t length)
{
    ScriptEventSource *source = opaque;
    if (source == NULL || !source->active || !source->headers_valid
        || data == NULL || length == 0) {
        return length == 0;
    }
    if (length > SCRIPT_EVENT_SOURCE_PENDING_BYTES - source->pending_length) {
        snprintf(source->error, sizeof(source->error),
                 "EventSource pending-byte quota exceeded");
        return false;
    }
    memcpy(source->pending + source->pending_length, data, length);
    source->pending_length += length;
    return true;
}

static void script_event_source_clear(DomBridge *bridge,
                                      ScriptEventSource *source,
                                      bool cancel)
{
    if (bridge == NULL || source == NULL || !source->active) return;
    if (cancel && bridge->fetch_scheduler != NULL && source->id != 0) {
        fetch_scheduler_release_request(bridge->fetch_scheduler, &source->id,
            "EventSource closed");
    }
    budget_free(bridge->budget, source->pending);
    memset(source, 0, sizeof(*source));
    if (bridge->event_source_count != 0) bridge->event_source_count--;
}

static JSValue js_event_source_start(JSContext *context,
                                     JSValueConst this_value,
                                     int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || bridge->document == NULL || argc < 1) {
        return JS_ThrowTypeError(context, "EventSource requires a URL");
    }
    size_t reference_length = 0, last_id_length = 0;
    const char *reference = JS_ToCStringLen(
        context, &reference_length, argv[0]);
    if (reference == NULL) return JS_EXCEPTION;
    int with_credentials_value = argc > 1 ? JS_ToBool(context, argv[1]) : 0;
    if (with_credentials_value < 0) {
        JS_FreeCString(context, reference);
        return JS_EXCEPTION;
    }
    bool with_credentials = with_credentials_value > 0;
    const char *last_id = NULL;
    if (argc > 2 && !JS_IsUndefined(argv[2])) {
        last_id = JS_ToCStringLen(context, &last_id_length, argv[2]);
        if (last_id == NULL) {
            JS_FreeCString(context, reference);
            return JS_EXCEPTION;
        }
    }
    if (last_id != NULL && (last_id_length > 1024
            || memchr(last_id, '\r', last_id_length) != NULL
            || memchr(last_id, '\n', last_id_length) != NULL)) {
        JS_FreeCString(context, reference);
        JS_FreeCString(context, last_id);
        return JS_ThrowTypeError(context, "Invalid EventSource request");
    }
    char url[TILEFINCH_URL_SERIALIZED_LIMIT],
         target_origin[TILEFINCH_ORIGIN_SERIALIZED_LIMIT],
         extra_headers[1100] = {0};
    bool valid = strlen(reference) == reference_length
        && tilefinch_url_resolve(
            bridge->document_url, reference, url, sizeof(url))
        && tilefinch_url_origin(
            url, target_origin, sizeof(target_origin))
        && bridge->event_source_count < SCRIPT_EVENT_SOURCE_LIMIT;
    if (valid && last_id != NULL && last_id_length != 0) {
        int written = snprintf(extra_headers, sizeof(extra_headers),
                               "Last-Event-ID: %s", last_id);
        valid = written > 0 && (size_t) written < sizeof(extra_headers);
    }
    ScriptEventSource *source = NULL;
    for (size_t i = 0; valid && i < SCRIPT_EVENT_SOURCE_LIMIT; i++) {
        if (!bridge->event_sources[i].active) {
            source = &bridge->event_sources[i];
            break;
        }
    }
    TilefinchCredentialsMode credentials = with_credentials
        ? TILEFINCH_CREDENTIALS_INCLUDE
        : TILEFINCH_CREDENTIALS_SAME_ORIGIN;
    ScriptRequestPolicy policy;
    valid = valid && source != NULL
        && script_request_policy_prepare(
            bridge, url, "GET", TILEFINCH_REQUEST_MODE_CORS, credentials,
            TILEFINCH_DESTINATION_FETCH, true, &policy);
    FetchRequest request = {
        .method = "GET",
        .accept = "text/event-stream",
        .extra_headers = extra_headers[0] == '\0' ? NULL : extra_headers,
        .allow_http_errors = true,
        .send_low_client_hints = true,
        /* The streaming header callback performs the CORS decision before
           exposing the first byte; transport-level buffered CORS would only
           run after a long-lived response completed. */
        .enforce_cors = false,
        .cors_response_check_deferred = true,
        .redirect_same_origin_only = true
    };
    FetchPreparedPageRequest prepared;
    if (valid) {
        const FetchRequest *authorized = script_request_policy_apply(
            &policy, bridge->session, &request, &prepared);
        if (authorized != NULL) request = *authorized;
        valid = authorized != NULL && fetch_request_validate(&request, NULL);
    }
    if (valid && bridge->fetch_scheduler == NULL) {
        bridge->fetch_scheduler = script_runtime_fetch_scheduler(bridge->host);
    }
    unsigned char *pending = valid
        ? budget_malloc(bridge->budget, SCRIPT_EVENT_SOURCE_PENDING_BYTES)
        : NULL;
    valid = valid && pending != NULL && bridge->fetch_scheduler != NULL;
    if (valid) {
        memset(source, 0, sizeof(*source));
        source->active = true;
        bridge->event_source_count++;
        source->bridge = bridge;
        source->credentials = credentials;
        source->pending = pending;
        snprintf(source->target_origin, sizeof(source->target_origin),
                 "%s", target_origin);
        source->stream = (FetchStreamOptions) {
            .on_headers = script_event_source_headers,
            .on_body = script_event_source_body,
            .on_capacity = script_event_source_capacity,
            .opaque = source
        };
        source->id = fetch_scheduler_enqueue_stream(
            bridge->fetch_scheduler, url, &request, 256u * 1024u,
            bridge->fetch_timeout_ms < 30000
                ? 30000 : (long) bridge->fetch_timeout_ms,
            &source->stream);
        valid = source->id != 0;
    }
    if (!valid) {
        if (source != NULL && source->active) {
            script_event_source_clear(bridge, source, true);
        } else {
            budget_free(bridge->budget, pending);
        }
    }
    JS_FreeCString(context, reference);
    if (last_id != NULL) JS_FreeCString(context, last_id);
    if (!valid) {
        return JS_ThrowRangeError(
            context, "EventSource rejected by origin, memory, or quota");
    }
    if (bridge->result != NULL) {
        bridge->result->network_requests++;
        bridge->result->async_network_queued++;
    }
    return JS_NewInt64(context, (int64_t) source->id);
}

static JSValue js_event_source_close(JSContext *context,
                                     JSValueConst this_value,
                                     int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    int64_t id = 0;
    if (bridge == NULL || argc < 1)
        return JS_ThrowTypeError(context, "EventSource close requires id");
    if (JS_ToInt64(context, &id, argv[0]) < 0) {
        return JS_EXCEPTION;
    }
    for (size_t i = 0; i < SCRIPT_EVENT_SOURCE_LIMIT; i++) {
        ScriptEventSource *source = &bridge->event_sources[i];
        if (source->active && source->id == (uint64_t) id) {
            script_event_source_clear(bridge, source, true);
            return JS_TRUE;
        }
    }
    return JS_FALSE;
}

void js_rt_event_sources_destroy(DomBridge *bridge)
{
    if (bridge == NULL) return;
    for (size_t i = 0; i < SCRIPT_EVENT_SOURCE_LIMIT; i++) {
        script_event_source_clear(bridge, &bridge->event_sources[i], true);
    }
}

bool js_rt_network_call_global(ScriptRuntime *runtime, const char *name,
                              int argc, JSValueConst *argv)
{
    /* Current deliveries have at most nine arguments. A refused JS value is
       an exception sentinel, never an argument author code may observe. */
    if (runtime == NULL || name == NULL || argc < 0 || argc > 9
        || (argc != 0 && argv == NULL)) return false;
    JSContext *context = runtime->context;
    for (int i = 0; i < argc; i++) {
        if (!JS_IsException(argv[i])) continue;
        js_rt_record_exception(context, &runtime->result);
        return false;
    }
    JSValue global = JS_GetGlobalObject(context);
    if (JS_IsException(global)) {
        js_rt_record_exception(context, &runtime->result);
        return false;
    }
    JSValue function = JS_GetPropertyStr(context, global, name);
    /* A lazy module's delivery hook (EventSource, multiplayer) reads
       undefined until that module loads; a stream a page opened through
       the bare native then has no script owner, as an unknown id has.
       Any other hook is published before page script runs, so its absence
       is a failure. */
    if (JS_IsUndefined(function)
        && (strcmp(name, "__tilefinchDeliverEventSource") == 0
            || strcmp(name, "__tilefinchDeliverMultiplayer") == 0)) {
        JS_FreeValue(context, global);
        return true;
    }
    if (JS_IsException(function) || !JS_IsFunction(context, function)) {
        JS_FreeValue(context, function);
        JS_FreeValue(context, global);
        js_rt_record_exception(context, &runtime->result);
        return false;
    }
    JSValue result = JS_Call(context, function, global, argc, argv);
    JS_FreeValue(context, function);
    JS_FreeValue(context, global);
    if (JS_IsException(result)) {
        js_rt_record_exception(context, &runtime->result);
        JS_FreeValue(context, result);
        return false;
    }
    JS_FreeValue(context, result);
    return true;
}

bool js_rt_event_sources_deliver(ScriptRuntime *runtime,
                                 size_t completion_budget,
                                 size_t *author_tasks)
{
    if (runtime == NULL || completion_budget == 0) return true;
    DomBridge *bridge = &runtime->bridge;
    for (size_t i = 0; i < SCRIPT_EVENT_SOURCE_LIMIT; i++) {
        ScriptEventSource *source = &bridge->event_sources[i];
        if (!source->active) continue;
        const char *kind = NULL, *text = "";
        size_t text_length = 0;
        if (source->headers_pending) {
            source->headers_pending = false;
            kind = "open";
        } else if (source->pending_length != 0) {
            kind = "chunk";
            text = (const char *) source->pending;
            text_length = source->pending_length;
        }
        if (kind != NULL) {
            JSValue arguments[4] = {
                JS_NewInt64(runtime->context, (int64_t) source->id),
                JS_NewString(runtime->context, kind),
                strcmp(kind, "chunk") == 0
                    ? JS_NewArrayBufferCopy(
                        runtime->context, (const uint8_t *) text, text_length)
                    : JS_NewStringLen(runtime->context, text, text_length),
                JS_NewString(runtime->context, source->response_origin)
            };
            /* The chunk is copied into script's ArrayBuffer. Empty the
               buffer before script runs: a handler that pumps the scheduler
               (a synchronous XHR) appends the next bytes to it. */
            if (strcmp(kind, "chunk") == 0) source->pending_length = 0;
            bool delivered = js_rt_network_call_global(
                runtime, "__tilefinchDeliverEventSource", 4,
                arguments);
            for (size_t value = 0; value < 4; value++) {
                JS_FreeValue(runtime->context, arguments[value]);
            }
            if (!delivered) return false;
            if (author_tasks != NULL) (*author_tasks)++;
            return true;
        }
        bool success = false;
        FetchStreamMetrics metrics;
        FetchResult *fetched = fetch_result_create(bridge->budget);
        if (fetched == NULL) {
            js_rt_note_delivery_refusal(runtime);
            continue;
        }
        if (!fetch_scheduler_take_stream(
                bridge->fetch_scheduler, source->id, &success,
                &metrics, fetched)) {
            fetch_result_free(fetched);
            continue;
        }
        if (success && !js_rt_script_response_origin_allowed(
                bridge, fetched, source->target_origin,
                TILEFINCH_DESTINATION_FETCH, TILEFINCH_REQUEST_MODE_CORS,
                source->credentials)) {
            success = false;
            source->terminal_response = true;
            snprintf(fetched->error, sizeof(fetched->error), "%s",
                     "EventSource CORS response blocked");
        }
        const char *error = source->error[0] != '\0'
            ? source->error
            : fetched->error;
        uint64_t id = source->id;
        JSValue arguments[4] = {
            JS_NewInt64(runtime->context, (int64_t) id),
            JS_NewString(runtime->context,
                         source->terminal_response ? "terminal" : "finish"),
            JS_NewString(runtime->context, success ? "" : error),
            JS_NewString(runtime->context, source->response_origin)
        };
        /* Release slot and fetched buffer BEFORE invoking author JS so an
           onerror/close handler that opens a replacement EventSource in this
           slot is not clobbered when js_rt_network_call_global returns. */
        fetch_result_free(fetched);
        script_event_source_clear(bridge, source, false);
        if (bridge->result != NULL) {
            bridge->result->async_network_completed++;
            if (!success) bridge->result->network_failures++;
        }
        bool delivered = js_rt_network_call_global(
            runtime, "__tilefinchDeliverEventSource", 4, arguments);
        for (size_t value = 0; value < 4; value++) {
            JS_FreeValue(runtime->context, arguments[value]);
        }
        if (!delivered) return false;
        if (author_tasks != NULL) (*author_tasks)++;
        return true;
    }
    return true;
}

static JSValue js_websocket_start(JSContext *context,
                                  JSValueConst this_value,
                                  int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || bridge->document == NULL || argc < 1)
        return JS_ThrowTypeError(context, "WebSocket requires a URL");
    size_t url_length = 0, protocols_length = 0;
    const char *url = JS_ToCStringLen(context, &url_length, argv[0]);
    if (url == NULL) return JS_EXCEPTION;
    const char *protocols = NULL;
    if (argc > 1 && !JS_IsUndefined(argv[1])) {
        protocols = JS_ToCStringLen(context, &protocols_length, argv[1]);
        if (protocols == NULL) {
            JS_FreeCString(context, url);
            return JS_EXCEPTION;
        }
    }
    bool valid = url != NULL && strlen(url) == url_length
        && url_length < TILEFINCH_URL_SERIALIZED_LIMIT
        && bridge->websocket_count < SCRIPT_WEBSOCKET_LIMIT
        && (protocols == NULL
            || (strlen(protocols) == protocols_length
                && protocols_length < FETCH_WEBSOCKET_PROTOCOLS_LIMIT));
    char policy_url[TILEFINCH_URL_SERIALIZED_LIMIT] = {0};
    if (valid && strncasecmp(url, "wss://", 6u) == 0) {
        int written = snprintf(
            policy_url, sizeof(policy_url), "https%s", url + 3u);
        valid = written > 0 && (size_t) written < sizeof(policy_url);
    } else if (valid && strncasecmp(url, "ws://", 5u) == 0) {
        int written = snprintf(
            policy_url, sizeof(policy_url), "http%s", url + 2u);
        valid = written > 0 && (size_t) written < sizeof(policy_url);
    } else {
        valid = false;
    }
    ScriptWebSocket *socket = NULL;
    for (size_t i = 0; valid && i < SCRIPT_WEBSOCKET_LIMIT; i++) {
        if (!bridge->websockets[i].active) {
            socket = &bridge->websockets[i];
            break;
        }
    }
    ScriptRequestPolicy policy;
    valid = valid && socket != NULL
        && script_request_policy_prepare(
            bridge, policy_url, "GET", TILEFINCH_REQUEST_MODE_CORS,
            TILEFINCH_CREDENTIALS_INCLUDE, TILEFINCH_DESTINATION_FETCH,
            true, &policy);
    FetchRequest request = {
        .method = "GET",
        .allow_http_errors = true,
        .send_low_client_hints = true,
        .enforce_cors = false,
        .redirect_same_origin_only = true
    };
    FetchPreparedPageRequest prepared;
    if (valid) {
        const FetchRequest *authorized = script_request_policy_apply(
            &policy, bridge->session, &request, &prepared);
        if (authorized != NULL) request = *authorized;
        valid = authorized != NULL;
    }
    bool allocated_scratch = false;
    if (valid && bridge->websocket_event_scratch == NULL) {
        bridge->websocket_event_scratch = budget_malloc_category(
            bridge->budget, BUDGET_CATEGORY_JAVASCRIPT,
            FETCH_WEBSOCKET_MESSAGE_LIMIT);
        allocated_scratch = bridge->websocket_event_scratch != NULL;
        valid = allocated_scratch;
    }
    uint64_t id = valid ? fetch_background_websocket_open(
        bridge->budget, url, &request, protocols,
        bridge->fetch_timeout_ms < 30000
            ? 30000 : (long) bridge->fetch_timeout_ms) : 0;
    if (id != 0) {
        *socket = (ScriptWebSocket) { .active = true, .id = id };
        bridge->websocket_count++;
        if (bridge->result != NULL) {
            bridge->result->network_requests++;
            bridge->result->async_network_queued++;
        }
    } else if (allocated_scratch && bridge->websocket_count == 0) {
        budget_free(bridge->budget, bridge->websocket_event_scratch);
        bridge->websocket_event_scratch = NULL;
    }
    if (url != NULL) JS_FreeCString(context, url);
    if (protocols != NULL) JS_FreeCString(context, protocols);
    return JS_NewInt64(context, (int64_t) id);
}

static ScriptWebSocket *script_websocket_find(
    DomBridge *bridge, uint64_t id)
{
    if (bridge == NULL || id == 0) return NULL;
    for (size_t i = 0; i < SCRIPT_WEBSOCKET_LIMIT; i++) {
        ScriptWebSocket *socket = &bridge->websockets[i];
        if (socket->active && socket->id == id) return socket;
    }
    return NULL;
}

static JSValue js_websocket_send(JSContext *context,
                                 JSValueConst this_value,
                                 int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    int64_t id = 0;
    size_t length = 0;
    uint8_t *bytes = NULL;
    bool binary = false;
    if (bridge == NULL || argc < 3)
        return JS_ThrowTypeError(context, "WebSocket send requires id, data and binary flag");
    if (JS_ToInt64(context, &id, argv[0]) < 0) return JS_EXCEPTION;
    bytes = JS_GetArrayBuffer(context, &length, argv[1]);
    if (bytes == NULL) return JS_EXCEPTION;
    int binary_value = JS_ToBool(context, argv[2]);
    if (binary_value < 0) return JS_EXCEPTION;
    binary = binary_value > 0;
    ScriptWebSocket *socket = script_websocket_find(
        bridge, (uint64_t) id);
    return socket != NULL && fetch_background_websocket_send(
               socket->id, bytes, length, binary)
        ? JS_TRUE : JS_FALSE;
}

static JSValue js_websocket_close(JSContext *context,
                                  JSValueConst this_value,
                                  int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    int64_t id = 0;
    int32_t code = 1000;
    size_t reason_length = 0;
    if (bridge == NULL || argc < 1)
        return JS_ThrowTypeError(context, "WebSocket close requires id");
    if (JS_ToInt64(context, &id, argv[0]) < 0
        || (argc > 1 && JS_ToInt32(context, &code, argv[1]) < 0))
        return JS_EXCEPTION;
    const char *reason = argc > 2
        ? JS_ToCStringLen(context, &reason_length, argv[2]) : NULL;
    if (argc > 2 && reason == NULL) return JS_EXCEPTION;
    ScriptWebSocket *socket = script_websocket_find(
        bridge, (uint64_t) id);
    bool closed = socket != NULL
        && code >= 0 && code <= UINT16_MAX
        && (reason == NULL || strlen(reason) == reason_length)
        && reason_length <= FETCH_WEBSOCKET_CLOSE_REASON_LIMIT
        && fetch_background_websocket_close(
            socket->id, (uint16_t) code, reason == NULL ? "" : reason);
    if (reason != NULL) JS_FreeCString(context, reason);
    return closed ? JS_TRUE : JS_FALSE;
}

void js_rt_websockets_destroy(DomBridge *bridge)
{
    if (bridge == NULL) return;
    for (size_t i = 0; i < SCRIPT_WEBSOCKET_LIMIT; i++) {
        ScriptWebSocket *socket = &bridge->websockets[i];
        if (socket->active)
            (void) fetch_background_websocket_cancel(socket->id);
        *socket = (ScriptWebSocket) {0};
    }
    bridge->websocket_count = 0;
    budget_free(bridge->budget, bridge->websocket_event_scratch);
    bridge->websocket_event_scratch = NULL;
}

size_t js_rt_websockets_abort(DomBridge *bridge)
{
    if (bridge == NULL) return 0;
    size_t aborted = 0;
    for (size_t i = 0; i < SCRIPT_WEBSOCKET_LIMIT; i++) {
        ScriptWebSocket *socket = &bridge->websockets[i];
        if (socket->active
            && fetch_background_websocket_abort(socket->id)) aborted++;
    }
    return aborted;
}

bool js_rt_websocket_deliver_event(
    ScriptRuntime *runtime, size_t slot, const FetchWebSocketEvent *event)
{
    if (runtime == NULL || event == NULL || slot >= SCRIPT_WEBSOCKET_LIMIT)
        return false;
    DomBridge *bridge = &runtime->bridge;
    ScriptWebSocket *socket = &bridge->websockets[slot];
    if (!socket->active || bridge->websocket_event_scratch == NULL
        || event->length > FETCH_WEBSOCKET_MESSAGE_LIMIT)
        return false;
    const char *kind = "close";
    if (event->kind == FETCH_WEBSOCKET_EVENT_OPEN) kind = "open";
    else if (event->kind == FETCH_WEBSOCKET_EVENT_MESSAGE_TEXT) kind = "text";
    else if (event->kind == FETCH_WEBSOCKET_EVENT_MESSAGE_BINARY) kind = "binary";
    else if (event->kind == FETCH_WEBSOCKET_EVENT_DRAIN) kind = "drain";
    JSValue payload = JS_UNDEFINED;
    if (event->kind == FETCH_WEBSOCKET_EVENT_MESSAGE_TEXT
        || event->kind == FETCH_WEBSOCKET_EVENT_MESSAGE_BINARY) {
        payload = JS_NewArrayBufferCopy(
            runtime->context, bridge->websocket_event_scratch, event->length);
    } else if (event->kind == FETCH_WEBSOCKET_EVENT_DRAIN) {
        payload = JS_NewInt64(runtime->context, (int64_t) event->sent_bytes);
    }
    if (JS_IsException(payload)) {
        js_rt_record_exception(runtime->context, &runtime->result);
        uint64_t id = socket->id;
        (void) fetch_background_websocket_cancel(id);
        *socket = (ScriptWebSocket) {0};
        if (bridge->websocket_count != 0) bridge->websocket_count--;
        if (bridge->result != NULL) {
            bridge->result->async_network_completed++;
            bridge->result->network_failures++;
        }
        /* A cancelled transport reports nothing more: tell the page here.
           If string allocation also OOMs, pass integer 0 as a zero-allocation
           close sentinel so JS still transitions the socket to CLOSED. */
        JSValue close_kind = JS_NewString(runtime->context, "close");
        if (JS_IsException(close_kind)) {
            JS_FreeValue(runtime->context, JS_GetException(runtime->context));
            close_kind = JS_NewInt32(runtime->context, 0);
        }
        JSValue empty_reason = JS_NewString(runtime->context, "");
        if (JS_IsException(empty_reason)) {
            JS_FreeValue(runtime->context, JS_GetException(runtime->context));
            empty_reason = JS_UNDEFINED;
        }
        JSValue closed[6] = {
            JS_NewInt64(runtime->context, (int64_t) id),
            close_kind, JS_UNDEFINED, empty_reason,
            JS_NewInt32(runtime->context, 1006), JS_FALSE
        };
        (void) js_rt_network_call_global(
            runtime, "__tilefinchDeliverWebSocket", 6, closed);
        for (size_t value = 0; value < 6; value++)
            JS_FreeValue(runtime->context, closed[value]);
        if (bridge->websocket_count == 0) {
            budget_free(bridge->budget, bridge->websocket_event_scratch);
            bridge->websocket_event_scratch = NULL;
        }
        return false;
    }
    JSValue kind_value = JS_NewString(runtime->context, kind);
    if (JS_IsException(kind_value)) {
        JS_FreeValue(runtime->context, JS_GetException(runtime->context));
        if (event->kind == FETCH_WEBSOCKET_EVENT_CLOSE)
            kind_value = JS_NewInt32(runtime->context, 0);
        else kind_value = JS_UNDEFINED;
    }
    JSValue detail_value = event->kind == FETCH_WEBSOCKET_EVENT_OPEN
        ? JS_NewString(runtime->context, event->protocol)
        : JS_NewStringLen(runtime->context, event->reason, event->reason_length);
    if (JS_IsException(detail_value)) {
        JS_FreeValue(runtime->context, JS_GetException(runtime->context));
        detail_value = JS_UNDEFINED;
    }
    JSValue arguments[6] = {
        JS_NewInt64(runtime->context, (int64_t) socket->id),
        kind_value,
        payload,
        detail_value,
        JS_NewInt32(runtime->context, (int32_t) event->close_code),
        JS_NewBool(runtime->context, event->was_clean)
    };
    if (event->kind == FETCH_WEBSOCKET_EVENT_CLOSE) {
        /* The transport already retired this ID. Release its bridge quota
           before onclose can open a replacement; never clear this slot again
           after author code may have reused it. Keep scratch until that code
           has finished, since the replacement may share it. */
        *socket = (ScriptWebSocket) {0};
        if (bridge->websocket_count != 0) bridge->websocket_count--;
        if (bridge->result != NULL) {
            bridge->result->async_network_completed++;
            if (!event->was_clean) bridge->result->network_failures++;
        }
    }
    bool delivered = js_rt_network_call_global(
        runtime, "__tilefinchDeliverWebSocket", 6, arguments);
    for (size_t value = 0; value < 6; value++)
        JS_FreeValue(runtime->context, arguments[value]);
    if (bridge->websocket_count == 0) {
        budget_free(bridge->budget, bridge->websocket_event_scratch);
        bridge->websocket_event_scratch = NULL;
    }
    return delivered;
}

bool js_rt_websockets_deliver(ScriptRuntime *runtime,
                              size_t completion_budget,
                              size_t *author_tasks)
{
    if (runtime == NULL || completion_budget == 0) return true;
    DomBridge *bridge = &runtime->bridge;
    size_t first = bridge->websocket_deliver_next % SCRIPT_WEBSOCKET_LIMIT;
    for (size_t step = 0; step < SCRIPT_WEBSOCKET_LIMIT; step++) {
        size_t i = (first + step) % SCRIPT_WEBSOCKET_LIMIT;
        ScriptWebSocket *socket = &bridge->websockets[i];
        if (!socket->active) continue;
        if (bridge->websocket_event_scratch == NULL) return false;
        FetchWebSocketEvent event;
        if (!fetch_background_websocket_take_event(
                socket->id, bridge->websocket_event_scratch,
                FETCH_WEBSOCKET_MESSAGE_LIMIT, &event)) continue;
        bridge->websocket_deliver_next = (i + 1u) % SCRIPT_WEBSOCKET_LIMIT;
        bool delivered = js_rt_websocket_deliver_event(runtime, i, &event);
        if (delivered && author_tasks != NULL) (*author_tasks)++;
        return delivered;
    }
    return true;
}

#ifndef TILEFINCH_LIBRARY
static bool multiplayer_document_allowed(const DomBridge *bridge)
{
    return bridge != NULL && bridge->document != NULL
        && bridge->allow_multiplayer
        && (bridge->host == NULL
            || bridge->host->document_scope == SCRIPT_DOCUMENT_SCOPE_TOP_LEVEL);
}

static JSValue js_multiplayer_start(JSContext *context,
                                    JSValueConst this_value,
                                    int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || argc < 3)
        return JS_ThrowTypeError(context, "multiplayer start requires mode, game and peer");
    size_t mode_length = 0, game_length = 0, peer_length = 0;
    size_t code_length = 0;
    const char *mode = JS_ToCStringLen(context, &mode_length, argv[0]);
    if (mode == NULL) return JS_EXCEPTION;
    const char *game = JS_ToCStringLen(context, &game_length, argv[1]);
    if (game == NULL) {
        JS_FreeCString(context, mode);
        return JS_EXCEPTION;
    }
    const char *peer = JS_ToCStringLen(context, &peer_length, argv[2]);
    if (peer == NULL) {
        JS_FreeCString(context, game);
        JS_FreeCString(context, mode);
        return JS_EXCEPTION;
    }
    const char *code = NULL;
    if (argc > 3 && !JS_IsUndefined(argv[3])) {
        code = JS_ToCStringLen(context, &code_length, argv[3]);
        if (code == NULL) {
            JS_FreeCString(context, peer);
            JS_FreeCString(context, game);
            JS_FreeCString(context, mode);
            return JS_EXCEPTION;
        }
    }
    TilefinchMultiplayerMode parsed_mode = 0;
    if (mode_length == 4u && memcmp(mode, "host", 4u) == 0)
        parsed_mode = TILEFINCH_MULTIPLAYER_MODE_HOST;
    else if (mode_length == 4u && memcmp(mode, "join", 4u) == 0)
        parsed_mode = TILEFINCH_MULTIPLAYER_MODE_JOIN;
    else if (mode_length == 8u && memcmp(mode, "discover", 8u) == 0)
        parsed_mode = TILEFINCH_MULTIPLAYER_MODE_DISCOVER;
    bool valid = parsed_mode != 0
        && multiplayer_document_allowed(bridge)
        && js_rt_bridge_user_activation_is_active(bridge)
        && !bridge->multiplayer.active
        && game_length <= TILEFINCH_MULTIPLAYER_GAME_ID_LIMIT
        && peer_length <= TILEFINCH_MULTIPLAYER_PEER_NAME_LIMIT
        && code_length <= TILEFINCH_MULTIPLAYER_INVITE_CODE_LIMIT
        && strlen(game) == game_length && strlen(peer) == peer_length
        && (code == NULL || strlen(code) == code_length);
    TilefinchMultiplayerRequest request = { .mode = parsed_mode };
    if (valid) {
        memcpy(request.game_id, game, game_length);
        request.game_id[game_length] = '\0';
        memcpy(request.peer_name, peer, peer_length);
        request.peer_name[peer_length] = '\0';
        if (code != NULL) {
            memcpy(request.invite_code, code, code_length);
            request.invite_code[code_length] = '\0';
        }
    }
    bool allocated_scratch = false;
    if (valid && bridge->multiplayer_event_scratch == NULL) {
        bridge->multiplayer_event_scratch = budget_malloc_category(
            bridge->budget, BUDGET_CATEGORY_JAVASCRIPT,
            TILEFINCH_MULTIPLAYER_MESSAGE_LIMIT);
        allocated_scratch = bridge->multiplayer_event_scratch != NULL;
        valid = allocated_scratch;
    }
    uint64_t id = valid
        ? tilefinch_multiplayer_open(bridge->budget, &request) : 0;
    if (id != 0) {
        bridge->multiplayer = (ScriptMultiplayer) {
            .active = true, .id = id
        };
        if (bridge->result != NULL) {
            bridge->result->network_requests++;
            bridge->result->async_network_queued++;
        }
    } else if (allocated_scratch) {
        budget_free(bridge->budget, bridge->multiplayer_event_scratch);
        bridge->multiplayer_event_scratch = NULL;
    }
    JS_FreeCString(context, mode);
    JS_FreeCString(context, game);
    JS_FreeCString(context, peer);
    if (code != NULL) JS_FreeCString(context, code);
    return JS_NewInt64(context, (int64_t) id);
}

static JSValue js_multiplayer_send(JSContext *context,
                                   JSValueConst this_value,
                                   int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    int64_t id = 0;
    size_t length = 0;
    if (bridge == NULL || argc < 3)
        return JS_ThrowTypeError(context, "multiplayer send requires id, data and binary flag");
    if (JS_ToInt64(context, &id, argv[0]) < 0) return JS_EXCEPTION;
    uint8_t *bytes = JS_GetArrayBuffer(context, &length, argv[1]);
    if (bytes == NULL) return JS_EXCEPTION;
    int binary = JS_ToBool(context, argv[2]);
    if (binary < 0) return JS_EXCEPTION;
    return bridge->multiplayer.active
        && bridge->multiplayer.id == (uint64_t) id
        && tilefinch_multiplayer_send(
               (uint64_t) id, bytes, length, binary != 0)
        ? JS_TRUE : JS_FALSE;
}

static JSValue js_multiplayer_accept(JSContext *context,
                                     JSValueConst this_value,
                                     int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    int64_t id = 0;
    uint32_t peer = 0;
    if (bridge == NULL || argc < 3)
        return JS_ThrowTypeError(context, "multiplayer accept requires id, peer and accepted flag");
    if (JS_ToInt64(context, &id, argv[0]) < 0
        || JS_ToUint32(context, &peer, argv[1]) < 0) return JS_EXCEPTION;
    int accepted = JS_ToBool(context, argv[2]);
    if (accepted < 0) return JS_EXCEPTION;
    return bridge->multiplayer.active
        && bridge->multiplayer.id == (uint64_t) id
        && tilefinch_multiplayer_accept(
               (uint64_t) id, peer, accepted != 0)
        ? JS_TRUE : JS_FALSE;
}

static JSValue js_multiplayer_add_remote_code(
    JSContext *context, JSValueConst this_value,
    int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    int64_t id = 0;
    size_t length = 0;
    if (bridge == NULL || argc < 2)
        return JS_ThrowTypeError(context, "multiplayer addRemoteCode requires id and code");
    if (JS_ToInt64(context, &id, argv[0]) < 0) return JS_EXCEPTION;
    const char *code = JS_ToCStringLen(context, &length, argv[1]);
    if (code == NULL) return JS_EXCEPTION;
    bool added = bridge->multiplayer.active
        && bridge->multiplayer.id == (uint64_t) id
        && length <= TILEFINCH_MULTIPLAYER_INVITE_CODE_LIMIT
        && strlen(code) == length
        && tilefinch_multiplayer_add_remote_code((uint64_t) id, code);
    JS_FreeCString(context, code);
    return added ? JS_TRUE : JS_FALSE;
}

static JSValue js_multiplayer_close(JSContext *context,
                                    JSValueConst this_value,
                                    int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    int64_t id = 0;
    int32_t code = 1000;
    size_t length = 0;
    if (bridge == NULL || argc < 1)
        return JS_ThrowTypeError(context, "multiplayer close requires id");
    if (JS_ToInt64(context, &id, argv[0]) < 0
        || (argc > 1 && JS_ToInt32(context, &code, argv[1]) < 0))
        return JS_EXCEPTION;
    const char *reason = argc > 2
        ? JS_ToCStringLen(context, &length, argv[2]) : NULL;
    if (argc > 2 && reason == NULL) return JS_EXCEPTION;
    bool closed = bridge->multiplayer.active
        && bridge->multiplayer.id == (uint64_t) id
        && code >= 0 && code <= UINT16_MAX && length <= 63u
        && (reason == NULL || strlen(reason) == length)
        && tilefinch_multiplayer_close(
               (uint64_t) id, (uint16_t) code,
               reason == NULL ? "" : reason);
    if (reason != NULL) JS_FreeCString(context, reason);
    return closed ? JS_TRUE : JS_FALSE;
}

void js_rt_multiplayer_destroy(DomBridge *bridge)
{
    if (bridge == NULL) return;
    if (bridge->multiplayer.active)
        (void) tilefinch_multiplayer_cancel(bridge->multiplayer.id);
    bridge->multiplayer = (ScriptMultiplayer) {0};
    budget_free(bridge->budget, bridge->multiplayer_event_scratch);
    bridge->multiplayer_event_scratch = NULL;
}

size_t js_rt_multiplayer_abort(DomBridge *bridge)
{
    if (bridge == NULL || !bridge->multiplayer.active) return 0;
    return tilefinch_multiplayer_close(
        bridge->multiplayer.id, 1001u, "navigation") ? 1u : 0u;
}

bool js_rt_multiplayer_deliver(ScriptRuntime *runtime,
                               size_t completion_budget,
                               size_t *author_tasks)
{
    if (runtime == NULL || completion_budget == 0) return true;
    DomBridge *bridge = &runtime->bridge;
    if (!bridge->multiplayer.active) return true;
    if (bridge->multiplayer_event_scratch == NULL) return false;
    TilefinchMultiplayerEvent event = {0};
    if (!tilefinch_multiplayer_take_event(
            bridge->multiplayer.id, bridge->multiplayer_event_scratch,
            TILEFINCH_MULTIPLAYER_MESSAGE_LIMIT, &event)) return true;
    const char *kind = "close";
    if (event.kind == TILEFINCH_MULTIPLAYER_EVENT_STATUS) kind = "status";
    else if (event.kind == TILEFINCH_MULTIPLAYER_EVENT_INVITE_CODE)
        kind = "invitecode";
    else if (event.kind == TILEFINCH_MULTIPLAYER_EVENT_DISCOVERED)
        kind = "discovered";
    else if (event.kind == TILEFINCH_MULTIPLAYER_EVENT_PEER_REQUEST)
        kind = "peerrequest";
    else if (event.kind == TILEFINCH_MULTIPLAYER_EVENT_OPEN) kind = "open";
    else if (event.kind == TILEFINCH_MULTIPLAYER_EVENT_MESSAGE)
        kind = event.binary ? "binary" : "text";
    else if (event.kind == TILEFINCH_MULTIPLAYER_EVENT_DRAIN) kind = "drain";
    JSValue payload = JS_UNDEFINED;
    if (event.kind == TILEFINCH_MULTIPLAYER_EVENT_MESSAGE) {
        payload = JS_NewArrayBufferCopy(
            runtime->context, bridge->multiplayer_event_scratch, event.length);
    } else if (event.kind == TILEFINCH_MULTIPLAYER_EVENT_DRAIN) {
        payload = JS_NewInt64(runtime->context, (int64_t) event.sent_bytes);
    }
    if (JS_IsException(payload)) {
        js_rt_record_exception(runtime->context, &runtime->result);
        return false;
    }
    JSValue arguments[9] = {
        JS_NewInt64(runtime->context, (int64_t) bridge->multiplayer.id),
        JS_NewString(runtime->context, kind), payload,
        JS_NewString(runtime->context, event.detail),
        JS_NewInt32(runtime->context, (int32_t) event.close_code),
        JS_NewBool(runtime->context, event.clean),
        JS_NewInt64(runtime->context, (int64_t) event.peer_identity),
        JS_NewString(runtime->context, event.invite_code),
        JS_NewString(runtime->context, event.peer_name)
    };
    if (event.kind == TILEFINCH_MULTIPLAYER_EVENT_CLOSE) {
        /* take_event has released registry ownership. Let a close handler
           acquire its successor, and never erase that new record afterward. */
        bridge->multiplayer = (ScriptMultiplayer) {0};
        if (bridge->result != NULL) {
            bridge->result->async_network_completed++;
            if (!event.clean) bridge->result->network_failures++;
        }
    }
    bool delivered = js_rt_network_call_global(
        runtime, "__tilefinchDeliverMultiplayer", 9, arguments);
    for (size_t at = 0; at < 9u; at++)
        JS_FreeValue(runtime->context, arguments[at]);
    if (!bridge->multiplayer.active) {
        budget_free(bridge->budget, bridge->multiplayer_event_scratch);
        bridge->multiplayer_event_scratch = NULL;
    }
    if (!delivered) return false;
    if (author_tasks != NULL) (*author_tasks)++;
    return true;
}
#endif

/* The realm's preflight decision count, after deciding completed
   preflights: the JavaScript FIFO resubmits parked requests when it moves.
   Read-only, so a page calling it cannot hide a decision from the FIFO. */
static JSValue js_cors_preflight_decisions(
    JSContext *context, JSValueConst this_value, int argc,
    JSValueConst *argv)
{
    (void) this_value;
    (void) argc;
    (void) argv;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL) return JS_NewUint32(context, 0u);
    js_rt_cors_preflights_settle(bridge);
    return JS_NewUint32(context, bridge->cors_preflight_decisions);
}

static JSValue js_fetch_cancel(JSContext *context, JSValueConst this_value,
                               int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || argc < 1)
        return JS_ThrowTypeError(context, "fetch cancel requires request id");
    int64_t request_id = 0;
    if (JS_ToInt64(context, &request_id, argv[0]) < 0) return JS_EXCEPTION;
    const char *reason = NULL;
    if (argc > 1 && !JS_IsUndefined(argv[1])) {
        reason = JS_ToCString(context, argv[1]);
        if (reason == NULL) return JS_EXCEPTION;
    }
    size_t tracked_index = bridge->async_fetch_count;
    for (size_t i = 0; request_id > 0
         && i < bridge->async_fetch_count; i++) {
        if (bridge->async_fetches[i].id == (uint64_t) request_id) {
            tracked_index = i;
            break;
        }
    }
    bool tracked = tracked_index < bridge->async_fetch_count;
    bool marked_cancelled = tracked && bridge->fetch_scheduler != NULL
        && fetch_scheduler_cancel(bridge->fetch_scheduler,
                                  (uint64_t) request_id, reason);
    /* A transport can become complete between its last pump and an Abort.
       In that state cancel() correctly returns false, but the web request has
       not observed completion yet. Abort still wins: discard the result in
       place while ScriptAsyncFetch identifies it as outstanding. */
    bool discarded = tracked && bridge->fetch_scheduler != NULL
        && fetch_scheduler_discard(
            bridge->fetch_scheduler, (uint64_t) request_id);
    bool cancelled = marked_cancelled || discarded;
    if (discarded) js_rt_async_fetch_retire(bridge, tracked_index, NULL);
    if (cancelled) {
        /* Cancellation marks a scheduler item complete, but the bounded
           native slot is not reusable until the result is taken.  Drain it
           here so the logical FIFO may launch its next request immediately
           instead of waiting for an unrelated transport completion. */
        if (bridge->result != NULL) {
            bridge->result->async_network_cancelled++;
            if (reason != NULL && strstr(reason, "timed out") != NULL) {
                bridge->result->async_network_timed_out++;
            }
        }
    }
    if (reason != NULL) JS_FreeCString(context, reason);
    return JS_NewBool(context, cancelled);
}

/* __tilefinchFetchPull(id): the page reads a body still arriving; delivery
   hands over what there is, or the next bytes that come. */
static JSValue js_fetch_pull(JSContext *context, JSValueConst this_value,
                             int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || argc < 1)
        return JS_ThrowTypeError(context, "fetch pull requires request id");
    int64_t id = 0;
    if (JS_ToInt64(context, &id, argv[0]) < 0) return JS_EXCEPTION;
    for (size_t i = 0; i < bridge->async_fetch_count; i++)
        if (bridge->async_fetches[i].id == (uint64_t) id)
            bridge->async_fetches[i].body_wanted = true;
    return JS_UNDEFINED;
}

static bool dynamic_source_body_usable(const BrowserSharedBody *body,
                                       size_t length)
{
    return body != NULL && body->data != NULL && body->length == length
        && budget_usable_size(body->data) > length
        && body->data[length] == 0;
}

char *js_rt_dynamic_copy_text(Budget *budget, const char *text)
{
    if (budget == NULL || text == NULL) return NULL;
    size_t length = strlen(text);
    if (length == SIZE_MAX) return NULL;
    char *copy = budget_malloc(budget, length + 1);
    if (copy != NULL) memcpy(copy, text, length + 1);
    return copy;
}

static void dynamic_module_policy_assign(
    ScriptDynamicTask *task, const char *response_policy)
{
    if (task == NULL) return;
    uint8_t response = js_rt_runtime_module_referrer_policy_code(response_policy);
    task->effective_referrer_policy = response_policy != NULL
        && response_policy[0] != '\0' && response != UINT8_MAX
            ? response : task->incoming_referrer_policy;
}

static void dynamic_cache_store(BrowserSession *session, const char *url,
                                FetchResult *fetched,
                                const TilefinchRequestContext *context,
                                const TilefinchResourceGrant *grant)
{
    if (session == NULL || url == NULL || fetched == NULL
        || fetched->length == 0) return;
    char cache_control[256], vary[128];
    script_cache_response_policy(fetched, cache_control, vary);
    if (fetch_result_share_body(fetched)) {
        (void) browser_session_cache_put_http_shared_resource(
            session, url, fetched->shared_body, fetched->etag,
            fetched->last_modified, fetched->content_type,
            cache_control, vary, js_rt_monotonic_time_ns(), context, grant);
    }
}

static void dynamic_cache_revalidate(BrowserSession *session,
                                     const char *url,
                                     const FetchResult *fetched,
                                     const TilefinchRequestContext *context,
                                     const TilefinchResourceGrant *grant)
{
    if (session == NULL || url == NULL || fetched == NULL) return;
    char cache_control[256], vary[128];
    script_cache_response_policy(fetched, cache_control, vary);
    (void) browser_session_cache_revalidate_resource(
        session, url, cache_control, vary, js_rt_monotonic_time_ns(),
        context, grant);
}

/* A script-inserted element: its nonce or integrity may satisfy a policy,
   and 'strict-dynamic' admits it without either. The integrity is the
   prepared copy that dynamic_task_take_source verifies the bytes against,
   never the live attribute. Grants are per-policy bits, so the nonce and
   integrity grants combine by OR. */
static uint8_t dynamic_script_csp_grant(const DomBridge *bridge,
                                        const ScriptDynamicTask *task)
{
    if (bridge == NULL || task == NULL || bridge->document == NULL) return 0;
    const TilefinchContentSecurityPolicy *csp =
        &bridge->document->content_security_policy;
    return (uint8_t) (tilefinch_csp_element_descendant_grant(
                          csp, task->node, false)
        | tilefinch_csp_request_grant(
              csp, TILEFINCH_DESTINATION_SCRIPT, NULL, 0, task->integrity,
              task->integrity_length, false));
}

static TilefinchRequestContext dynamic_script_request_context(
    const DomBridge *bridge, const ScriptDynamicTask *task)
{
    return (TilefinchRequestContext) {
        .target_url = task == NULL ? NULL : task->request_url,
        .initiator_url = bridge == NULL ? NULL : bridge->document_url,
        .top_level_url = bridge == NULL ? NULL : bridge->top_level_url,
        .method = "GET",
        .mode = task == NULL ? TILEFINCH_REQUEST_MODE_NO_CORS : task->mode,
        .credentials = task == NULL ? TILEFINCH_CREDENTIALS_OMIT
                                    : task->credentials,
        .destination = TILEFINCH_DESTINATION_SCRIPT,
        .initiator_opaque = bridge != NULL && bridge->opaque_origin,
        .csp_grant = dynamic_script_csp_grant(bridge, task)
    };
}

static void dynamic_task_cancel_request(DomBridge *bridge,
                                        ScriptDynamicTask *task)
{
    if (bridge == NULL || task == NULL || task->request_id == 0
        || bridge->fetch_scheduler == NULL) return;
    fetch_scheduler_release_request(bridge->fetch_scheduler, &task->request_id,
        "dynamic script no longer active");
}

/* The page's network was taken (script_runtime_requeue_dynamic_scripts):
   cancel each in-flight dynamic script request without settling its task.
   The element neither loads nor errors; it waits as on a slow network and
   starts again, in its original order, once admission resumes. Everything
   the start derived from the request or a cache entry is undone so the
   restart re-derives it. */
size_t js_rt_dynamic_requeue_fetching(DomBridge *bridge)
{
    if (bridge == NULL) return 0;
    size_t requeued = 0;
    for (size_t i = 0; i < bridge->dynamic_capacity; i++) {
        ScriptDynamicTask *task = js_rt_dynamic_slot(bridge, i);
        if (!task->active || task->state != SCRIPT_DYNAMIC_FETCHING
            || task->request_id == 0) continue;
        dynamic_task_cancel_request(bridge, task);
        js_rt_bridge_script_quota_abort(bridge, &task->quota_reservation);
        browser_shared_body_release(task->stale_body);
        task->stale_body = NULL;
        task->stale_module_validated = false;
        task->stale_resource_grant_valid = false;
        budget_free(bridge->budget, task->response_url);
        task->response_url = NULL;
        budget_free(bridge->budget, task->resource_timing_content_type);
        task->resource_timing_content_type = NULL;
        task->resource_timing.content_type = NULL;
        if (task->module)
            task->effective_referrer_policy = task->incoming_referrer_policy;
        if (bridge->result != NULL) {
            if (bridge->result->dynamic_scripts_started != 0)
                bridge->result->dynamic_scripts_started--;
            if (bridge->result->network_requests != 0)
                bridge->result->network_requests--;
        }
        task->state = SCRIPT_DYNAMIC_QUEUED;
        requeued++;
    }
    return requeued;
}

void js_rt_dynamic_task_clear(DomBridge *bridge, ScriptDynamicTask *task,
                        bool cancelled, bool cancel_request)
{
    if (bridge == NULL || task == NULL || !task->active) return;
    if (cancel_request) dynamic_task_cancel_request(bridge, task);
    js_rt_bridge_script_quota_abort(bridge, &task->quota_reservation);
    if (task->source_length <= bridge->dynamic_script_bytes) {
        bridge->dynamic_script_bytes -= task->source_length;
    } else {
        bridge->dynamic_script_bytes = 0;
    }
    browser_shared_body_release(task->source_body);
    browser_shared_body_release(task->stale_body);
    script_resource_loader_plan_destroy(&task->resource_loader_plan);
    budget_free(bridge->budget, task->resource_loader_source);
    budget_free(bridge->budget, task->request_url);
    budget_free(bridge->budget, task->response_url);
    budget_free(bridge->budget, task->resource_timing_content_type);
    budget_free(bridge->budget, task->integrity);
    bridge_release_native_node_pin(bridge, task->node_handle);
    if (bridge->dynamic_script_count != 0) {
        bridge->dynamic_script_count--;
    }
    if (cancelled && bridge->result != NULL) {
        js_rt_saturating_add_size(&bridge->result->dynamic_scripts_cancelled, 1);
    }
    memset(task, 0, sizeof(*task));
}

/* Subresource Integrity for a script-inserted script, exactly as for a
   parser-inserted one (script_evaluate_external_node): every body, from the
   network, a 304 or a fresh cache entry, passes here before it can run. A
   classic no-CORS script with integrity must be same-origin, by request
   and by response, or its integrity check would be an oracle on
   cross-origin bytes. A data: URL holds its own bytes and counts as
   same-origin. */
static bool dynamic_task_integrity_allows(const DomBridge *bridge,
                                          const ScriptDynamicTask *task,
                                          const BrowserSharedBody *body,
                                          size_t length)
{
    if (task->integrity == NULL || task->integrity_length == 0) return true;
    const char *response_url = task->response_url == NULL
        ? task->request_url : task->response_url;
    bool data_url = task->request_url != NULL
        && strncasecmp(task->request_url, "data:", 5) == 0;
    if (task->mode != TILEFINCH_REQUEST_MODE_CORS && !data_url
        && (bridge->opaque_origin || task->request_url == NULL
            || !tilefinch_url_same_origin(
                   bridge->document_url, task->request_url)
            || !tilefinch_url_same_origin(
                   task->request_url, response_url))) return false;
    if (length != 0 && (body == NULL || body->data == NULL)) return false;
    TilefinchIntegrityResult result = tilefinch_resource_integrity_verify(
        task->integrity, task->integrity_length,
        length == 0 ? (const uint8_t *) "" : body->data, length);
    return result != TILEFINCH_INTEGRITY_MISMATCH
        && result != TILEFINCH_INTEGRITY_INVALID;
}

static bool dynamic_task_take_source(DomBridge *bridge,
                                     ScriptDynamicTask *task,
                                     BrowserSharedBody *body,
                                     size_t length)
{
    if (bridge == NULL || task == NULL
        || (length != 0 && !dynamic_source_body_usable(body, length))) {
        if (bridge != NULL && task != NULL) {
            js_rt_bridge_script_quota_abort(bridge, &task->quota_reservation);
        }
        browser_shared_body_release(body);
        return false;
    }
    if (!dynamic_task_integrity_allows(bridge, task, body, length)) {
        js_rt_bridge_script_quota_abort(bridge, &task->quota_reservation);
        if (bridge->result != NULL) {
            js_rt_saturating_add_size(
                &bridge->result->dynamic_scripts_integrity_rejected, 1);
        }
        browser_shared_body_release(body);
        return false;
    }
    bool segmented = false;
    /* A large resource-loader aggregate compiles one registration at a
       time: compiling Wikipedia's 1.1 MiB load.php response whole peaks at
       about nine times its source and exhausted the realm. */
    if (!task->module
        && (length > SCRIPT_ADMISSION_LEGACY_UNIT_BYTES
            || length > bridge->maximum_script_file_bytes)
        && dynamic_source_body_usable(body, length)) {
        segmented = script_resource_loader_plan_create(
            bridge->budget, (const char *) body->data, length,
            &task->resource_loader_plan)
            && task->resource_loader_plan.largest_statement_bytes
                   <= bridge->maximum_script_file_bytes
            && task->resource_loader_plan.largest_statement_bytes < SIZE_MAX;
        if (segmented) {
            task->resource_loader_source_capacity =
                task->resource_loader_plan.largest_statement_bytes + 1;
            task->resource_loader_source = budget_malloc_category(
                bridge->budget, BUDGET_CATEGORY_JAVASCRIPT,
                task->resource_loader_source_capacity);
            segmented = task->resource_loader_source != NULL;
        }
        if (!segmented) {
            script_resource_loader_plan_destroy(
                &task->resource_loader_plan);
            budget_free(bridge->budget, task->resource_loader_source);
            task->resource_loader_source = NULL;
            task->resource_loader_source_capacity = 0;
        }
    }
    if ((length > bridge->maximum_script_file_bytes && !segmented)
        || (length > task->quota_reservation.reserved_bytes
            && !js_rt_bridge_script_quota_expand(
                   bridge, &task->quota_reservation, length))
        || !js_rt_bridge_script_quota_commit(
               bridge, &task->quota_reservation, length)) {
        js_rt_bridge_script_quota_abort(bridge, &task->quota_reservation);
        if (bridge->result != NULL) {
            js_rt_saturating_add_size(
                &bridge->result->dynamic_scripts_quota_rejected, 1);
        }
        if (length > bridge->maximum_script_file_bytes && !segmented)
            script_runtime_note_oversized_script(bridge->host, length);
        browser_shared_body_release(body);
        return false;
    }
    task->source_body = body;
    task->source_length = length;
    bridge->dynamic_script_bytes += length;
    if (bridge->result != NULL) {
        js_rt_saturating_add_size(&bridge->result->dynamic_script_bytes, length);
    }
    return true;
}

/* The response bound of a dynamic script request: the realm's remaining
   source total (a classic response may prove to be a segmentable loader
   aggregate larger than one file, so it is not cut at the file size; the
   file size is enforced when the body arrives), and no more than the page
   Budget can stage while keeping the presentation reserve. Zero when the
   source total is spent or memory cannot stage even a small script. */
size_t js_rt_dynamic_response_bound(DomBridge *bridge, bool reclaim_responses)
{
    if (bridge == NULL) return 0;
    js_rt_bridge_script_bytes_admit(bridge, bridge->maximum_script_file_bytes);
    size_t used = bridge->script_quota_bytes;
    if (bridge->script_quota_reserved_bytes > SIZE_MAX - used) return 0;
    used += bridge->script_quota_reserved_bytes;
    if (used >= bridge->maximum_script_bytes) return 0;
    size_t bound = bridge->maximum_script_bytes - used;
    if (bridge->budget != NULL) {
        /* Reclaim optional bytecode storage before cutting a response short. */
        size_t affordable = script_admission_affordable_bytes(
            bridge->budget, SCRIPT_DYNAMIC_MINIMUM_RESPONSE_BYTES, true);
        /* Compiler admission collects after the body arrives, too late to
           rescue a response truncated by this staging limit. When room for
           a bounded compilation unit is scarce, reclaim paced JS garbage
           and empty pool pages before fixing the transport's byte ceiling.
           Keep the presentation reserve and source quotas unchanged. HTTP
           eviction below additionally requires the caller's ownership grant. */
        size_t staging_target = 512u * 1024u;
        if (staging_target > bridge->maximum_script_file_bytes)
            staging_target = bridge->maximum_script_file_bytes;
        if (staging_target > bound) staging_target = bound;
        if (affordable < staging_target && bridge->host != NULL
            && js_rt_gc_due(bridge->host)) {
            (void) script_runtime_collect_and_trim(bridge->host);
            affordable = script_admission_affordable_bytes(
                bridge->budget, SCRIPT_DYNAMIC_MINIMUM_RESPONSE_BYTES, false);
        }
        /* A cache miss owns no borrowed response metadata. At that boundary
           optional HTTP bodies may give way too; collecting JS alone cannot
           release them. Stale/fresh cache users must retain their metadata
           first, so callers explicitly opt in only without a borrowed entry. */
        if (affordable < staging_target && reclaim_responses
            && bridge->session != NULL
            && bridge->session->budget == bridge->budget) {
            size_t needed = SCRIPT_ADMISSION_PRESENTATION_RESERVE_BYTES
                + staging_target;
            size_t available = budget_remaining(bridge->budget);
            if (available < needed)
                (void) browser_session_cache_reclaim(
                    bridge->session, needed - available);
            affordable = script_admission_affordable_bytes(
                bridge->budget, SCRIPT_DYNAMIC_MINIMUM_RESPONSE_BYTES, false);
        }
        /* The emergency floor may consume part of the presentation reserve,
           but never promise more source staging than the actual free bytes.
           Transport and compilation still admit their own allocations. */
        size_t available = budget_remaining(bridge->budget);
        if (affordable > available) affordable = available;
        if (bound > affordable) bound = affordable;
    }
    return bound;
}

static void preloaded_script_clear(DomBridge *bridge,
                                   ScriptPreloadedScript *entry)
{
    if (entry->state == SCRIPT_PRELOADED_SCRIPT_READY)
        bridge->preloaded_script_bytes =
            bridge->preloaded_script_bytes > entry->length
            ? bridge->preloaded_script_bytes - entry->length : 0;
    budget_free(bridge->budget, entry->url);
    budget_free(bridge->budget, entry->integrity);
    budget_free(bridge->budget, entry->response_url);
    browser_shared_body_release(entry->body);
    memset(entry, 0, sizeof(*entry));
}

/* Only a last owner returns the body to the budget. Use the same rule
   when deciding whether an allocation can succeed as when reclaiming. */
static size_t preload_owned_bytes(const ScriptPreloadedScript *entry)
{
    return entry->body != NULL && entry->body->references == 1u
        ? entry->length : 0;
}

size_t js_rt_preloaded_reclaimable(const DomBridge *bridge)
{
    size_t total = 0;
    if (bridge->preloaded_script_bytes == 0) return 0;
    for (size_t i = 0; i < SCRIPT_PRELOADED_SCRIPT_LIMIT; i++)
        total += preload_owned_bytes(&bridge->preloaded_scripts[i]);
    return total;
}

/* A consumer takes both allocations. Clearing the key also retires the
   charge, whether the consumer is the parser or a dynamic task. */
static BrowserSharedBody *preloaded_script_take(DomBridge *bridge,
    ScriptPreloadedScript *entry, char **response_url)
{
    BrowserSharedBody *body = entry->body;
    *response_url = entry->response_url;
    entry->body = NULL;
    entry->response_url = NULL;
    preloaded_script_clear(bridge, entry);
    return body;
}

/* An unconsumed entry dropped (pressure, the unused window). */
static size_t preloaded_script_release(DomBridge *bridge,
                                       ScriptPreloadedScript *entry)
{
    size_t freed = preload_owned_bytes(entry);
    if (bridge->result != NULL) {
        js_rt_saturating_add_size(
            &bridge->result->preloaded_scripts_released, 1);
        js_rt_saturating_add_size(
            &bridge->result->preloaded_scripts_released_bytes, entry->length);
    }
    preloaded_script_clear(bridge, entry);
    return freed;
}

/* A pending entry's request, cancelled and released without allocating. */
static void preloaded_script_cancel_request(DomBridge *bridge,
                                            ScriptPreloadedScript *entry,
                                            const char *reason)
{
    if (entry->state == SCRIPT_PRELOADED_SCRIPT_PENDING
        && entry->scheduler != NULL && entry->request_id != 0) {
        fetch_scheduler_release_request(entry->scheduler, &entry->request_id,
            reason);
    }
    preloaded_script_clear(bridge, entry);
}

void js_rt_preloaded_scripts_destroy(DomBridge *bridge)
{
    /* A pending request stays with its scheduler, which the page destroys
       after the realm (script_runtime_cancel_preload_requests covers a
       realm retired while the page lives on). */
    for (size_t i = 0; i < SCRIPT_PRELOADED_SCRIPT_LIMIT; i++)
        preloaded_script_clear(bridge, &bridge->preloaded_scripts[i]);
}

void script_runtime_cancel_preload_requests(ScriptRuntime *runtime)
{
    if (runtime == NULL) return;
    DomBridge *bridge = &runtime->bridge;
    for (size_t i = 0; i < SCRIPT_PRELOADED_SCRIPT_LIMIT; i++) {
        ScriptPreloadedScript *entry = &bridge->preloaded_scripts[i];
        if (entry->state == SCRIPT_PRELOADED_SCRIPT_PENDING)
            preloaded_script_cancel_request(bridge, entry,
                                            "page scripts retired");
    }
}

/* The entry with this preload key, in any state. A module entry is only
   ever a module fetch's: a classic script never consumes a modulepreload. */
static ScriptPreloadedScript *preloaded_script_find(
    DomBridge *bridge, const char *url, TilefinchRequestMode mode,
    TilefinchCredentialsMode credentials, bool module)
{
    if (url == NULL) return NULL;
    for (size_t i = 0; i < SCRIPT_PRELOADED_SCRIPT_LIMIT; i++) {
        ScriptPreloadedScript *entry = &bridge->preloaded_scripts[i];
        if (entry->state != SCRIPT_PRELOADED_SCRIPT_EMPTY
            && entry->mode == mode && entry->credentials == credentials
            && entry->module == module
            && strcmp(entry->url, url) == 0) return entry;
    }
    return NULL;
}

/* Whether every CSP policy the document has now existed when the entry's
   request was made (one a later <meta> added never checked it). */
static bool preloaded_policies_current(const DomBridge *bridge,
                                       const ScriptPreloadedScript *entry)
{
    return bridge->document == NULL
        || bridge->document->content_security_policy.policy_count
               <= entry->csp_policies;
}

/* HTML's "consume a preloaded resource": the entry whose preload key (URL,
   destination "script", mode, credentials mode) matches the request's,
   provided the request has no integrity metadata or the same metadata as
   the preload (compared as written, which is never looser than the
   standard's comparison of the parsed metadata). An entry whose integrity
   differs stays for another consumer. None made before a policy the
   document now has is one. */
static ScriptPreloadedScript *preloaded_script_match(
    DomBridge *bridge, const char *url, TilefinchRequestMode mode,
    TilefinchCredentialsMode credentials, const char *integrity,
    size_t integrity_length)
{
    ScriptPreloadedScript *entry =
        preloaded_script_find(bridge, url, mode, credentials, false);
    if (entry != NULL && !preloaded_policies_current(bridge, entry))
        return NULL;
    if (entry == NULL || integrity == NULL || integrity_length == 0)
        return entry;
    if (entry->integrity == NULL
        || strlen(entry->integrity) != integrity_length
        || memcmp(entry->integrity, integrity, integrity_length) != 0)
        return NULL;
    return entry;
}

/* A free slot for a new key, or NULL (full, or the key is present: HTML
   keeps one entry per key). */
static ScriptPreloadedScript *preloaded_script_slot(
    DomBridge *bridge, const char *url, TilefinchRequestMode mode,
    TilefinchCredentialsMode credentials, bool module)
{
    if (preloaded_script_find(bridge, url, mode, credentials, module) != NULL)
        return NULL;
    for (size_t i = 0; i < SCRIPT_PRELOADED_SCRIPT_LIMIT; i++) {
        if (bridge->preloaded_scripts[i].state
            == SCRIPT_PRELOADED_SCRIPT_EMPTY)
            return &bridge->preloaded_scripts[i];
    }
    return NULL;
}

/* Copies the key into *entry, which is not in the map yet. */
static bool preloaded_script_copy_key(DomBridge *bridge,
                                      ScriptPreloadedScript *entry,
                                      const char *url,
                                      const char *integrity)
{
    entry->url = js_rt_dynamic_copy_text(bridge->budget, url);
    entry->integrity = integrity == NULL || integrity[0] == '\0'
        ? NULL : js_rt_dynamic_copy_text(bridge->budget, integrity);
    return entry->url != NULL
        && (integrity == NULL || integrity[0] == '\0'
            || entry->integrity != NULL);
}

/* Fetch's integrity check of the preload's own request: a response that
   fails the link's integrity metadata is a network error. As for a
   script (dynamic_task_integrity_allows), a no-cors response passes only
   when it is same-origin all the way. */
static bool preloaded_script_integrity_passes(
    const DomBridge *bridge, const ScriptPreloadedScript *entry,
    const BrowserSharedBody *body, size_t length, const char *response_url)
{
    if (entry->integrity == NULL) return true;
    if (entry->mode != TILEFINCH_REQUEST_MODE_CORS
        && (bridge->opaque_origin || bridge->document_url == NULL
            || !tilefinch_url_same_origin(bridge->document_url, entry->url)
            || !tilefinch_url_same_origin(
                   entry->url,
                   response_url == NULL ? entry->url : response_url)))
        return false;
    if (length != 0 && (body == NULL || body->data == NULL)) return false;
    TilefinchIntegrityResult result = tilefinch_resource_integrity_verify(
        entry->integrity, strlen(entry->integrity),
        length == 0 ? (const uint8_t *) "" : body->data, length);
    return result != TILEFINCH_INTEGRITY_MISMATCH
        && result != TILEFINCH_INTEGRITY_INVALID;
}

/* Makes entry READY with the response, within the byte bound. The copy
   comes first: an allocation can reach the reclaim hooks, which release
   READY entries. A response that fails the preload's integrity becomes a
   READY network error that holds nothing. */
static bool preloaded_script_fill(DomBridge *bridge,
                                  ScriptPreloadedScript *entry,
                                  BrowserSharedBody *body, size_t length,
                                  const char *response_url,
                                  const char *content_type)
{
    if (!preloaded_script_integrity_passes(bridge, entry, body, length,
                                           response_url)) {
        budget_free(bridge->budget, entry->response_url);
        entry->response_url = NULL;
        entry->body = NULL;
        entry->length = 0;
        entry->content_type[0] = '\0';
        entry->scheduler = NULL;
        entry->request_id = 0;
        entry->network_error = true;
        entry->state = SCRIPT_PRELOADED_SCRIPT_READY;
        return true;
    }
    bool own_url = response_url == NULL
        || strcmp(response_url, entry->url) == 0;
    char *response_copy = own_url
        ? NULL : js_rt_dynamic_copy_text(bridge->budget, response_url);
    if (!own_url && response_copy == NULL) return false;
    if (length > SCRIPT_PRELOADED_SCRIPT_BYTE_LIMIT
        || bridge->preloaded_script_bytes
               > SCRIPT_PRELOADED_SCRIPT_BYTE_LIMIT - length) {
        budget_free(bridge->budget, response_copy);
        if (bridge->result != NULL) {
            js_rt_saturating_add_size(
                &bridge->result->preloaded_scripts_released, 1);
            js_rt_saturating_add_size(
                &bridge->result->preloaded_scripts_released_bytes, length);
        }
        return false;
    }
    budget_free(bridge->budget, entry->response_url);
    entry->response_url = response_copy;
    entry->body = browser_shared_body_retain(body);
    entry->length = length;
    snprintf(entry->content_type, sizeof(entry->content_type), "%s",
             content_type == NULL ? "" : content_type);
    entry->scheduler = NULL;
    entry->request_id = 0;
    entry->state = SCRIPT_PRELOADED_SCRIPT_READY;
    bridge->preloaded_script_bytes += length;
    return true;
}

bool script_runtime_offer_preloaded_script(
    ScriptRuntime *runtime, const char *url, TilefinchRequestMode mode,
    TilefinchCredentialsMode credentials, const char *integrity,
    BrowserSharedBody *body, size_t length, const char *response_url,
    const char *content_type, uint8_t csp_policies)
{
    /* Only a body the consumer can compile in place (NUL-terminated)
       becomes an entry; anything else is left to the consumer's fetch. */
    if (runtime == NULL || url == NULL
        || (length != 0 && !dynamic_source_body_usable(body, length)))
        return false;
    DomBridge *bridge = &runtime->bridge;
    ScriptPreloadedScript entry = {
        .mode = mode, .credentials = credentials,
        .csp_policies = csp_policies
    };
    if (preloaded_script_slot(bridge, url, mode, credentials, false) == NULL
        || !preloaded_script_copy_key(bridge, &entry, url, integrity)
        || !preloaded_script_fill(bridge, &entry, body, length,
                                  response_url, content_type)) {
        entry.state = SCRIPT_PRELOADED_SCRIPT_EMPTY;
        preloaded_script_clear(bridge, &entry);
        return false;
    }
    /* The copies may have run the reclaim hooks; look again. */
    ScriptPreloadedScript *slot =
        preloaded_script_slot(bridge, url, mode, credentials, false);
    if (slot == NULL) {
        preloaded_script_clear(bridge, &entry);
        return false;
    }
    *slot = entry;
    return true;
}

/* A completed preload's response, authorized for a classic script (or,
   module, a module script: strict JavaScript MIME). */
static bool preloaded_response_accept(
    DomBridge *bridge, const char *url, TilefinchRequestMode mode,
    TilefinchCredentialsMode credentials, uint8_t csp_grant, bool module,
    FetchResult *result)
{
    if (result->status_code < 200 || result->status_code >= 300
        || (result->length != 0 && !fetch_result_share_body(result)))
        return false;
    TilefinchRequestContext context = {
        .target_url = url,
        .initiator_url = bridge->document_url,
        .top_level_url = bridge->top_level_url,
        .method = "GET",
        .mode = mode,
        .credentials = credentials,
        .destination = TILEFINCH_DESTINATION_SCRIPT,
        .csp_grant = csp_grant,
        .initiator_opaque = bridge->opaque_origin
    };
    TilefinchResourceGrant grant = {0};
    return fetch_resource_grant_create(
        result, &context, mode == TILEFINCH_REQUEST_MODE_CORS,
        script_module_mime_type_allowed(result->content_type), module,
        &grant, NULL);
}

static bool preloaded_script_adopt(
    DomBridge *bridge, FetchScheduler *scheduler, uint64_t request_id,
    const char *url, TilefinchRequestMode mode,
    TilefinchCredentialsMode credentials, uint8_t csp_grant,
    uint8_t csp_policies, const char *integrity, bool module)
{
    if (scheduler == NULL || request_id == 0 || url == NULL) return false;
    ScriptPreloadedScript entry = {
        .mode = mode, .credentials = credentials, .module = module,
        .csp_policies = csp_policies
    };
    if (preloaded_script_slot(bridge, url, mode, credentials, module) == NULL
        || !preloaded_script_copy_key(bridge, &entry, url, integrity)) {
        preloaded_script_clear(bridge, &entry);
        return false;
    }
    ScriptPreloadedScript *slot =
        preloaded_script_slot(bridge, url, mode, credentials, module);
    if (slot == NULL) {
        preloaded_script_clear(bridge, &entry);
        return false;
    }
    entry.state = SCRIPT_PRELOADED_SCRIPT_PENDING;
    entry.scheduler = scheduler;
    entry.request_id = request_id;
    entry.csp_grant = csp_grant;
    *slot = entry;
    if (bridge->result != NULL)
        js_rt_saturating_add_size(
            &bridge->result->preloaded_scripts_adopted, 1);
    return true;
}

bool script_runtime_adopt_preload_request(
    ScriptRuntime *runtime, FetchScheduler *scheduler, uint64_t request_id,
    const char *url, TilefinchRequestMode mode,
    TilefinchCredentialsMode credentials, uint8_t csp_grant,
    uint8_t csp_policies, const char *integrity)
{
    return runtime != NULL && preloaded_script_adopt(
        &runtime->bridge, scheduler, request_id, url, mode, credentials,
        csp_grant, csp_policies, integrity, false);
}

bool script_runtime_adopt_module_preload_request(
    ScriptRuntime *runtime, FetchScheduler *scheduler, uint64_t request_id,
    const char *url, TilefinchCredentialsMode credentials, uint8_t csp_grant,
    uint8_t csp_policies, const char *integrity, const char *initiator_url,
    const char *top_level_url)
{
    if (runtime == NULL) return false;
    DomBridge *bridge = &runtime->bridge;
    /* The request's initiator origin and top-level URL are what its
       cookies, Sec-Fetch-Site and module cache provenance were made for;
       pushState or a fragment may since have changed the document's URL
       within its origin. */
    return !bridge->opaque_origin && bridge->document_url != NULL
        && bridge->top_level_url != NULL && initiator_url != NULL
        && top_level_url != NULL
        && tilefinch_url_same_origin(bridge->document_url, initiator_url)
        && strcmp(bridge->top_level_url, top_level_url) == 0
        && preloaded_script_adopt(
               bridge, scheduler, request_id, url,
               TILEFINCH_REQUEST_MODE_CORS, credentials, csp_grant,
               csp_policies, integrity, true);
}

/* Whether a preload's request, whose redirects its CSP grant admitted,
   is one the consumer's grant would have made: every policy whose nonce
   or integrity the preload matched (and which then admitted any redirect)
   the consumer matched too. The parser-inserted flag need not agree (HTML
   fetches a modulepreload as not parser-inserted): a parser-inserted
   consumer that passed its own URL check under a 'strict-dynamic' policy
   matched that policy's nonce or hash, and under any other policy the
   flag changes nothing. */
static bool preloaded_csp_grant_within(uint8_t preload, uint8_t consumer)
{
    uint8_t policies = (uint8_t) ~TILEFINCH_CSP_GRANT_PARSER_INSERTED;
    return (preload & policies & (uint8_t) ~consumer) == 0;
}

/* The module entry a module fetch with this key, integrity metadata and
   CSP grant uses. The preload's request carried its own redirect-time CSP
   grant, and its integrity metadata is checked on the response only when
   it is the fetch's own: any other fetch goes to the network. */
static ScriptPreloadedScript *preloaded_module_entry(
    DomBridge *bridge, const char *url, TilefinchCredentialsMode credentials,
    const char *integrity, size_t integrity_length, uint8_t csp_grant)
{
    ScriptPreloadedScript *entry = preloaded_script_find(
        bridge, url, TILEFINCH_REQUEST_MODE_CORS, credentials, true);
    if (integrity == NULL) integrity_length = 0;
    size_t preload_integrity_length = entry == NULL
        || entry->integrity == NULL ? 0 : strlen(entry->integrity);
    return entry == NULL || !preloaded_policies_current(bridge, entry)
        || preload_integrity_length != integrity_length
        || (integrity_length != 0
            && memcmp(entry->integrity, integrity, integrity_length) != 0)
        || !preloaded_csp_grant_within(entry->csp_grant, csp_grant)
        ? NULL : entry;
}

uint64_t script_runtime_take_module_preload(
    ScriptRuntime *runtime, const char *url,
    TilefinchCredentialsMode credentials, const char *integrity,
    size_t integrity_length, uint8_t csp_grant, FetchScheduler **scheduler)
{
    *scheduler = NULL;
    ScriptPreloadedScript *entry = runtime == NULL || url == NULL ? NULL
        : preloaded_module_entry(&runtime->bridge, url, credentials,
                                 integrity, integrity_length, csp_grant);
    if (entry == NULL || entry->state != SCRIPT_PRELOADED_SCRIPT_PENDING)
        return 0;
    /* Its scheduler no longer knows the request (cancelled and
       discarded): the caller fetches the URL itself. */
    FetchRequestProgress progress = {0};
    uint64_t request_id = entry->request_id;
    FetchScheduler *owner = entry->scheduler;
    preloaded_script_clear(&runtime->bridge, entry);
    if (owner == NULL || request_id == 0
        || !fetch_scheduler_request_progress(owner, request_id, &progress))
        return 0;
    *scheduler = owner;
    return request_id;
}

bool script_runtime_module_preload_pending(
    ScriptRuntime *runtime, const char *url,
    TilefinchCredentialsMode credentials, uint8_t csp_grant)
{
    const ScriptPreloadedScript *entry = runtime == NULL || url == NULL
        ? NULL : preloaded_module_entry(&runtime->bridge, url, credentials,
                                        NULL, 0, csp_grant);
    return entry != NULL && entry->state == SCRIPT_PRELOADED_SCRIPT_PENDING;
}

/* A pending entry whose request completed becomes READY, or goes when its
   response is unusable. False while the request is still in flight. */
static bool preloaded_script_settle(DomBridge *bridge,
                                    ScriptPreloadedScript *entry)
{
    if (entry->state != SCRIPT_PRELOADED_SCRIPT_PENDING) return true;
    FetchRequestProgress progress = {0};
    if (!fetch_scheduler_request_progress(entry->scheduler,
                                          entry->request_id, &progress)) {
        /* Its scheduler no longer knows it (cancelled and discarded). */
        preloaded_script_clear(bridge, entry);
        return true;
    }
    if (!fetch_scheduler_request_complete(entry->scheduler,
                                          entry->request_id)) return false;
    /* The allocations below may release other entries, never this one
       (only READY entries are released). */
    FetchResult *result = fetch_result_create(bridge->budget);
    /* Out of memory: try again on a later turn. */
    if (result == NULL) return false;
    bool success = false;
    if (!fetch_scheduler_take(entry->scheduler, entry->request_id,
                              &success, result)) {
        fetch_result_free(result);
        preloaded_script_clear(bridge, entry);
        return true;
    }
    entry->scheduler = NULL;
    entry->request_id = 0;
    if (bridge->result != NULL && success)
        js_rt_record_network_response(bridge->result, result);
    bool kept = success
        && preloaded_response_accept(bridge, entry->url, entry->mode,
                                     entry->credentials, entry->csp_grant,
                                     entry->module, result)
        && (result->length == 0
            || dynamic_source_body_usable(result->shared_body,
                                          result->length));
    if (kept)
        js_rt_script_store_response_cookies(
            bridge, result, entry->url, entry->mode, entry->credentials,
            TILEFINCH_DESTINATION_SCRIPT);
    /* A module preload's response is the module map's. Unredirected, it
       goes to the module HTTP cache, which every module fetch consults (as
       for one the navigation completed before the realm existed), and
       leaves the map once the cache holds it fresh. Otherwise it stays
       READY for a script-inserted module script, whose grant and policy
       checks the map makes (a cache hit skips the redirect-time CSP checks
       the preload's grant passed), with the Referrer-Policy its imports
       use; the map keeps no redirect taint, which resource timing needs. */
    char policy[FETCH_REFERRER_POLICY_LIMIT];
    bool policy_present = false;
    if (kept && entry->module) {
        char initiator_origin[TILEFINCH_ORIGIN_SERIALIZED_LIMIT];
        const BrowserCacheEntry *cached = NULL;
        if (!fetch_result_was_redirected(result, entry->url)
            && tilefinch_url_origin(bridge->document_url, initiator_origin,
                                    sizeof(initiator_origin))
            && script_module_cache_record(
                   bridge->session, entry->url, entry->url,
                   initiator_origin, bridge->top_level_url, false,
                   entry->credentials, result, false,
                   js_rt_monotonic_time_ns())
            && browser_session_cache_match_module(
                   bridge->session, entry->url, initiator_origin,
                   bridge->top_level_url, false, entry->credentials,
                   js_rt_monotonic_time_ns(), &cached)
                   == BROWSER_CACHE_FRESH)
            kept = false;
        kept = kept && !result->redirect_origin_tainted
            && fetch_response_referrer_policy(result, &policy_present,
                                              policy);
        entry->referrer_policy = kept && policy_present
            ? js_rt_runtime_module_referrer_policy_code(policy) : 0;
        kept = kept && entry->referrer_policy != UINT8_MAX;
    }
    kept = kept && preloaded_script_fill(
        bridge, entry, result->shared_body, result->length,
        result->effective_url[0] == '\0' ? entry->url
                                         : result->effective_url,
        result->content_type);
    fetch_result_free(result);
    if (!kept) preloaded_script_clear(bridge, entry);
    return true;
}

void js_rt_preloaded_scripts_note_load(DomBridge *bridge)
{
    if (bridge == NULL || bridge->preloaded_scripts_unused_at_ms != 0)
        return;
    uint64_t now = js_rt_bridge_elapsed_ms(bridge);
    bridge->preloaded_scripts_unused_at_ms =
        now >= UINT64_MAX - SCRIPT_PRELOADED_SCRIPT_UNUSED_MS
        ? UINT64_MAX : now + SCRIPT_PRELOADED_SCRIPT_UNUSED_MS;
}

void js_rt_preloaded_scripts_step(DomBridge *bridge)
{
    bool unused = bridge->preloaded_scripts_unused_at_ms != 0
        && js_rt_bridge_elapsed_ms(bridge)
               >= bridge->preloaded_scripts_unused_at_ms;
    /* Release first: a response completing now stays for this turn's
       consumers, and goes on the next turn if none took it. */
    for (size_t i = 0; unused && i < SCRIPT_PRELOADED_SCRIPT_LIMIT; i++) {
        ScriptPreloadedScript *entry = &bridge->preloaded_scripts[i];
        if (entry->state == SCRIPT_PRELOADED_SCRIPT_READY)
            (void) preloaded_script_release(bridge, entry);
    }
    FetchScheduler *scheduler = NULL;
    for (size_t i = 0; i < SCRIPT_PRELOADED_SCRIPT_LIMIT; i++) {
        ScriptPreloadedScript *entry = &bridge->preloaded_scripts[i];
        if (entry->state != SCRIPT_PRELOADED_SCRIPT_PENDING) continue;
        FetchScheduler *owner = entry->scheduler;
        if (!preloaded_script_settle(bridge, entry)) scheduler = owner;
    }
    /* The page's scheduler, which nothing else may be pumping now that
       parsing is over. */
    if (scheduler != NULL) {
        FetchPumpQuota quota = {
            .maximum_body_callbacks = 2,
            .maximum_body_bytes = 32u * 1024u,
            .maximum_time_us = 2000
        };
        (void) fetch_scheduler_pump_bounded(scheduler, 2, 0, &quota, NULL);
    }
}

bool js_rt_dynamic_task_awaits_preload(DomBridge *bridge,
                                       const ScriptDynamicTask *task)
{
    if (task->request_url == NULL) return false;
    const ScriptPreloadedScript *entry = task->module
        ? preloaded_module_entry(
              bridge, task->request_url, task->credentials, task->integrity,
              task->integrity_length, dynamic_script_csp_grant(bridge, task))
        : preloaded_script_match(
              bridge, task->request_url, task->mode, task->credentials,
              task->integrity,
              task->integrity == NULL ? 0 : strlen(task->integrity));
    return entry != NULL && entry->state == SCRIPT_PRELOADED_SCRIPT_PENDING;
}

bool script_runtime_consume_preloaded_script(
    ScriptRuntime *runtime, const char *url, TilefinchRequestMode mode,
    TilefinchCredentialsMode credentials, const char *integrity,
    size_t integrity_length, long timeout_ms, ScriptPreloadedResponse *out)
{
    if (out != NULL) memset(out, 0, sizeof(*out));
    if (runtime == NULL || url == NULL || out == NULL) return false;
    DomBridge *bridge = &runtime->bridge;
    ScriptPreloadedScript *entry = preloaded_script_match(
        bridge, url, mode, credentials, integrity, integrity_length);
    if (entry == NULL) return false;
    uint64_t started = js_rt_monotonic_time_ns();
    uint64_t limit_ns = timeout_ms <= 0 ? 0
        : (uint64_t) timeout_ms * UINT64_C(1000000);
    size_t waits = 0;
    /* HTML: the fetch waits for a preload whose response is not yet
       available (onResponseAvailable). */
    while (entry->state == SCRIPT_PRELOADED_SCRIPT_PENDING) {
        if (preloaded_script_settle(bridge, entry)) break;
        if (js_rt_monotonic_time_ns() - started >= limit_ns
            || !tilefinch_platform_cooperate("script-preload-wait",
                                             ++waits)) {
            preloaded_script_cancel_request(
                bridge, entry, "parser script preload wait exceeded");
            return false;
        }
        FetchPumpQuota quota = {
            .maximum_body_callbacks = 2,
            .maximum_body_bytes = 32u * 1024u,
            .maximum_time_us = 2000
        };
        (void) fetch_scheduler_pump_bounded(entry->scheduler, 2, 10,
                                            &quota, NULL);
    }
    if (entry->state != SCRIPT_PRELOADED_SCRIPT_READY) return false;
    /* Consumed: the map no longer holds it, whatever the script does. */
    out->network_error = entry->network_error;
    out->length = entry->length;
    out->body = preloaded_script_take(bridge, entry, &out->response_url);
    if (bridge->result != NULL)
        js_rt_saturating_add_size(
            &bridge->result->parser_scripts_preload_hits, 1);
    return true;
}

void script_runtime_preloaded_response_release(
    ScriptRuntime *runtime, ScriptPreloadedResponse *response)
{
    if (response == NULL) return;
    browser_shared_body_release(response->body);
    budget_free(runtime == NULL ? NULL : runtime->bridge.budget,
                response->response_url);
    memset(response, 0, sizeof(*response));
}

size_t script_runtime_release_preloaded_scripts(ScriptRuntime *runtime,
                                                size_t needed)
{
    if (runtime == NULL) return 0;
    DomBridge *bridge = &runtime->bridge;
    size_t freed = 0;
    for (size_t i = 0; i < SCRIPT_PRELOADED_SCRIPT_LIMIT && freed < needed;
         i++) {
        ScriptPreloadedScript *entry = &bridge->preloaded_scripts[i];
        if (entry->state == SCRIPT_PRELOADED_SCRIPT_READY)
            freed += preloaded_script_release(bridge, entry);
    }
    return freed;
}

/* A matching preload's response, taken in place of a fetch. Returns false
   to leave the task to the ordinary paths (its quota could not be held
   yet: *deferred). */
static bool dynamic_task_consume_preload(DomBridge *bridge,
                                         ScriptDynamicTask *task,
                                         ScriptPreloadedScript *entry,
                                         bool *deferred)
{
    /* Moved out first: the quota reservation can allocate, and an
       allocation can reach the reclaim hooks, which release READY
       entries. Keep the byte charge until consumption or abandonment:
       deferring the task can then restore the entry without re-admission. */
    ScriptPreloadedScript taken = *entry;
    memset(entry, 0, sizeof(*entry));
    if (taken.network_error) {
        /* The preload's response failed its own integrity: the script's
           fetch is that network error. */
        preloaded_script_clear(bridge, &taken);
        if (bridge->result != NULL)
            js_rt_saturating_add_size(
                &bridge->result->dynamic_scripts_integrity_rejected, 1);
        task->state = SCRIPT_DYNAMIC_READY;
        task->success = false;
        return true;
    }
    ScriptQuotaReserveResult quota_status =
        js_rt_bridge_script_quota_reserve_known(
            bridge, SCRIPT_QUOTA_PRECOUNTED_EXECUTABLE, taken.length,
            &task->quota_reservation);
    if (quota_status == SCRIPT_QUOTA_RESERVE_DEFERRED) {
        /* Back in the map for the next attempt, unless its key was
           offered again meanwhile. */
        ScriptPreloadedScript *slot = preloaded_script_slot(
            bridge, taken.url, taken.mode, taken.credentials, taken.module);
        if (slot != NULL) {
            *slot = taken;
        } else {
            preloaded_script_clear(bridge, &taken);
        }
        if (deferred != NULL) *deferred = true;
        return true;
    }
    task->state = SCRIPT_DYNAMIC_READY;
    if (quota_status == SCRIPT_QUOTA_RESERVE_REJECTED
        || taken.length > task->quota_reservation.reserved_bytes) {
        if (quota_status != SCRIPT_QUOTA_RESERVE_REJECTED)
            js_rt_bridge_script_quota_abort(bridge, &task->quota_reservation);
        if (bridge->result != NULL)
            js_rt_saturating_add_size(
                &bridge->result->dynamic_scripts_quota_rejected, 1);
        preloaded_script_clear(bridge, &taken);
        task->success = false;
        return true;
    }
    if (bridge->result != NULL)
        js_rt_saturating_add_size(&bridge->result->dynamic_scripts_started, 1);
    /* Consumed: the map no longer holds it, whatever the script does. */
    size_t length = taken.length;
    char content_type[sizeof(taken.content_type)];
    memcpy(content_type, taken.content_type, sizeof(content_type));
    if (task->module)
        task->effective_referrer_policy = taken.referrer_policy != 0
            ? taken.referrer_policy : task->incoming_referrer_policy;
    budget_free(bridge->budget, task->response_url);
    BrowserSharedBody *body = preloaded_script_take(
        bridge, &taken, &task->response_url);
    /* A module keeps its response URL (its base URL) and the response's
       Referrer-Policy for its imports. */
    if (task->module && task->response_url == NULL) {
        task->response_url = js_rt_dynamic_copy_text(
            bridge->budget, task->request_url);
        if (task->response_url == NULL) {
            js_rt_bridge_script_quota_abort(bridge, &task->quota_reservation);
            browser_shared_body_release(body);
            task->success = false;
            return true;
        }
    }
    bool accepted = dynamic_task_take_source(bridge, task, body, length);
    task->success = accepted;
    if (!accepted) return true;
    const char *response_url = task->response_url == NULL
        ? task->request_url : task->response_url;
    task->resource_timing.cache_hit = true;
    task->resource_timing.timing_allowed = !bridge->opaque_origin
        && bridge->document_url != NULL
        && tilefinch_url_same_origin(bridge->document_url, task->request_url);
    task->resource_timing.encoded_body_bytes =
        length > UINT32_MAX ? UINT32_MAX : (uint32_t) length;
    task->resource_timing.decoded_body_bytes =
        task->resource_timing.encoded_body_bytes;
    if (dynamic_resource_timing_body_info_visible(
            bridge, task, response_url, false))
        dynamic_resource_timing_set_content_type(bridge, task, content_type);
    if (bridge->result != NULL) {
        js_rt_saturating_add_size(
            &bridge->result->dynamic_scripts_cache_hits, 1);
        js_rt_saturating_add_size(
            &bridge->result->dynamic_scripts_preload_hits, 1);
    }
    return true;
}

/* A data: script's source is its URL. The task becomes ready, or stays
   queued (*deferred) when its quota cannot be held yet. */
static void dynamic_task_read_data_url(DomBridge *bridge,
                                       ScriptDynamicTask *task,
                                       bool *deferred)
{
    unsigned char *source = NULL;
    size_t length = 0;
    char media_type[128];
    task->state = SCRIPT_DYNAMIC_READY;
    task->success = false;
    if ((bridge->document != NULL && !tilefinch_csp_allows_request_granted(
             &bridge->document->content_security_policy,
             TILEFINCH_DESTINATION_SCRIPT, "data:,",
             dynamic_script_csp_grant(bridge, task)))
        || data_url_decode(bridge->budget, task->request_url,
                           strlen(task->request_url),
                           bridge->maximum_script_file_bytes, &source,
                           &length, media_type, sizeof(media_type))
               != DATA_URL_DECODED) return;
    if (task->module && !script_module_mime_type_allowed(media_type)) {
        budget_free(bridge->budget, source);
        return;
    }
    ScriptQuotaReserveResult quota = js_rt_bridge_script_quota_reserve_known(
        bridge, SCRIPT_QUOTA_PRECOUNTED_EXECUTABLE, length,
        &task->quota_reservation);
    if (quota != SCRIPT_QUOTA_RESERVE_GRANTED) {
        budget_free(bridge->budget, source);
        if (quota == SCRIPT_QUOTA_RESERVE_DEFERRED) {
            task->state = SCRIPT_DYNAMIC_QUEUED;
            if (deferred != NULL) *deferred = true;
        } else if (bridge->result != NULL) {
            js_rt_saturating_add_size(
                &bridge->result->dynamic_scripts_quota_rejected, 1);
        }
        return;
    }
    if (task->module) {
        /* No base for its relative imports, however long it is. */
        budget_free(bridge->budget, task->response_url);
        task->response_url = js_rt_dynamic_copy_text(
            bridge->budget,
            strlen(task->request_url) < TILEFINCH_URL_SERIALIZED_LIMIT
                ? task->request_url : "data:,");
    }
    BrowserSharedBody *body = task->module && task->response_url == NULL
        ? NULL : browser_shared_body_take(bridge->budget, source, length);
    if (body == NULL) {
        budget_free(bridge->budget, source);
        js_rt_bridge_script_quota_abort(bridge, &task->quota_reservation);
        return;
    }
    if (bridge->result != NULL)
        js_rt_saturating_add_size(&bridge->result->dynamic_scripts_started, 1);
    task->success = dynamic_task_take_source(bridge, task, body, length);
}

bool js_rt_dynamic_start_task(ScriptRuntime *runtime,
                        ScriptDynamicTask *task, bool *deferred)
{
    DomBridge *bridge = &runtime->bridge;
    if (deferred != NULL) *deferred = false;
    if (task == NULL || !task->active
        || task->state != SCRIPT_DYNAMIC_QUEUED) return true;
    if (strncasecmp(task->request_url, "data:", 5) == 0) {
        dynamic_task_read_data_url(bridge, task, deferred);
        return true;
    }
    /* Integrity on a cross-origin no-CORS script can never be checked
       (dynamic_task_integrity_allows): refuse it before any request, as
       the parser does (script_integrity_request_eligible). */
    if (task->integrity != NULL && task->mode != TILEFINCH_REQUEST_MODE_CORS
        && (bridge->opaque_origin
            || !tilefinch_url_same_origin(
                   bridge->document_url, task->request_url))) {
        if (bridge->result != NULL) {
            js_rt_saturating_add_size(
                &bridge->result->dynamic_scripts_integrity_rejected, 1);
        }
        task->state = SCRIPT_DYNAMIC_READY;
        task->success = false;
        return true;
    }
    /* A fresh cache hit never reaches the transport's CSP check. */
    if (bridge->document != NULL && !tilefinch_csp_allows_request_granted(
            &bridge->document->content_security_policy,
            TILEFINCH_DESTINATION_SCRIPT, task->request_url,
            dynamic_script_csp_grant(bridge, task))) {
        task->state = SCRIPT_DYNAMIC_READY;
        task->success = false;
        return true;
    }

    /* Borrowed cache metadata is safe to inspect before reservation.  An
       exact fresh-body length avoids pinning a file-sized quota slice for a
       tiny cached script; ownership of the body is acquired only after the
       reservation succeeds. */
    const BrowserCacheEntry *cached = NULL;
    BrowserCacheStatus cache_status = BROWSER_CACHE_MISS;
    char initiator_origin[TILEFINCH_ORIGIN_SERIALIZED_LIMIT] = {0};
    bool has_initiator_origin = !task->module || tilefinch_url_origin(
        bridge->document_url, initiator_origin, sizeof(initiator_origin));
    bool cache_blocked = bridge->session != NULL
        && content_blocker_would_block(
               bridge->session->content_blocker, task->request_url,
               bridge->document_url, "script",
               task->mode == TILEFINCH_REQUEST_MODE_CORS
                   ? "cors" : "no-cors");
    TilefinchRequestContext resource_context =
        dynamic_script_request_context(bridge, task);
    ScriptPreloadedScript *preloaded = cache_blocked ? NULL
        : task->module ? preloaded_module_entry(
              bridge, task->request_url, task->credentials, task->integrity,
              task->integrity_length, dynamic_script_csp_grant(bridge, task))
        : preloaded_script_match(
              bridge, task->request_url, task->mode, task->credentials,
              task->integrity,
              task->integrity == NULL ? 0 : strlen(task->integrity));
    if (preloaded != NULL
        && preloaded->state == SCRIPT_PRELOADED_SCRIPT_READY)
        return dynamic_task_consume_preload(bridge, task, preloaded,
                                            deferred);
    if (!cache_blocked && bridge->session != NULL
        && has_initiator_origin && task->module && !bridge->opaque_origin) {
        cache_status = browser_session_cache_match_module(
            bridge->session, task->request_url, initiator_origin,
            bridge->top_level_url, bridge->opaque_origin,
            task->credentials, js_rt_monotonic_time_ns(), &cached);
        if (cached != NULL
            && !script_module_mime_type_allowed(cached->content_type)) {
            cached = NULL;
            cache_status = BROWSER_CACHE_MISS;
        }
    } else if (!cache_blocked && bridge->session != NULL && !task->module) {
        cache_status = browser_session_cache_match_classic_script(
            bridge->session, task->request_url, &resource_context,
            js_rt_monotonic_time_ns(), &cached);
    }
    /* A fresh cache hit reserves its exact length. A network response's
       length is unknown until it completes, so it holds no source bytes
       while in flight and is admitted against its exact length when it
       arrives (dynamic_task_take_source). Reserving a file-sized slice
       here let a few pending requests, or one that stalled, exhaust the
       realm's source quota and defer every later dynamic script. */
    bool fresh_hit = cache_status == BROWSER_CACHE_FRESH && cached != NULL;
    /* A held page domain admits no request until it is released; wait
       before the response bound below reclaims memory for one. */
    if (!fresh_hit
        && fetch_scheduler_held(script_runtime_fetch_scheduler(runtime))) {
        if (deferred != NULL) *deferred = true;
        return true;
    }
    ScriptQuotaReserveResult quota_status = fresh_hit
        ? js_rt_bridge_script_quota_reserve_known(
              bridge, SCRIPT_QUOTA_PRECOUNTED_EXECUTABLE,
              cached->length, &task->quota_reservation)
        : js_rt_bridge_script_quota_reserve(
              bridge, SCRIPT_QUOTA_PRECOUNTED_EXECUTABLE, 0,
              &task->quota_reservation);
    if (quota_status == SCRIPT_QUOTA_RESERVE_DEFERRED) {
        if (deferred != NULL) *deferred = true;
        return true;
    }
    if (quota_status == SCRIPT_QUOTA_RESERVE_REJECTED) {
        if (bridge->result != NULL) {
            js_rt_saturating_add_size(
                &bridge->result->dynamic_scripts_quota_rejected, 1);
        }
        task->state = SCRIPT_DYNAMIC_READY;
        task->success = false;
        return true;
    }
    if (bridge->result != NULL) {
        js_rt_saturating_add_size(&bridge->result->dynamic_scripts_started, 1);
        js_rt_saturating_add_size(&bridge->result->network_requests, 1);
    }
    if (task->module && cached != NULL) {
        char *response_url = js_rt_dynamic_copy_text(
            bridge->budget, cached->module_effective_url);
        if (response_url == NULL) {
            js_rt_bridge_script_quota_abort(
                bridge, &task->quota_reservation);
            task->state = SCRIPT_DYNAMIC_READY;
            task->success = false;
            return true;
        }
        budget_free(bridge->budget, task->response_url);
        task->response_url = response_url;
        dynamic_module_policy_assign(
            task, cached->module_response_referrer_policy);
    }

    if (cache_status == BROWSER_CACHE_FRESH) {
        bool within_quota = cached != NULL
            && cached->length <= task->quota_reservation.reserved_bytes;
        BrowserSharedBody *body = !within_quota ? NULL
            : browser_shared_body_retain(cached->body);
        bool accepted = within_quota && dynamic_task_take_source(
            bridge, task, body, cached->length);
        if (!within_quota) {
            js_rt_bridge_script_quota_abort(
                bridge, &task->quota_reservation);
            if (bridge->result != NULL) {
                js_rt_saturating_add_size(
                    &bridge->result->dynamic_scripts_quota_rejected, 1);
            }
        }
        task->state = SCRIPT_DYNAMIC_READY;
        task->success = accepted;
        if (accepted) {
            const char *cached_response_url = task->response_url == NULL
                ? task->request_url : task->response_url;
            bool body_info_visible = dynamic_resource_timing_body_info_visible(
                bridge, task, cached_response_url,
                task->module && cached != NULL
                    ? cached->module_cors_redirect_origin_tainted : false);
            task->resource_timing.cache_hit = true;
            task->resource_timing.timing_allowed = !bridge->opaque_origin
                && bridge->document_url != NULL
                && tilefinch_url_same_origin(
                       bridge->document_url, task->request_url);
            task->resource_timing.encoded_body_bytes =
                cached->length > UINT32_MAX
                    ? UINT32_MAX : (uint32_t) cached->length;
            task->resource_timing.decoded_body_bytes =
                cached->length > UINT32_MAX
                    ? UINT32_MAX : (uint32_t) cached->length;
            if (body_info_visible) {
                dynamic_resource_timing_set_content_type(
                    bridge, task, cached->content_type);
            }
        }
        if (accepted && bridge->result != NULL) {
            js_rt_saturating_add_size(
                &bridge->result->dynamic_scripts_cache_hits, 1);
        }
        return true;
    }
    if (cache_status == BROWSER_CACHE_STALE && cached != NULL
        && cached->length <= bridge->maximum_script_file_bytes) {
        const char *cached_response_url = task->response_url == NULL
            ? task->request_url : task->response_url;
        if (dynamic_resource_timing_body_info_visible(
                bridge, task, cached_response_url,
                task->module
                    ? cached->module_cors_redirect_origin_tainted : false)) {
            dynamic_resource_timing_set_content_type(
                bridge, task, cached->content_type);
        }
        browser_shared_body_release(task->stale_body);
        task->stale_body = browser_shared_body_retain(cached->body);
        if (!dynamic_source_body_usable(
                task->stale_body, cached->length)) {
            browser_shared_body_release(task->stale_body);
            task->stale_body = NULL;
        }
        task->stale_module_validated = task->module
            && task->stale_body != NULL;
        task->stale_resource_grant_valid = !task->module
            && task->stale_body != NULL && cached->resource_grant_valid;
        if (task->stale_resource_grant_valid) {
            task->stale_resource_grant = cached->resource_grant;
        }
    }

    if (bridge->fetch_scheduler == NULL) {
        bridge->fetch_scheduler = script_runtime_fetch_scheduler(runtime);
    }
    /* Copy the last borrowed fields before staging admission can evict the
       entry. The 304 body/grant and module response policy are task-owned
       above; request validators are bounded stack copies owned until enqueue. */
    char etag[sizeof(((BrowserCacheEntry *) 0)->etag)] = {0};
    char last_modified[sizeof(((BrowserCacheEntry *) 0)->last_modified)] = {0};
    if (cached != NULL) {
        memcpy(etag, cached->etag, sizeof(etag));
        memcpy(last_modified, cached->last_modified, sizeof(last_modified));
    }
    ScriptRequestPolicy policy;
    FetchRequest request = {
        .method = "GET", .allow_http_errors = true,
        .send_low_client_hints = true, .accept = "*/*",
        /* A dynamic script is optional page work. The transport worker
           performs a connection's DNS/TCP/TLS setup synchronously, so an
           unreachable script host otherwise holds the worker for half the
           request deadline (18-21 s on the reference article) and every
           other transfer with it. */
        .connect_timeout_ms = JS_DYNAMIC_SCRIPT_CONNECT_TIMEOUT_MS,
        .if_none_match = cached == NULL ? NULL : etag,
        .if_modified_since = cached == NULL ? NULL : last_modified,
        .cors_cached_response_validated = cached != NULL
            && (task->module
                ? !cached->module_cors_redirect_origin_tainted
                : task->mode == TILEFINCH_REQUEST_MODE_CORS
                    && task->stale_resource_grant_valid
                    && task->stale_resource_grant.cors_validated)
            && (etag[0] != '\0' || last_modified[0] != '\0'),
        .redirect_same_origin_only = false
    };
    /* No borrowed cache metadata survives this point. A stale body can stay
       leased for a 304 while other optional response entries give way. */
    size_t response_limit = js_rt_dynamic_response_bound(bridge, true);
    if (response_limit == 0) {
        js_rt_bridge_script_quota_abort(bridge, &task->quota_reservation);
        if (bridge->result != NULL) {
            js_rt_saturating_add_size(
                &bridge->result->dynamic_scripts_quota_rejected, 1);
            if (bridge->result->dynamic_scripts_started != 0)
                bridge->result->dynamic_scripts_started--;
            if (bridge->result->network_requests != 0)
                bridge->result->network_requests--;
        }
        task->state = SCRIPT_DYNAMIC_READY;
        task->success = false;
        return true;
    }
    bool valid = response_limit != 0 && bridge->fetch_scheduler != NULL
        && script_request_policy_prepare(
               bridge, task->request_url, "GET", task->mode,
               task->credentials, TILEFINCH_DESTINATION_SCRIPT, true,
               &policy);
    if (valid) {
        policy.context.csp_grant = dynamic_script_csp_grant(bridge, task);
        policy.referrer_policy = js_rt_runtime_module_referrer_policy_text(
            task->incoming_referrer_policy);
        valid = policy.referrer_policy != NULL;
    }
    FetchPreparedPageRequest prepared;
    if (valid) {
        const FetchRequest *authorized = script_request_policy_apply(
            &policy, bridge->session, &request, &prepared);
        if (authorized != NULL) request = *authorized;
        /* The policy copy carries no connect budget; restore the optional
           script bound on the request that is actually enqueued. */
        if (request.connect_timeout_ms <= 0
            || request.connect_timeout_ms
                   > JS_DYNAMIC_SCRIPT_CONNECT_TIMEOUT_MS) {
            request.connect_timeout_ms = JS_DYNAMIC_SCRIPT_CONNECT_TIMEOUT_MS;
        }
        FetchRequestValidationError validation =
            FETCH_REQUEST_VALIDATION_OK;
        valid = authorized != NULL
            && fetch_request_validate(&request, &validation);
    }
    long timeout_ms = bridge->fetch_timeout_ms < 5000
        ? 5000 : (long) bridge->fetch_timeout_ms;
    if (valid && fetch_scheduler_enqueue_would_block(
                     bridge->fetch_scheduler, response_limit)) {
        js_rt_bridge_script_quota_abort(
            bridge, &task->quota_reservation);
        /*
         * Admission has not started a logical request yet. Undo the existing
         * optimistic counters so repeated backpressure turns do not inflate
         * telemetry while the task remains queued.
         */
        if (bridge->result != NULL) {
            if (bridge->result->dynamic_scripts_started != 0) {
                bridge->result->dynamic_scripts_started--;
            }
            if (bridge->result->network_requests != 0) {
                bridge->result->network_requests--;
            }
        }
        if (deferred != NULL) *deferred = true;
        return true;
    }
    task->request_id = valid ? fetch_scheduler_enqueue(
        bridge->fetch_scheduler, task->request_url, &request,
        response_limit, timeout_ms) : 0;
#ifdef JS_RT_XHR_DIAGNOSTICS
    _Static_assert(BUDGET_CATEGORY_COUNT <= 9,
                   "private staging census must cover every Budget category");
    if (task->request_id != 0 && bridge->host != NULL
        && bridge->host->xhr_diagnostics != NULL && bridge->budget != NULL) {
        ScriptXHRDiagnostics *history = bridge->host->xhr_diagnostics;
        size_t at = history->staging_count;
        if (at == 16) {
            memmove(history->staging_rows, history->staging_rows + 1,
                    15 * sizeof(history->staging_rows[0]));
            at = 15;
            js_rt_saturating_add_size(&history->staging_overwritten, 1);
        } else history->staging_count++;
        size_t *row = history->staging_rows[at];
        row[0] = (size_t) task->sequence;
        row[1] = response_limit;
        row[2] = budget_remaining(bridge->budget);
        for (size_t i = 0; i < BUDGET_CATEGORY_COUNT; i++)
            row[i + 3] = bridge->budget->categories[i].current;
    }
#endif
#ifndef TILEFINCH_NO_TRACE
    if (task->request_id != 0 && response_limit < 512u * 1024u
        && tilefinch_trace_script_failures()) {
        fprintf(stderr,
                "dynamic-script-staging sequence=%llu bound=%zu free=%zu "
                "source-limit=%zu source-used=%zu source-reserved=%zu\n",
                (unsigned long long) task->sequence, response_limit,
                budget_remaining(bridge->budget), bridge->maximum_script_bytes,
                bridge->script_quota_bytes, bridge->script_quota_reserved_bytes);
        if (bridge->budget != NULL) {
            fprintf(stderr,
                    "dynamic-script-memory sequence=%llu dom=%zu js=%zu "
                    "style=%zu resource=%zu layout=%zu render=%zu session=%zu "
                    "navigation=%zu other=%zu\n",
                    (unsigned long long) task->sequence,
                    bridge->budget->categories[BUDGET_CATEGORY_DOM].current,
                    bridge->budget->categories[BUDGET_CATEGORY_JAVASCRIPT].current,
                    bridge->budget->categories[BUDGET_CATEGORY_STYLE].current,
                    bridge->budget->categories[BUDGET_CATEGORY_RESOURCE].current,
                    bridge->budget->categories[BUDGET_CATEGORY_LAYOUT].current,
                    bridge->budget->categories[BUDGET_CATEGORY_RENDER].current,
                    bridge->budget->categories[BUDGET_CATEGORY_SESSION].current,
                    bridge->budget->categories[BUDGET_CATEGORY_NAVIGATION].current,
                    bridge->budget->categories[BUDGET_CATEGORY_UNCATEGORIZED].current);
        }
    }
#endif
    if (task->request_id == 0) {
        if (tilefinch_trace_script_failures()) {
            fprintf(stderr,
                    "dynamic-script-enqueue-failure url=\"%s\" "
                    "valid=%s response-limit=%zu scheduler=%s\n",
                    task->request_url == NULL ? "" : task->request_url,
                    valid ? "yes" : "no", response_limit,
                    bridge->fetch_scheduler == NULL ? "null" : "set");
        }
        js_rt_bridge_script_quota_abort(bridge, &task->quota_reservation);
        task->state = SCRIPT_DYNAMIC_READY;
        task->success = false;
        return true;
    }
    task->state = SCRIPT_DYNAMIC_FETCHING;
    return true;
}

bool js_rt_dynamic_take_completion(ScriptRuntime *runtime,
                             ScriptDynamicTask *task)
{
    DomBridge *bridge = &runtime->bridge;
    if (task == NULL || !task->active
        || task->state != SCRIPT_DYNAMIC_FETCHING
        || task->request_id == 0) return true;
    bool transport_success = false;
    if (!fetch_scheduler_request_complete(bridge->fetch_scheduler,
                                          task->request_id)) return true;
    FetchResult *fetched = NULL;
#ifdef TILEFINCH_TEST_FAULTS
    if (tilefinch_test_faults()->refuse_dynamic_script_takes != 0)
        tilefinch_test_faults()->refuse_dynamic_script_takes--;
    else
#endif
        fetched = fetch_result_create(bridge->budget);
    if (fetched == NULL) {
        js_rt_note_delivery_refusal(runtime);
        return true;
    }
    if (!fetch_scheduler_take(
            bridge->fetch_scheduler, task->request_id,
            &transport_success, fetched)) {
        fetch_result_free(fetched);
        return true;
    }
    task->request_id = 0;
    char initiator_origin[TILEFINCH_ORIGIN_SERIALIZED_LIMIT] = {0};
    bool success = transport_success
        && (fetched->status_code == 304
            || (fetched->status_code >= 200 && fetched->status_code < 300));
    if (success && task->module) {
        success = tilefinch_url_origin(
            bridge->document_url, initiator_origin,
            sizeof(initiator_origin));
        if (success && fetched->status_code == 304) {
            success = task->stale_module_validated
                && (fetched->content_type[0] == '\0'
                    || script_module_mime_type_allowed(
                        fetched->content_type));
        } else if (success) {
            success = script_module_mime_type_allowed(
                fetched->content_type);
        }
    }
    char response_referrer_policy[FETCH_REFERRER_POLICY_LIMIT] = {0};
    bool referrer_policy_header_present = false;
    if (success && task->module) {
        success = fetch_response_referrer_policy(
            fetched, &referrer_policy_header_present,
            response_referrer_policy);
    }
    const char *response_url = fetched->effective_url[0] == '\0'
        ? (fetched->status_code == 304 && task->response_url != NULL
            ? task->response_url : task->request_url)
        : fetched->effective_url;
    TilefinchRequestContext resource_context =
        dynamic_script_request_context(bridge, task);
    TilefinchResourceGrant resource_grant = {0};
    bool resource_grant_valid = false;
    if (success && !task->module && fetched->status_code == 304) {
        if (fetched->effective_url[0] == '\0') {
            snprintf(fetched->effective_url, sizeof(fetched->effective_url),
                     "%s", response_url);
        }
        resource_grant_valid = task->stale_resource_grant_valid
            && fetch_resource_grant_revalidate_304(
                fetched, &resource_context, &task->stale_resource_grant,
                task->mode == TILEFINCH_REQUEST_MODE_CORS,
                fetched->content_type[0] == '\0'
                    ? task->stale_resource_grant.mime_validated
                    : script_module_mime_type_allowed(fetched->content_type),
                false, &resource_grant, NULL);
        success = resource_grant_valid;
    } else if (success) {
        /* The scheduler can omit effective_url for a synthetic response.
           Complete that truthful field in place instead of copying the
           entire bounded response envelope (currently almost 16 KiB) just
           to alter one string for the resource-authority check.  The same
           effective URL is used by the cache and cookie paths below. */
        if (fetched->effective_url[0] == '\0') {
            snprintf(fetched->effective_url,
                     sizeof(fetched->effective_url), "%s", response_url);
        }
        /* The transport validated CORS for a CORS-mode request (a module,
           or a classic script with crossorigin) before it delivered it. */
        resource_grant_valid = fetch_resource_grant_create(
            fetched, &resource_context,
            task->mode == TILEFINCH_REQUEST_MODE_CORS,
            script_module_mime_type_allowed(fetched->content_type),
            task->module, &resource_grant, NULL);
        success = resource_grant_valid;
    }
    char *replacement_response_url = NULL;
    bool retain_response_url = task->module
        || strcmp(response_url, task->request_url) != 0;
    if (success && retain_response_url) {
        replacement_response_url = js_rt_dynamic_copy_text(
            bridge->budget, response_url);
        if (replacement_response_url == NULL) success = false;
    }
    BrowserSharedBody *body = NULL;
    size_t length = 0;
    if (success && fetched->status_code == 304) {
        body = task->stale_body;
        task->stale_body = NULL;
        length = body == NULL ? 0 : body->length;
        success = body != NULL;
        if (success) {
            success = task->module
                ? script_module_cache_record(
                    bridge->session, task->request_url, response_url,
                    initiator_origin, bridge->top_level_url,
                    bridge->opaque_origin, task->credentials, fetched,
                    true, js_rt_monotonic_time_ns())
                : (dynamic_cache_revalidate(
                       bridge->session, task->request_url, fetched,
                       &resource_context, &resource_grant), true);
        }
        if (success && task->module
            && referrer_policy_header_present) {
            dynamic_module_policy_assign(
                task, response_referrer_policy);
        }
        if (success) {
            if (bridge->result != NULL) {
                js_rt_saturating_add_size(
                    &bridge->result->dynamic_scripts_cache_hits, 1);
            }
        }
    }
    if (success) {
        budget_free(bridge->budget, task->response_url);
        task->response_url = replacement_response_url;
        replacement_response_url = NULL;
        if (bridge->result != NULL) {
            js_rt_record_network_response(bridge->result, fetched);
        }
        js_rt_script_store_response_cookies(
            bridge, fetched, task->request_url, task->mode,
            task->credentials, TILEFINCH_DESTINATION_SCRIPT);
        task->resource_timing.measured =
            fetched->transport_timing.measured;
        task->resource_timing.cache_validated = fetched->status_code == 304;
        task->resource_timing.timing_allowed =
            js_rt_script_resource_timing_allowed(
                bridge, fetched, response_url);
        task->resource_timing.next_hop_protocol =
            js_rt_script_resource_timing_protocol(
                fetched->negotiated_http_version);
        task->resource_timing.name_lookup_us =
            fetched->transport_timing.name_lookup_us;
        task->resource_timing.connect_us =
            fetched->transport_timing.connect_us;
        task->resource_timing.appconnect_us =
            fetched->transport_timing.appconnect_us;
        task->resource_timing.first_byte_us =
            fetched->transport_timing.first_byte_us;
        task->resource_timing.total_us =
            fetched->transport_timing.total_us;
        bool body_info_visible = dynamic_resource_timing_body_info_visible(
            bridge, task, response_url, fetched->redirect_origin_tainted);
        if (body_info_visible) {
            if (fetched->status_code > 0 && fetched->status_code <= UINT16_MAX
                && fetched->status_code != 304) {
                task->resource_timing.response_status =
                    (uint16_t) fetched->status_code;
            }
            if (fetched->content_type[0] != '\0') {
                dynamic_resource_timing_set_content_type(
                    bridge, task, fetched->content_type);
            }
        }
        if (fetched->transport_timing.encoded_body_bytes_measured) {
            task->resource_timing.encoded_body_bytes =
                fetched->transport_timing.encoded_body_bytes;
        }
    }
    if (success && fetched->status_code != 304) {
        if (task->module) {
            dynamic_module_policy_assign(
                task, response_referrer_policy);
        }
        length = fetched->length;
        if (length != 0) {
            if (fetched->shared_body == NULL && fetched->data != NULL
                && fetched->capacity > length + 1) {
                char *trimmed = budget_realloc_category(
                    fetched->budget, BUDGET_CATEGORY_RESOURCE,
                    fetched->data, length + 1);
                if (trimmed != NULL) {
                    fetched->data = trimmed;
                    fetched->capacity = length + 1;
                    fetched->data[length] = '\0';
                }
            }
            success = fetch_result_share_body(fetched);
            if (success) {
                if (task->module) {
                    (void) script_module_cache_record(
                        bridge->session, task->request_url,
                        task->response_url == NULL
                            ? task->request_url : task->response_url,
                        initiator_origin, bridge->top_level_url,
                        bridge->opaque_origin, task->credentials, fetched,
                        false, js_rt_monotonic_time_ns());
                } else {
                    dynamic_cache_store(
                        bridge->session, task->request_url, fetched,
                        &resource_context, &resource_grant);
                }
                body = browser_shared_body_retain(fetched->shared_body);
                success = body != NULL;
            }
        }
    }
    budget_free(bridge->budget, replacement_response_url);
    task->response_no_store = script_response_no_store(fetched);
    if (success) {
        success = dynamic_task_take_source(bridge, task, body, length);
        body = NULL;
        if (success) {
            if (!fetched->transport_timing.encoded_body_bytes_measured) {
                task->resource_timing.encoded_body_bytes =
                    length > UINT32_MAX ? UINT32_MAX : (uint32_t) length;
            }
            task->resource_timing.decoded_body_bytes =
                length > UINT32_MAX ? UINT32_MAX : (uint32_t) length;
        }
    }
    if (!success) {
        js_rt_bridge_script_quota_abort(bridge, &task->quota_reservation);
    }
    browser_shared_body_release(body);
    if (!success && bridge->result != NULL) {
        size_t *category;
        if (fetched->response_limit_exceeded) {
            category = &bridge->result->dynamic_script_response_limit_failures;
        } else if (strcmp(fetched->error, "shared memory budget exceeded") == 0) {
            category = &bridge->result->dynamic_script_memory_failures;
        } else if (!transport_success
                   || (fetched->status_code != 304
                       && (fetched->status_code < 200
                           || fetched->status_code >= 300))) {
            category = &bridge->result->dynamic_script_transport_failures;
        } else if (!resource_grant_valid) {
            category = &bridge->result->dynamic_script_authority_failures;
        } else {
            /* Source ownership/quota/metadata admission failed after an
               otherwise authorized, successful response. */
            category = &bridge->result->dynamic_script_source_failures;
        }
        js_rt_saturating_add_size(category, 1);
        js_rt_saturating_add_size(&bridge->result->network_failures, 1);
        if (js_rt_network_error_is_timeout(fetched->error)) {
            js_rt_saturating_add_size(&bridge->result->async_network_timed_out, 1);
        }
    }
    task->state = SCRIPT_DYNAMIC_READY;
    task->success = success;
#ifndef TILEFINCH_NO_TRACE
    if (!success && tilefinch_trace_script_failures()) {
        /* Numeric-only host diagnostics: request/response text can contain
           authentication state and is unnecessary to locate this refusal. */
        fprintf(stderr,
                "dynamic-script-fetch-refused sequence=%llu transport=%d "
                "status=%ld grant=%d bytes=%zu heap-remaining=%zu timeout=%d "
                "limit=%d memory=%d cancelled=%d consumer=%d\n",
                (unsigned long long) task->sequence, transport_success,
                fetched->status_code, resource_grant_valid, fetched->length,
                script_runtime_heap_remaining(runtime),
                js_rt_network_error_is_timeout(fetched->error),
                fetched->response_limit_exceeded,
                strcmp(fetched->error, "shared memory budget exceeded") == 0,
                strcmp(fetched->error, "request cancelled") == 0,
                strcmp(fetched->error, "stream consumer rejected response") == 0);
    }
#endif
#ifdef TILEFINCH_PSP_VALIDATION_LOG
    if (!success) {
        char diagnostic[512];
        snprintf(diagnostic, sizeof(diagnostic),
            "tilefinch-dynamic-fetch-failure: sequence=%llu transport=%d "
            "status=%ld grant=%d bytes=%zu heap-remaining=%zu error=\"%.160s\" "
            "url=%.160s",
            (unsigned long long) task->sequence, transport_success,
            fetched->status_code, resource_grant_valid, fetched->length,
            script_runtime_heap_remaining(runtime), fetched->error,
            task->request_url == NULL ? "" : task->request_url);
        tilefinch_platform_log_message(diagnostic);
    }
#endif
    fetch_result_free(fetched);
    return true;
}

ScriptQuotaProgressResult script_runtime_script_quota_progress(
    ScriptRuntime *runtime, unsigned maximum_wait_ms)
{
    if (runtime == NULL) return SCRIPT_QUOTA_PROGRESS_FAILED;
    DomBridge *bridge = &runtime->bridge;
    bool fetching = false;
    for (size_t i = 0; i < bridge->dynamic_capacity; i++) {
        const ScriptDynamicTask *task = js_rt_dynamic_slot(bridge, i);
        if (task->active && task->state == SCRIPT_DYNAMIC_FETCHING) {
            fetching = true;
            break;
        }
    }
    if (!fetching || bridge->fetch_scheduler == NULL) {
        return SCRIPT_QUOTA_PROGRESS_EXHAUSTED;
    }

    (void) fetch_scheduler_pump(
        bridge->fetch_scheduler, 1,
        maximum_wait_ms > 4 ? 4 : maximum_wait_ms);
    bool settled = false;
    bool pending = false;
    for (size_t i = 0; i < bridge->dynamic_capacity; i++) {
        ScriptDynamicTask *task = js_rt_dynamic_slot(bridge, i);
        if (!task->active || task->state != SCRIPT_DYNAMIC_FETCHING) continue;
        if (!js_rt_dynamic_take_completion(runtime, task)) {
            return SCRIPT_QUOTA_PROGRESS_FAILED;
        }
        if (task->state == SCRIPT_DYNAMIC_FETCHING) pending = true;
        else settled = true;
    }
    return settled ? SCRIPT_QUOTA_PROGRESS_SETTLED
        : (pending ? SCRIPT_QUOTA_PROGRESS_PENDING
                   : SCRIPT_QUOTA_PROGRESS_EXHAUSTED);
}

/* Whether `working_bytes` and `reserve` beside it fit the page Budget and
   the heap the realm can still reach: headroom under its limit and growth
   both come out of the free page Budget, so they are not added
   (script_runtime_heap_obtainable). */
static bool dynamic_compile_fits(ScriptRuntime *runtime, size_t working_bytes,
                                 size_t reserve)
{
    if (budget_pressure_required(runtime->budget, working_bytes, reserve))
        return false;
    size_t heap = script_runtime_heap_obtainable(runtime);
    return working_bytes <= heap && reserve <= heap - working_bytes;
}

static bool dynamic_admit_compile(ScriptRuntime *runtime,
                                  size_t unit_bytes, bool continuing_classic)
{
    /* Plan on the unit's measured median compile working set
       (script_admission.h); a unit that needs more is stopped by the heap
       limit and refused at compile time with the realm intact. */
    size_t working_bytes = script_admission_compile_peak(unit_bytes);
    /* Scale the initial reserve with the source, up to the execution
       reserve. A tiny late registration does not require half a MiB merely
       because earlier scripts legitimately retained their initialized state.
       A continued classic script has already passed that admission and may
       legitimately retain registrations in it. Re-demanding the entire
       startup reserve at every tail statement can discard an otherwise
       runnable remainder.
       Keep a bounded compiler/dispatch floor plus the segment's source size;
       the unchanged hard heap/Budget limits remain authoritative. */
    size_t floor = continuing_classic
        ? SCRIPT_ADMISSION_WORK_FLOOR_BYTES
        : script_admission_work_reserve(
              unit_bytes, SCRIPT_ADMISSION_DYNAMIC_HEAP_MULTIPLIER,
              SCRIPT_ADMISSION_EXECUTION_RESERVE_BYTES);
    /* A new script whose unit (the compile admitted now: the whole script,
       a lazy bundle's largest factory, or a loader statement) is at least
       SCRIPT_HEAVY_UNIT_BYTES must also leave the memory stop rule's
       headroom beside its compile
       (SCRIPT_ADMISSION_MEMORY_STOP_HEADROOM_BYTES): a refusal anywhere in
       its first run with less left stops the realm, and the scripts the
       page already runs with it. Refused here, it fails alone, as an error
       event on its element. Smaller scripts are left to the heap: their
       first runs rarely need much, and a page living under the headroom
       still runs them (refusing them all cost a census page dozens of small
       scripts and changed no frame). A continued classic script was
       admitted whole. */
    size_t reserve = floor;
    if (!continuing_classic && unit_bytes >= SCRIPT_HEAVY_UNIT_BYTES
        && reserve < SCRIPT_ADMISSION_MEMORY_STOP_HEADROOM_BYTES)
        reserve = SCRIPT_ADMISSION_MEMORY_STOP_HEADROOM_BYTES;
    size_t obtainable_before = script_runtime_heap_obtainable(runtime);
    bool admitted = dynamic_compile_fits(runtime, working_bytes, reserve);
    if (admitted) {
        /* Admitted. When the source and its reserve do not fit the heap's
           current limit, collect before growing it, paced like every
           other compile-pressure collection (js_rt_compile_source_type):
           only while growth cannot cover them, or once enough has been
           allocated since the last collection to pay for it
           (js_rt_gc_due). A growable realm sits near its limit, so an
           unpaced collection here ran before almost every dynamic
           script, each a full mark that freed nothing. */
        size_t source_reserve = unit_bytes > floor ? unit_bytes : floor;
        size_t current = script_runtime_heap_remaining(runtime);
        size_t heap = obtainable_before;
        bool tight = unit_bytes > current
            || source_reserve > current - unit_bytes;
        bool growth_short = budget_pressure_required(
                runtime->budget, unit_bytes, source_reserve)
            || unit_bytes > heap || source_reserve > heap - unit_bytes;
        if (tight && (growth_short || js_rt_gc_due(runtime)))
            (void) script_runtime_collect_and_trim(runtime);
    } else {
        /* The last resort before refusing the compile: a collection, which
           would otherwise end in this refusal, so it is not paced
           (js_rt_gc_due); only a heap that has allocated nothing since its
           last collection skips it, as it would free nothing. Then the
           session's cached responses, for only the page Budget still
           short, and none when Budget cannot raise the heap. */
        if (runtime->heap_collections == 0
            || script_runtime_heap_used(runtime) > runtime->heap_live_after_gc)
            (void) script_runtime_collect_and_trim(runtime);
        if (!dynamic_compile_fits(runtime, working_bytes, reserve)) {
            size_t wanted = working_bytes > SIZE_MAX - reserve
                ? SIZE_MAX : working_bytes + reserve;
            (void) js_rt_reclaim_cached_responses_for_heap(runtime, wanted);
        }
        admitted = dynamic_compile_fits(runtime, working_bytes, reserve);
    }
#ifndef TILEFINCH_NO_TRACE
    if (tilefinch_trace_script_failures()) {
        fprintf(stderr,
                "dynamic-script-admission unit=%zu working=%zu reserve=%zu "
                "obtainable=%zu/%zu budget-free=%zu admitted=%s\n",
                unit_bytes, working_bytes, reserve, obtainable_before,
                script_runtime_heap_obtainable(runtime),
                budget_remaining(runtime->budget), admitted ? "yes" : "no");
    }
#endif
    return admitted;
}

static void dynamic_source_lease_release(void *opaque)
{
    browser_shared_body_release((BrowserSharedBody *) opaque);
}

typedef struct {
    ScriptDynamicTask *task;
    BrowserSharedBody *body;
    uint64_t sequence;
} DynamicSourceOwner;

static void dynamic_task_source_release(void *opaque)
{
    DynamicSourceOwner *owner = opaque;
    if (owner->task->sequence != owner->sequence
        || owner->task->source_body != owner->body) return;
    browser_shared_body_release(owner->body);
    owner->task->source_body = NULL;
}

/* A dynamic classic script's body may go while it runs
   (script_runtime_offer_source_release). */
static bool dynamic_evaluate_classic_releasing(
    ScriptRuntime *runtime, ScriptDynamicTask *task, lxb_dom_node_t *node,
    const char *source, const char *source_url)
{
    DynamicSourceOwner owner = {
        .task = task, .body = task->source_body, .sequence = task->sequence
    };
    if (owner.body != NULL)
        script_runtime_offer_source_release(
            runtime, dynamic_task_source_release, &owner);
    bool evaluated = js_rt_evaluate_external_classic_dynamic(
        runtime, node, source, task->source_length, source_url,
        task->response_no_store);
    (void) script_runtime_withdraw_source_release(runtime);
    return evaluated;
}

static bool dynamic_runtime_failure_is_fatal(const ScriptRuntime *runtime,
                                             size_t failures_before)
{
    if (runtime == NULL) return true;
    return runtime->watchdog.interrupted
        || runtime->document_refresh_failed_after_mutation
        || runtime->budget->failure_count != failures_before;
}

static bool dynamic_ordered_blocked(const DomBridge *bridge,
                                    const ScriptDynamicTask *candidate)
{
    if (bridge == NULL || candidate == NULL || !candidate->ordered) {
        return false;
    }
    for (size_t i = 0; i < bridge->dynamic_capacity; i++) {
        const ScriptDynamicTask *task = js_rt_dynamic_slot(bridge, i);
        if (task->active && task->ordered
            && task->sequence < candidate->sequence) return true;
    }
    return false;
}

bool js_rt_dynamic_classic_continuation_pending(
    const ScriptRuntime *runtime)
{
    if (runtime == NULL) return false;
    const DomBridge *bridge = &runtime->bridge;
    for (size_t i = 0; i < bridge->dynamic_capacity; i++) {
        const ScriptDynamicTask *task = js_rt_dynamic_slot(bridge, i);
        if (task->active && task->success
            && task->state == SCRIPT_DYNAMIC_READY
            && task->resource_loader_plan.statement_count != 0
            && task->resource_loader_preflight_statement > 0
            && task->resource_loader_statement
                   < task->resource_loader_plan.statement_count) {
            return true;
        }
    }
    return false;
}

bool js_rt_dynamic_execute_ready(ScriptRuntime *runtime,
                           size_t completion_budget,
                           size_t *completed_out)
{
    if (completed_out != NULL) *completed_out = 0;
    DomBridge *bridge = &runtime->bridge;
    size_t maximum = completion_budget;
    size_t completed = 0;
    while (completed < maximum) {
        ScriptDynamicTask *selected = NULL;
        for (size_t i = 0; i < bridge->dynamic_capacity; i++) {
            ScriptDynamicTask *task = js_rt_dynamic_slot(bridge, i);
            if (!task->active || task->state != SCRIPT_DYNAMIC_READY) {
                continue;
            }
            if (js_rt_heavy_gate_holds(runtime, task)) continue;
            if (dynamic_ordered_blocked(bridge, task)) {
                if (bridge->result != NULL) {
                    js_rt_saturating_add_size(
                        &bridge->result->dynamic_scripts_ordered_waits, 1);
                }
                continue;
            }
            if (selected == NULL || task->sequence < selected->sequence) {
                selected = task;
            }
        }
        if (selected == NULL) break;
        size_t node_slot = 0;
        lxb_dom_node_t *selected_node =
            js_rt_bridge_node_slot_for_handle(
                bridge, selected->node_handle, &node_slot)
                ? bridge->nodes[node_slot] : NULL;
        if (selected_node == NULL) {
            /* Destructive DOM replacement can free a script element while
               its request is pending.  The generation mismatch is the only
               safe fact left: do not re-register or dereference the retained
               raw address, execute its body, or synthesize an event for it.
               A detached element retained by author JavaScript remains valid
               and, per HTML's preparation semantics, still executes. */
            if (bridge->result != NULL) {
                js_rt_saturating_add_size(
                    &bridge->result->dynamic_scripts_completed, 1);
            }
            js_rt_dynamic_task_clear(bridge, selected, false, false);
            completed++;
            continue;
        }
        bool fatal = false;
        if (!selected->success) {
            if (tilefinch_trace_script_failures()) {
                fprintf(stderr,
                        "dynamic-script-ready-failure url=\"%s\" "
                        "sequence=%llu module=%s state=%d\n",
                        selected->request_url == NULL
                            ? "" : selected->request_url,
                        (unsigned long long) selected->sequence,
                        selected->module ? "yes" : "no",
                        (int) selected->state);
            }
            const char *previous_source =
                runtime->promise_rejection_state.active_source;
            runtime->promise_rejection_state.active_source =
                selected->request_url == NULL
                    ? "<dynamic-script-admission>" : selected->request_url;
            size_t failures_before = runtime->budget->failure_count;
            bool dispatched = script_runtime_dispatch_node(
                runtime, selected_node, "error", NULL);
            runtime->promise_rejection_state.active_source = previous_source;
            fatal = !dispatched && dynamic_runtime_failure_is_fatal(
                runtime, failures_before);
            if (bridge->result != NULL) {
                js_rt_saturating_add_size(
                    &bridge->result->dynamic_scripts_failed, 1);
            }
        } else {
            const char *source = selected->source_length == 0
                ? "" : (const char *) selected->source_body->data;
            const char *source_url = selected->response_url == NULL
                ? selected->request_url : selected->response_url;
            if (!selected->resource_timing_recorded) {
                selected->resource_timing_recorded = true;
                selected->resource_timing.content_type =
                    selected->resource_timing_content_type;
                (void) script_runtime_record_resource_timing_details(
                    runtime, source_url, "script",
                    &selected->resource_timing);
            }
            ScriptLazyWebpackPlan lazy_plan;
            /* The planner, or a bundle record of exactly these bytes. */
            bool has_lazy_plan = selected->source_body != NULL
                && script_runtime_lazy_webpack_plan_eligible(
                       runtime, runtime->budget, selected->request_url,
                       source, selected->source_length, selected->module,
                       &lazy_plan);
            bool resource_loader_preflight =
                selected->resource_loader_plan.statement_count != 0
                && selected->resource_loader_preflight_statement
                       < selected->resource_loader_plan.statement_count;
            size_t resource_loader_index = resource_loader_preflight
                ? selected->resource_loader_preflight_statement
                : selected->resource_loader_statement;
            const ScriptResourceLoaderStatement *resource_loader_statement =
                resource_loader_index
                      < selected->resource_loader_plan.statement_count
                    ? &selected->resource_loader_plan
                           .statements[resource_loader_index]
                    : NULL;
            size_t working_bytes =
                resource_loader_statement != NULL
                    ? resource_loader_statement->source_length
                    : (has_lazy_plan
                        ? lazy_plan.largest_factory_bytes
                        : selected->source_length);
            if (!dynamic_admit_compile(runtime, working_bytes,
                    selected->resource_loader_statement != 0)) {
                if (has_lazy_plan) {
                    script_lazy_webpack_plan_destroy(&lazy_plan);
                }
                const char *previous_source =
                    runtime->promise_rejection_state.active_source;
                runtime->promise_rejection_state.active_source =
                    source_url == NULL
                        ? "<dynamic-script-compile-admission>" : source_url;
                size_t failures_before = runtime->budget->failure_count;
                bool dispatched = script_runtime_dispatch_node(
                    runtime, selected_node, "error", NULL);
                runtime->promise_rejection_state.active_source =
                    previous_source;
                fatal = !dispatched
                    && dynamic_runtime_failure_is_fatal(
                           runtime, failures_before);
                if (bridge->result != NULL) {
                    js_rt_saturating_add_size(
                        &bridge->result->dynamic_scripts_failed, 1);
                }
            } else {
                size_t failures_before = runtime->budget->failure_count;
                bool handled = false;
                if (selected->resource_loader_plan.statement_count != 0) {
                    size_t index = resource_loader_index;
                    const ScriptResourceLoaderStatement *statement =
                        resource_loader_statement;
                    bool final_segment = !resource_loader_preflight
                        && statement != NULL
                        && index + 1
                             == selected->resource_loader_plan.statement_count;
                    bool evaluated = statement != NULL
                        && statement->source_offset
                               <= selected->source_length
                        && statement->source_length
                               <= selected->source_length
                                    - statement->source_offset
                        && statement->source_length
                               < selected->resource_loader_source_capacity;
                    if (evaluated) {
                        memcpy(
                            selected->resource_loader_source,
                            source + statement->source_offset,
                            statement->source_length);
                        selected->resource_loader_source[
                            statement->source_length] = '\0';
                    }
                    evaluated = evaluated
                        && (resource_loader_preflight
                            ? js_rt_preflight_external_classic_segment(
                                  runtime, selected_node,
                                  selected->resource_loader_source,
                                  statement->source_length, source_url,
                                  index, selected->response_no_store)
                            : js_rt_evaluate_external_classic_segment(
                               runtime, selected_node,
                               selected->resource_loader_source,
                               statement->source_length, source_url,
                               index, selected->response_no_store,
                               final_segment));
                    if (evaluated && final_segment
                        && selected->resource_loader_plan
                               .statement_source_bytes
                               <= selected->source_length) {
                        /*
                         * Segment evaluation accounts for the bytes actually
                         * compiled on every successful turn. On final
                         * success, include the comments and whitespace
                         * between registrations so whole-script telemetry
                         * retains its established meaning.
                         */
                        js_rt_saturating_add_size(
                            &runtime->result.external_script_bytes,
                            selected->source_length
                                - selected->resource_loader_plan
                                      .statement_source_bytes);
                    }
                    fatal = !evaluated
                        && dynamic_runtime_failure_is_fatal(
                               runtime, failures_before);
                    if (!evaluated && bridge->result != NULL) {
                        js_rt_saturating_add_size(
                            &bridge->result->dynamic_scripts_failed, 1);
                    }
                    if (evaluated && resource_loader_preflight) {
                        selected->resource_loader_preflight_statement++;
                        completed++;
                        continue;
                    }
                    if (evaluated && !final_segment) {
                        selected->resource_loader_statement++;
                        completed++;
                        continue;
                    }
                    handled = true;
                } else if (has_lazy_plan && !selected->module) {
                    BrowserSharedBody *lease = browser_shared_body_retain(
                        selected->source_body);
                    if (lease != NULL) {
                        ScriptLazyBundleRecordTarget record = {
                            .request_url = selected->request_url,
                            .body = selected->source_body,
                            .no_store = selected->response_no_store
                        };
                        ScriptLazyEvaluation lazy =
                            script_runtime_evaluate_external_lazy_webpack_recorded(
                                runtime, selected_node, source,
                                selected->source_length, source_url,
                                &lazy_plan, &record, lease,
                                dynamic_source_lease_release, NULL);
                        handled = lazy != SCRIPT_LAZY_EVALUATION_FALLBACK;
                        if (!handled) browser_shared_body_release(lease);
                    }
                    script_lazy_webpack_plan_destroy(&lazy_plan);
                } else if (has_lazy_plan) {
                    script_lazy_webpack_plan_destroy(&lazy_plan);
                }
                if (!handled) {
                    bool evaluated = selected->module
                        ? script_runtime_evaluate_external_module_response(
                              runtime, selected_node, source,
                              selected->source_length, selected->request_url,
                              source_url,
                              js_rt_runtime_module_referrer_policy_text(
                                  selected->effective_referrer_policy),
                              selected->credentials,
                              selected->response_no_store, NULL)
                        : dynamic_evaluate_classic_releasing(
                              runtime, selected, selected_node, source,
                              source_url);
                    fatal = !evaluated
                        && dynamic_runtime_failure_is_fatal(
                               runtime, failures_before);
                } else {
                    fatal = dynamic_runtime_failure_is_fatal(
                        runtime, failures_before);
                }
            }
        }
        if (bridge->result != NULL) {
            js_rt_saturating_add_size(
                &bridge->result->dynamic_scripts_completed, 1);
        }
        js_rt_dynamic_task_clear(bridge, selected, false, false);
        completed++;
        if (fatal) {
            if (completed_out != NULL) *completed_out = completed;
            return false;
        }
    }
    if (completed_out != NULL) *completed_out = completed;
    return true;
}

/* Network natives; the network primitives can be replaced by tests (see
   JS_RT_NATIVE_TEST_OVERRIDABLE). */
static const JsRtNative fetch_cors_natives[] = {
    { "__tilefinchFetchSync",
      js_fetch_sync, 11, JS_RT_NATIVE_TEST_OVERRIDABLE },
    { "__tilefinchFetchAsync",
      js_fetch_async, 17, JS_RT_NATIVE_TEST_OVERRIDABLE },
    { "__tilefinchFetchPull",
      js_fetch_pull, 1, JS_RT_NATIVE_TEST_OVERRIDABLE },
    { "__tilefinchCancelNetwork",
      js_fetch_cancel, 2, JS_RT_NATIVE_TEST_OVERRIDABLE },
    { "__tilefinchCorsPreflightDecisions",
      js_cors_preflight_decisions, 0, JS_RT_NATIVE_TEST_OVERRIDABLE },
    { "__tilefinchEventSourceStart",
      js_event_source_start, 3, JS_RT_NATIVE_TEST_OVERRIDABLE },
    { "__tilefinchEventSourceClose",
      js_event_source_close, 1, JS_RT_NATIVE_TEST_OVERRIDABLE },
    { "__tilefinchWebSocketStart",
      js_websocket_start, 2, JS_RT_NATIVE_TEST_OVERRIDABLE },
    { "__tilefinchWebSocketSend",
      js_websocket_send, 3, JS_RT_NATIVE_TEST_OVERRIDABLE },
    { "__tilefinchWebSocketClose",
      js_websocket_close, 3, JS_RT_NATIVE_TEST_OVERRIDABLE },
#ifndef TILEFINCH_LIBRARY
    { "__tilefinchMultiplayerStart",
      js_multiplayer_start, 4, JS_RT_NATIVE_TEST_OVERRIDABLE },
    { "__tilefinchMultiplayerSend",
      js_multiplayer_send, 3, JS_RT_NATIVE_TEST_OVERRIDABLE },
    { "__tilefinchMultiplayerAccept",
      js_multiplayer_accept, 3, JS_RT_NATIVE_TEST_OVERRIDABLE },
    { "__tilefinchMultiplayerAddRemoteCode",
      js_multiplayer_add_remote_code, 2, JS_RT_NATIVE_TEST_OVERRIDABLE },
    { "__tilefinchMultiplayerClose",
      js_multiplayer_close, 3, JS_RT_NATIVE_TEST_OVERRIDABLE },
#endif
};

bool js_fetch_cors_install(JSContext *context, JSValue global)
{
    return JS_RT_INSTALL_NATIVES(context, global, fetch_cors_natives);
}

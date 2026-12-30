#include "fetch/fetch_internal.h"
#include "fetch/fetch_probes.h"

static void stream_record_peak(WriteContext *context, size_t bytes)
{
    if (context->metrics != NULL
        && bytes > context->metrics->peak_buffered_bytes) {
        context->metrics->peak_buffered_bytes = bytes;
    }
    if (context->pump_metrics != NULL
        && bytes > context->pump_metrics->peak_buffered_bytes) {
        context->pump_metrics->peak_buffered_bytes = bytes;
    }
}

/* Charges one delivery to the pump's quota. A delivery may exceed what was
   left (a callback the quota could not split, such as one already handed
   to the consumer); the counters stop at zero rather than wrapping, so the
   pump still reads as spent. */
static void stream_charge_pump_quota(WriteContext *context, size_t length)
{
    size_t *bytes = context->pump_bytes_remaining;
    size_t *callbacks = context->pump_callbacks_remaining;
    if (bytes != NULL) *bytes = length < *bytes ? *bytes - length : 0;
    if (callbacks != NULL && *callbacks != 0) (*callbacks)--;
}

/* What the stream consumer can take now (FetchStreamOptions.on_capacity), or
   what a body taken as it arrives may still hold unread; SIZE_MAX for any
   other buffered response or a consumer without the callback. */
size_t fetch_stream_consumer_capacity(const WriteContext *context)
{
    if (context->consumer_paced) {
        size_t window = context->maximum_bytes / 2u;
        return context->result->length < window
            ? window - context->result->length : 0;
    }
    const FetchStreamOptions *stream = context->stream;
    if (stream == NULL || stream->on_body == NULL
        || stream->on_capacity == NULL) return SIZE_MAX;
    return stream->on_capacity(stream->opaque);
}

static bool stream_deliver_chunk(WriteContext *context,
                                 const unsigned char *data, size_t length)
{
    if (length == 0) return true;
    if (context->stream == NULL || context->stream->on_body == NULL
        || !context->stream->on_body(context->stream->opaque, data, length)) {
        context->consumer_failed = true;
        return false;
    }
    if (context->capture_body != NULL
        && fwrite(data, 1, length, context->capture_body) != length) {
        context->capture_failed = true;
        return false;
    }
    context->delivered += length;
    context->result->length = context->delivered;
    if (context->metrics != NULL) {
        context->metrics->bytes_received = context->delivered;
        context->metrics->chunks_received++;
    }
    if (context->pump_quota_enabled) {
        stream_charge_pump_quota(context, length);
        if (context->pump_metrics != NULL) {
            context->pump_metrics->body_bytes += length;
            context->pump_metrics->body_callbacks++;
        }
    }
    stream_record_peak(context, length);
    return true;
}

static bool stream_stage_pending(WriteContext *context,
                                 const unsigned char *data, size_t length)
{
    if (length == 0) return true;
    size_t retained = context->pending_length >= context->pending_offset
        ? context->pending_length - context->pending_offset : 0;
    if (length > SIZE_MAX - retained) {
        context->allocation_failed = true;
        return false;
    }
    size_t needed = retained + length;
    if (retained != 0 && context->pending_offset != 0) {
        memmove(context->pending,
                context->pending + context->pending_offset, retained);
        context->pending_offset = 0;
        context->pending_length = retained;
    }
    unsigned char *pending = budget_realloc(
        context->result->budget, context->pending, needed);
    if (pending == NULL) {
        context->allocation_failed = true;
        return false;
    }
    memcpy(pending + retained, data, length);
    context->pending = pending;
    context->pending_offset = 0;
    context->pending_length = needed;
    stream_record_peak(context, needed);
    return true;
}

size_t fetch_stream_injected_boundary(const WriteContext *context,
                                       size_t wanted, bool *fault)
{
    *fault = false;
    if (context->stream == NULL) return wanted;
    const FetchStreamOptions *options = context->stream;
    size_t boundary = 0;
    if (options->cancel_after_bytes > context->delivered) {
        boundary = options->cancel_after_bytes - context->delivered;
    } else if (options->cancel_after_bytes != 0) {
        *fault = true;
        return 0;
    }
    if (options->truncate_after_bytes > context->delivered) {
        size_t remaining = options->truncate_after_bytes
                           - context->delivered;
        if (boundary == 0 || remaining < boundary) boundary = remaining;
    } else if (options->truncate_after_bytes != 0) {
        *fault = true;
        return 0;
    }
    if (boundary != 0 && wanted > boundary) {
        wanted = boundary;
        *fault = true;
    }
    return wanted;
}

void fetch_stream_mark_injected_fault(WriteContext *context)
{
    const FetchStreamOptions *options = context->stream;
    if (options != NULL && options->cancel_after_bytes != 0
        && context->delivered >= options->cancel_after_bytes) {
        context->cancelled = true;
        if (context->metrics != NULL) context->metrics->cancelled = true;
        snprintf(context->result->error, sizeof(context->result->error),
                 "injected stream cancellation at byte %zu",
                 context->delivered);
    } else {
        if (context->metrics != NULL) context->metrics->truncated = true;
        snprintf(context->result->error, sizeof(context->result->error),
                 "injected truncated response at byte %zu",
                 context->delivered);
    }
}

static bool buffered_deliver_chunk(WriteContext *context,
                                   const unsigned char *data, size_t length)
{
    FetchResult *result = context->result;
    if (length == 0) return true;
    if (result->length > SIZE_MAX - 1u
        || length > SIZE_MAX - 1u - result->length) {
        context->limit_exceeded = true;
        return false;
    }
    size_t required = result->length + length + 1u;
    if (required > result->capacity) {
        size_t capacity = result->capacity == 0 ? 4096 : result->capacity;
        while (capacity < required) {
            /* Split the 2 -> 4 MiB jump: an in-flight response should
               not spend another 2 MiB just for its first byte over 2 MiB.
               Resume the original ladder at 4 MiB. */
            const size_t mib = 1024u * 1024u;
            size_t step = (capacity == 2u * mib || capacity == 3u * mib)
                ? mib : capacity;
            size_t limit = context->maximum_bytes + 1u;
            if (capacity >= limit) return false;
            capacity = step > limit - capacity ? limit : capacity + step;
        }
        char *expanded = budget_realloc(result->budget, result->data,
                                        capacity);
        if (expanded == NULL) {
            context->allocation_failed = true;
            return false;
        }
        result->data = expanded;
        result->capacity = capacity;
    }
    memcpy(result->data + result->length, data, length);
    result->length += length;
    result->received_body_bytes = result->length;
    context->delivered = result->length;
    result->data[result->length] = '\0';
    if (context->metrics != NULL) {
        context->metrics->bytes_received = context->delivered;
        context->metrics->chunks_received++;
        context->metrics->peak_buffered_bytes = result->capacity;
    }
    if (context->pump_quota_enabled) {
        stream_charge_pump_quota(context, length);
        if (context->pump_metrics != NULL) {
            context->pump_metrics->body_bytes += length;
            context->pump_metrics->body_callbacks++;
        }
    }
    stream_record_peak(context, result->capacity);
    return true;
}

bool fetch_write_deliver_chunk(WriteContext *context,
                                const unsigned char *data, size_t length)
{
    return context->stream != NULL && context->stream->on_body != NULL
        ? stream_deliver_chunk(context, data, length)
        : buffered_deliver_chunk(context, data, length);
}

void fetch_write_context_set_effective_url(WriteContext *context,
                                            const char *wire_url)
{
    if (context == NULL || context->result == NULL) return;
    const char *logical_url = fetch_hop_logical_url(context->hop);
    const char *effective = logical_url != NULL && logical_url[0] != '\0'
        ? logical_url : wire_url;
    /* Never a cut address: a hop too long to be a response URL (a long
       redirect hop; a chain may not end on one) leaves it empty. */
    if (effective != NULL
        && strlen(effective) < sizeof(context->result->effective_url)) {
        snprintf(context->result->effective_url,
                 sizeof(context->result->effective_url), "%s", effective);
    } else if (effective != NULL) {
        context->result->effective_url[0] = '\0';
    }
}

/* The macOS system libcurl (8.7.1) breaks a multiplexed HTTP/2 connection
   whenever a callback fails one of its streams: a header or body callback
   that returns a short count, or CURLOPT_FAILONERROR's rejection of an
   error status at the end of the headers. That libcurl fails the nghttp2
   callback in progress, nghttp2_session_mem_recv() returns -902, and the
   input nghttp2 had already decoded stays in libcurl's buffer: the next read
   feeds it to nghttp2 again. A header block decoded twice inserts its fields
   into the HPACK dynamic table twice, so the client's table falls out of step
   with the server's, and every later stream on the connection decodes field
   names from the wrong entries ("content-length: <another field's value>", a
   misnamed or foreign Set-Cookie). 8.22.0, the PSP's owned transport, keeps
   a write error on its stream and resets only that stream. Versions in
   between are untested, so with any host libcurl older than 8.22.0:
   - CURLOPT_FAILONERROR stays off and fetch_receive_header rejects an error status
     itself (fetch_curl_receive_header), at the same point;
   - over HTTP/2 a callback's abort is deferred: the callbacks take and
     discard the rest of the response, and the progress callback ends the
     transfer outside nghttp2's callbacks, where libcurl resets only the
     stream; fetch_settle_deferred_abort then reports what the abort would
     have;
   - an HTTP/2 redirect body is read and discarded, up to
     FETCH_REDIRECT_DRAIN_LIMIT, before the next hop (a longer one is
     aborted, deferred as above). */
#define FETCH_REDIRECT_DRAIN_LIMIT (64u * 1024u)

#if !defined(__PSP__)
bool fetch_libcurl_breaks_http2_aborts(void)
{
    static int affected = -1;
    if (affected < 0) {
        const curl_version_info_data *info =
            curl_version_info(CURLVERSION_NOW);
        affected = info != NULL && info->version_num < 0x081600 ? 1 : 0;
    }
    return affected == 1;
}
#endif

static bool fetch_http2_abort_unsafe(CURL *easy)
{
#if defined(__PSP__)
    (void) easy;
    return false;
#else
    long version = 0;
    return fetch_libcurl_breaks_http2_aborts() && easy != NULL
        && curl_easy_getinfo(easy, CURLINFO_HTTP_VERSION, &version)
               == CURLE_OK
        && version == CURL_HTTP_VERSION_2_0;
#endif
}

#ifdef TILEFINCH_HAVE_BOUNDED_WOFF2
static void *fetch_brotli_alloc(void *opaque, size_t size)
{
    Budget *budget = opaque;
    return size == 0 ? NULL : budget_malloc(budget, size);
}

static void fetch_brotli_free(void *opaque, void *ptr)
{
    Budget *budget = opaque;
    if (ptr != NULL) budget_free(budget, ptr);
}

bool fetch_method_is_safe_for_brotli_retry(const char *method)
{
    return method == NULL || method[0] == '\0'
        || strcasecmp(method, "GET") == 0
        || strcasecmp(method, "HEAD") == 0;
}

void fetch_write_context_reset_brotli(WriteContext *context)
{
    if (context == NULL) return;
    if (context->brotli_decoder != NULL) {
        BrotliDecoderDestroyInstance(context->brotli_decoder);
        context->brotli_decoder = NULL;
    }
    context->brotli_decode_failed = false;
}
#else
void fetch_write_context_reset_brotli(WriteContext *context)
{
    (void) context;
}
#endif

static bool deliver_decoded_body(WriteContext *context,
                                 const unsigned char *bytes,
                                 size_t length)
{
    size_t accounted = context->pump_quota_enabled
        ? context->accepted : context->delivered;
    TF_PROBE(fetch_stream_body(context, accounted, length));
    if (accounted > context->maximum_bytes
        || length > context->maximum_bytes - accounted) {
        context->limit_exceeded = true;
        return false;
    }

    if (!context->pump_quota_enabled) {
        return fetch_write_deliver_chunk(context, bytes, length);
    }
    context->accepted += length;
    size_t deliver = length;
    if (context->pump_bytes_remaining != NULL
        && deliver > *context->pump_bytes_remaining) {
        deliver = *context->pump_bytes_remaining;
    }
    if (context->pump_callbacks_remaining != NULL
        && *context->pump_callbacks_remaining == 0) deliver = 0;
    /* Staged bytes go first; a full consumer takes what fits. */
    if (context->pending_offset < context->pending_length) {
        deliver = 0;
    } else if (deliver != 0) {
        size_t room = fetch_stream_consumer_capacity(context);
        if (deliver > room) deliver = room;
    }
    bool injected_fault = false;
    deliver = fetch_stream_injected_boundary(context, deliver, &injected_fault);
    bool quota_split = deliver < length && !injected_fault;
    if (quota_split
        && !stream_stage_pending(
            context, bytes + deliver, length - deliver)) return false;
    if (deliver != 0 && !fetch_write_deliver_chunk(context, bytes, deliver))
        return false;
    if (injected_fault) {
        fetch_stream_mark_injected_fault(context);
        return false;
    }
    return true;
}

size_t fetch_receive_data(char *data, size_t size, size_t count, void *opaque)
{
    WriteContext *context = opaque;
    FetchResult *result = context->result;
    if (size != 0 && count > SIZE_MAX / size) return 0;
    size_t received = size * count;
    /* A redirect representation is never page-visible.  Stop the transfer at
       its first body byte so a slow or unbounded redirect body cannot consume
       the request deadline; the easy and multi drivers recognize this one
       internal write abort and immediately advance the validated hop. Where
       that abort would break a shared HTTP/2 connection
       (fetch_http2_abort_unsafe), up to FETCH_REDIRECT_DRAIN_LIMIT bytes
       are read and discarded instead, and a larger body is aborted all the
       same. */
    if (context->redirect_response) {
        if (context->redirect_drain
            && received <= FETCH_REDIRECT_DRAIN_LIMIT
                               - context->redirect_drained_bytes) {
            context->redirect_drained_bytes += received;
            return received;
        }
        context->redirect_callback_aborted = true;
        return 0;
    }
    if (context->interim_response) {
        return received;
    }
    if (context->easy != NULL) {
        char *effective = NULL, *content_type = NULL;
        (void) curl_easy_getinfo(context->easy, CURLINFO_RESPONSE_CODE,
                                &result->status_code);
        (void) curl_easy_getinfo(context->easy, CURLINFO_EFFECTIVE_URL,
                                &effective);
        (void) curl_easy_getinfo(context->easy, CURLINFO_CONTENT_TYPE,
                                &content_type);
        fetch_write_context_set_effective_url(context, effective);
        if (content_type != NULL) {
            snprintf(result->content_type, sizeof(result->content_type),
                     "%s", content_type);
        }
    }
#ifdef TILEFINCH_HAVE_BOUNDED_WOFF2
    if (context->decode_brotli) {
        if (context->response_encoding_other) {
            context->brotli_decode_failed = true;
            return 0;
        }
        if (context->response_encoding_brotli) {
            if (context->brotli_decoder == NULL) {
                context->brotli_decoder = BrotliDecoderCreateInstance(
                    fetch_brotli_alloc, fetch_brotli_free, result->budget);
                if (context->brotli_decoder == NULL) {
                    context->allocation_failed = true;
                    return 0;
                }
            }
            const uint8_t *next_in = (const uint8_t *) data;
            size_t avail_in = received;
            size_t decoded_since_yield = 0;
            uint8_t out_buf[4096];
            for (;;) {
                uint8_t *next_out = out_buf;
                size_t avail_out = sizeof(out_buf);
                BrotliDecoderResult dec = BrotliDecoderDecompressStream(
                    context->brotli_decoder, &avail_in, &next_in,
                    &avail_out, &next_out, NULL);
                size_t produced = sizeof(out_buf) - avail_out;
                if (produced != 0) {
                    if (!deliver_decoded_body(context, out_buf, produced)) {
                        return 0;
                    }
                    decoded_since_yield += produced;
                    if (decoded_since_yield >= 32768u) {
                        decoded_since_yield = 0;
                        if (!tilefinch_platform_cooperate(
                                "fetch-brotli-decode", result->received_body_bytes)) {
                            context->cancelled = true;
                            return 0;
                        }
                    }
                }
                if (dec == BROTLI_DECODER_RESULT_ERROR) {
                    context->brotli_decode_failed = true;
                    return 0;
                }
                if (dec == BROTLI_DECODER_RESULT_SUCCESS) break;
                if (dec == BROTLI_DECODER_RESULT_NEEDS_MORE_INPUT
                    && avail_in == 0) break;
                if (dec == BROTLI_DECODER_RESULT_NEEDS_MORE_OUTPUT) continue;
                if (avail_in == 0 && produced == 0) break;
            }
            return received;
        }
    }
#endif
    return deliver_decoded_body(
        context, (const unsigned char *) data, received) ? received : 0;
}

void fetch_copy_header_value(char *output, size_t capacity,
                              const char *value, size_t length)
{
    while (length != 0 && (*value == ' ' || *value == '\t')) {
        value++; length--;
    }
    while (length != 0 && (value[length - 1] == '\r'
                            || value[length - 1] == '\n'
                            || isspace((unsigned char) value[length - 1]))) {
        length--;
    }
    if (length >= capacity) length = capacity - 1;
    memcpy(output, value, length);
    output[length] = '\0';
}

/* `line` is a status line from its status on. */
void fetch_copy_status_text(char *output, size_t capacity, const char *line,
                            size_t length)
{
    const char *space = memchr(line, ' ', length);
    output[0] = '\0';
    if (space == NULL) return;
    length -= (size_t) (space - line);
    if (length > capacity + 2u) return;
    fetch_copy_header_value(output, capacity, space, length);
}

bool fetch_append_header_list_value(char *output, size_t capacity,
                                     const char *value, size_t length)
{
    while (length != 0 && (*value == ' ' || *value == '\t')) {
        value++;
        length--;
    }
    while (length != 0
           && (value[length - 1] == '\r' || value[length - 1] == '\n'
               || isspace((unsigned char) value[length - 1]))) {
        length--;
    }
    if (length == 0) return true;
    size_t used = strlen(output);
    size_t separator = used == 0 ? 0 : 2;
    if (capacity == 0 || used >= capacity
        || separator > capacity - used - 1
        || length > capacity - used - separator - 1) {
        return false;
    }
    if (separator != 0) {
        output[used++] = ',';
        output[used++] = ' ';
    }
    memcpy(output + used, value, length);
    output[used + length] = '\0';
    return true;
}

void fetch_reset_response_metadata(FetchResult *result)
{
    result->status_code = 0;
    result->effective_url[0] = '\0';
    result->content_type[0] = '\0';
    result->etag[0] = '\0';
    result->last_modified[0] = '\0';
    result->status_text[0] = '\0';
    result->cf_mitigated[0] = '\0';
    result->accept_ch[0] = '\0';
    result->critical_ch[0] = '\0';
    result->server[0] = '\0';
    result->cf_ray[0] = '\0';
    result->tls_version[0] = '\0';
    result->tls_peer_issuer[0] = '\0';
    result->redirect_origin_tainted = false;
    fetch_response_security_metadata_reset(&result->security);
    result->response_referrer_policy[0] = '\0';
    result->response_referrer_policy_header_present = false;
    result->response_referrer_policy_metadata_valid = true;
    result->response_security_headers_truncated = false;
    result->set_cookies_truncated = false;
    result->response_headers_length = 0;
    result->response_headers[0] = '\0';
}

static bool remember_response_cookie_urls(WriteContext *context,
                                          const char *response_url)
{
    FetchResult *result = context->result;
    /* A redirect hop's address may be long, and its cookies are its own. */
    if (response_url == NULL || response_url[0] == '\0'
        || strlen(response_url) >= TILEFINCH_URL_LONG_LIMIT) {
        return result->set_cookie_count == context->response_cookie_start;
    }
    size_t length = strlen(response_url);
    for (size_t i = context->response_cookie_start;
         i < result->set_cookie_count; i++) {
        if (result->set_cookie_urls[i] != NULL) continue;
        char *copy = budget_malloc(result->budget, length + 1);
        if (copy == NULL) {
            context->allocation_failed = true;
            return false;
        }
        memcpy(copy, response_url, length + 1);
        result->set_cookie_urls[i] = copy;
    }
    return true;
}

bool fetch_response_header_value(const FetchResult *result,
                                 const char *name,
                                 char *output, size_t output_size)
{
    if (result == NULL || name == NULL || output == NULL
        || output_size == 0) return false;
    output[0] = '\0';
    size_t name_length = strlen(name);
    size_t offset = 0;
    while (offset < result->response_headers_length) {
        const char *line = result->response_headers + offset;
        const char *newline = memchr(
            line, '\n', result->response_headers_length - offset);
        size_t length = newline == NULL
            ? result->response_headers_length - offset
            : (size_t) (newline - line);
        const char *colon = memchr(line, ':', length);
        if (colon != NULL && (size_t) (colon - line) == name_length
            && strncasecmp(line, name, name_length) == 0) {
            fetch_copy_header_value(output, output_size, colon + 1,
                              length - (size_t) (colon + 1 - line));
            return true;
        }
        offset += length + (newline == NULL ? 0 : 1);
    }
    return false;
}

/* fetch_response_header_value() for a value that must arrive whole: false
   when the header is absent or its value does not fit `output`, which is
   then empty. A redirect target cut short is another URL. */
bool fetch_response_header_whole_value(const FetchResult *result,
                                        const char *name, char *output,
                                        size_t output_size)
{
    output[0] = '\0';
    size_t name_length = strlen(name);
    size_t offset = 0;
    while (offset < result->response_headers_length) {
        const char *line = result->response_headers + offset;
        const char *newline = memchr(
            line, '\n', result->response_headers_length - offset);
        size_t length = newline == NULL
            ? result->response_headers_length - offset
            : (size_t) (newline - line);
        const char *colon = memchr(line, ':', length);
        if (colon != NULL && (size_t) (colon - line) == name_length
            && strncasecmp(line, name, name_length) == 0) {
            const char *value = colon + 1;
            size_t value_length = length - (size_t) (value - line);
            while (value_length != 0 && (*value == ' ' || *value == '\t')) {
                value++;
                value_length--;
            }
            while (value_length != 0
                   && isspace((unsigned char) value[value_length - 1]))
                value_length--;
            if (value_length >= output_size) return false;
            memcpy(output, value, value_length);
            output[value_length] = '\0';
            return true;
        }
        offset += length + (newline == NULL ? 0 : 1);
    }
    return false;
}

static bool response_header_single_value(
    const FetchResult *result, const char *name, char *output,
    size_t output_size, bool *present)
{
    if (output == NULL || output_size == 0 || present == NULL) return false;
    output[0] = '\0';
    *present = false;
    if (result == NULL || name == NULL) return false;
    size_t name_length = strlen(name);
    size_t offset = 0;
    while (offset < result->response_headers_length) {
        const char *line = result->response_headers + offset;
        const char *newline = memchr(
            line, '\n', result->response_headers_length - offset);
        size_t length = newline == NULL
            ? result->response_headers_length - offset
            : (size_t) (newline - line);
        const char *colon = memchr(line, ':', length);
        if (colon != NULL && (size_t) (colon - line) == name_length
            && strncasecmp(line, name, name_length) == 0) {
            /* These policy fields are singletons. A combined or duplicated
               value is invalid and therefore contributes no authority. */
            if (*present) return false;
            *present = true;
            const char *value = colon + 1;
            size_t value_length = length - (size_t) (value - line);
            while (value_length != 0
                   && (*value == ' ' || *value == '\t')) {
                value++;
                value_length--;
            }
            while (value_length != 0
                   && (value[value_length - 1] == '\r'
                       || value[value_length - 1] == '\n'
                       || isspace((unsigned char)
                                  value[value_length - 1]))) {
                value_length--;
            }
            if (value_length == 0 || value_length >= output_size) {
                return false;
            }
            memcpy(output, value, value_length);
            output[value_length] = '\0';
        }
        offset += length + (newline == NULL ? 0 : 1);
    }
    return true;
}

static bool resource_final_same_site(
    const TilefinchRequestContext *context, const char *response_url)
{
    if (context == NULL || context->initiator_opaque
        || context->initiator_url == NULL || response_url == NULL) {
        return false;
    }
    char initiator_site[TILEFINCH_ORIGIN_SERIALIZED_LIMIT];
    char response_site[TILEFINCH_ORIGIN_SERIALIZED_LIMIT];
    return tilefinch_url_site_key(
               context->initiator_url, initiator_site,
               sizeof(initiator_site))
        && tilefinch_url_site_key(
               response_url, response_site, sizeof(response_site))
        && strcmp(initiator_site, response_site) == 0;
}

static bool fetch_resource_grant_create_internal(
    const FetchResult *result, const TilefinchRequestContext *context,
    const TilefinchResourceGrant *previous_grant,
    bool cors_validated, bool mime_matches_destination,
    bool require_strict_mime, TilefinchResourceGrant *grant,
    TilefinchResourceDeniedReason *denied_reason)
{
    if (grant != NULL) memset(grant, 0, sizeof(*grant));
    if (denied_reason != NULL) {
        *denied_reason = TILEFINCH_RESOURCE_DENIED_CONTEXT;
    }
    const char *response_url = result == NULL ? NULL : result->effective_url;
    TilefinchUrl parsed_response;
    if (result == NULL || context == NULL || grant == NULL
        || !tilefinch_request_context_valid(context)
        || response_url == NULL || response_url[0] == '\0'
        || !tilefinch_url_parse(response_url, &parsed_response)) {
        return false;
    }
    TilefinchRequestContext final_context = *context;
    final_context.target_url = response_url;
    if (!tilefinch_request_context_valid(&final_context)) return false;

    bool same_origin = tilefinch_request_same_origin(&final_context);
    bool same_site = resource_final_same_site(&final_context, response_url);
    if (final_context.mode == TILEFINCH_REQUEST_MODE_SAME_ORIGIN
        && !same_origin) return false;
    if (final_context.mode == TILEFINCH_REQUEST_MODE_CORS
        && !same_origin && !cors_validated) return false;
    if ((result->security.version
             == FETCH_RESPONSE_SECURITY_METADATA_VERSION
         && result->security.snapshot_truncated)
        || (result->security.version == 0
            && result->response_security_headers_truncated)) {
        if (denied_reason != NULL) {
            *denied_reason =
                TILEFINCH_RESOURCE_DENIED_TRUNCATED_SECURITY_HEADER;
        }
        return false;
    }

    bool typed = result->security.version
        == FETCH_RESPONSE_SECURITY_METADATA_VERSION;
    bool nosniff_present = false;
    bool nosniff = false;
    bool nosniff_invalid = false;
    if (typed) {
        nosniff_present = result->security.nosniff_state
            != FETCH_SECURITY_FIELD_ABSENT;
        nosniff_invalid = nosniff_present
            && result->security.nosniff_state != FETCH_SECURITY_FIELD_VALID;
        nosniff = nosniff_present ? result->security.nosniff
            : previous_grant != NULL && previous_grant->nosniff;
    } else {
        char nosniff_value[32];
        bool valid = response_header_single_value(
            result, "x-content-type-options", nosniff_value,
            sizeof(nosniff_value), &nosniff_present);
        nosniff_invalid = nosniff_present
            && (!valid || strcasecmp(nosniff_value, "nosniff") != 0);
        nosniff = nosniff_present ? !nosniff_invalid
            : previous_grant != NULL && previous_grant->nosniff;
    }
    if (nosniff_invalid) {
        if (denied_reason != NULL) {
            *denied_reason =
                TILEFINCH_RESOURCE_DENIED_MALFORMED_SECURITY_HEADER;
        }
        return false;
    }

    bool corp_present = false;
    bool corp_invalid = false;
    TilefinchCrossOriginResourcePolicy corp = TILEFINCH_CORP_UNSPECIFIED;
    if (typed) {
        corp_present = result->security.corp_state
            != FETCH_SECURITY_FIELD_ABSENT;
        corp_invalid = corp_present
            && result->security.corp_state != FETCH_SECURITY_FIELD_VALID;
        if (!corp_invalid && corp_present) corp = result->security.corp;
    } else {
        char corp_value[32];
        bool valid = response_header_single_value(
            result, "cross-origin-resource-policy", corp_value,
            sizeof(corp_value), &corp_present);
        if (!valid && corp_present) corp_invalid = true;
        else if (valid && corp_present) {
            if (strcasecmp(corp_value, "same-origin") == 0) {
                corp = TILEFINCH_CORP_SAME_ORIGIN;
            } else if (strcasecmp(corp_value, "same-site") == 0) {
                corp = TILEFINCH_CORP_SAME_SITE;
            } else if (strcasecmp(corp_value, "cross-origin") == 0) {
                corp = TILEFINCH_CORP_CROSS_ORIGIN;
            } else {
                corp_invalid = true;
            }
        }
    }
    if (corp_invalid) {
        if (denied_reason != NULL) {
            *denied_reason =
                TILEFINCH_RESOURCE_DENIED_MALFORMED_SECURITY_HEADER;
        }
        return false;
    } else if (previous_grant != NULL) {
        if (!corp_present) corp = previous_grant->corp;
    }

    bool subresource = final_context.destination
            != TILEFINCH_DESTINATION_DOCUMENT
        && final_context.destination != TILEFINCH_DESTINATION_FRAME
        && final_context.destination != TILEFINCH_DESTINATION_FETCH;
    bool cors_authorized = same_origin
        || (final_context.mode == TILEFINCH_REQUEST_MODE_CORS
            && cors_validated);
    bool corp_allowed = true;
    if (subresource && !cors_authorized) {
        if (corp == TILEFINCH_CORP_SAME_ORIGIN) {
            corp_allowed = same_origin;
        } else if (corp == TILEFINCH_CORP_SAME_SITE) {
            corp_allowed = same_site;
        }
    }
    if (!corp_allowed) {
        if (denied_reason != NULL) {
            *denied_reason = TILEFINCH_RESOURCE_DENIED_CORP;
        }
        return false;
    }

    bool strict_mime = require_strict_mime
        || (nosniff
            && (final_context.destination == TILEFINCH_DESTINATION_SCRIPT
                || final_context.destination
                       == TILEFINCH_DESTINATION_STYLE));
    if (strict_mime && !mime_matches_destination) {
        if (denied_reason != NULL) {
            *denied_reason = TILEFINCH_RESOURCE_DENIED_MIME;
        }
        return false;
    }

    *grant = (TilefinchResourceGrant) {
        .destination = final_context.destination,
        .mode = final_context.mode,
        .credentials = final_context.credentials,
        .corp = corp,
        .initiator_opaque = final_context.initiator_opaque,
        .final_same_origin = same_origin,
        .final_same_site = same_site,
        .cors_validated = cors_authorized,
        .nosniff = nosniff,
        .mime_validated = strict_mime
    };
    if (denied_reason != NULL) {
        *denied_reason = TILEFINCH_RESOURCE_DENIED_NONE;
    }
    return true;
}

bool fetch_resource_grant_create(
    const FetchResult *result, const TilefinchRequestContext *context,
    bool cors_validated, bool mime_matches_destination,
    bool require_strict_mime, TilefinchResourceGrant *grant,
    TilefinchResourceDeniedReason *denied_reason)
{
    return fetch_resource_grant_create_internal(
        result, context, NULL, cors_validated, mime_matches_destination,
        require_strict_mime, grant, denied_reason);
}

bool fetch_resource_grant_revalidate_304(
    const FetchResult *result, const TilefinchRequestContext *context,
    const TilefinchResourceGrant *previous_grant, bool cors_validated,
    bool mime_matches_destination, bool require_strict_mime,
    TilefinchResourceGrant *grant,
    TilefinchResourceDeniedReason *denied_reason)
{
    if (result == NULL || result->status_code != 304
        || previous_grant == NULL || context == NULL
        || previous_grant->destination != context->destination
        || previous_grant->mode != context->mode
        || previous_grant->credentials != context->credentials
        || previous_grant->initiator_opaque != context->initiator_opaque) {
        if (grant != NULL) memset(grant, 0, sizeof(*grant));
        if (denied_reason != NULL) {
            *denied_reason = TILEFINCH_RESOURCE_DENIED_CONTEXT;
        }
        return false;
    }
    return fetch_resource_grant_create_internal(
        result, context, previous_grant, cors_validated,
        mime_matches_destination, require_strict_mime, grant,
        denied_reason);
}

typedef struct {
    char allow_origin[TILEFINCH_ORIGIN_SERIALIZED_LIMIT];
    char allow_credentials[16];
    size_t origin_fields;
    size_t credential_fields;
} FetchCorsResponsePolicy;

static bool fetch_cors_response_policy(
    const FetchResult *result, FetchCorsResponsePolicy *policy)
{
    if (result == NULL || policy == NULL) return false;
    memset(policy, 0, sizeof(*policy));
    size_t offset = 0;
    while (offset < result->response_headers_length) {
        const char *line = result->response_headers + offset;
        const char *newline = memchr(
            line, '\n', result->response_headers_length - offset);
        size_t length = newline == NULL
            ? result->response_headers_length - offset
            : (size_t) (newline - line);
        const char *colon = memchr(line, ':', length);
        if (colon != NULL) {
            const char *value = colon + 1;
            const char *limit = line + length;
            while (value < limit
                   && (*value == ' ' || *value == '\t')) value++;
            while (limit > value
                   && (limit[-1] == ' ' || limit[-1] == '\t'
                       || limit[-1] == '\r')) limit--;
            size_t name_length = (size_t) (colon - line);
            size_t value_length = (size_t) (limit - value);
            char *output = NULL;
            size_t capacity = 0;
            if (fetch_header_name_equals(
                    line, name_length, "access-control-allow-origin")) {
                policy->origin_fields++;
                output = policy->allow_origin;
                capacity = sizeof(policy->allow_origin);
            } else if (fetch_header_name_equals(
                           line, name_length,
                           "access-control-allow-credentials")) {
                policy->credential_fields++;
                output = policy->allow_credentials;
                capacity = sizeof(policy->allow_credentials);
            }
            if (output != NULL) {
                if (value_length == 0 || value_length >= capacity) {
                    return false;
                }
                memcpy(output, value, value_length);
                output[value_length] = '\0';
            }
        }
        offset += length + (newline == NULL ? 0 : 1);
    }
    return true;
}

bool fetch_cors_response_allows(const FetchResult *result,
                                const char *request_origin,
                                bool credentials_included)
{
    if (request_origin == NULL || request_origin[0] == '\0'
        || result == NULL) {
        return false;
    }
    if (result->security.version
            == FETCH_RESPONSE_SECURITY_METADATA_VERSION) {
        if (result->security.allow_origin_state
                != FETCH_SECURITY_FIELD_VALID) return false;
        if (credentials_included) {
            return strcmp(result->security.allow_origin, request_origin) == 0
                && result->security.allow_credentials_state
                       == FETCH_SECURITY_FIELD_VALID
                && result->security.allow_credentials;
        }
        return strcmp(result->security.allow_origin, "*") == 0
            || strcmp(result->security.allow_origin, request_origin) == 0;
    }
    if (result->response_security_headers_truncated) return false;
    FetchCorsResponsePolicy policy;
    if (!fetch_cors_response_policy(result, &policy)
        || policy.origin_fields != 1) return false;
    if (credentials_included) {
        return strcmp(policy.allow_origin, request_origin) == 0
            && policy.credential_fields == 1
            && strcmp(policy.allow_credentials, "true") == 0;
    }
    return strcmp(policy.allow_origin, "*") == 0
        || strcmp(policy.allow_origin, request_origin) == 0;
}

bool fetch_cors_response_allows_with_cached_304(
    const FetchResult *result, const char *request_origin,
    bool credentials_included, bool cached_response_validated)
{
    if (!cached_response_validated || result == NULL
        || result->status_code != 304) {
        return fetch_cors_response_allows(
            result, request_origin, credentials_included);
    }
    if (request_origin == NULL || request_origin[0] == '\0') return false;
    if (result->security.version
            == FETCH_RESPONSE_SECURITY_METADATA_VERSION) {
        FetchSecurityFieldState origin =
            result->security.allow_origin_state;
        FetchSecurityFieldState credentials =
            result->security.allow_credentials_state;
        bool origin_allowed = origin == FETCH_SECURITY_FIELD_ABSENT;
        if (origin == FETCH_SECURITY_FIELD_VALID) {
            origin_allowed = strcmp(
                    result->security.allow_origin, request_origin) == 0
                || (!credentials_included
                    && strcmp(result->security.allow_origin, "*") == 0);
        } else if (origin != FETCH_SECURITY_FIELD_ABSENT) {
            return false;
        }
        if (!origin_allowed || !credentials_included) return origin_allowed;
        return credentials == FETCH_SECURITY_FIELD_ABSENT
            || (credentials == FETCH_SECURITY_FIELD_VALID
                && result->security.allow_credentials);
    }
    if (result->response_security_headers_truncated) return false;
    FetchCorsResponsePolicy policy;
    if (!fetch_cors_response_policy(result, &policy)) return false;

    bool origin_allowed = policy.origin_fields == 0;
    if (policy.origin_fields == 1) {
        origin_allowed = strcmp(policy.allow_origin, request_origin) == 0
            || (!credentials_included
                && strcmp(policy.allow_origin, "*") == 0);
    }
    if (!origin_allowed) return false;
    if (!credentials_included) return true;
    /* An omitted ACAC inherits the cached validated field. If the 304 sends
       one, it replaces that field in the combined response and must itself be
       the single exact credential token. */
    return policy.credential_fields == 0
        || (policy.credential_fields == 1
            && strcmp(policy.allow_credentials, "true") == 0);
}

void fetch_select_referrer_policy(const char *header,
                                   char output[
                                       FETCH_REFERRER_POLICY_LIMIT])
{
    snprintf(output, FETCH_REFERRER_POLICY_LIMIT, "%s",
             "strict-origin-when-cross-origin");
    if (header != NULL) {
        (void) fetch_update_referrer_policy_tokens(
            header, strlen(header), output);
    }
}

bool fetch_response_referrer_policy(
    const FetchResult *result, bool *header_present,
    char policy[FETCH_REFERRER_POLICY_LIMIT])
{
    if (result == NULL || header_present == NULL || policy == NULL) {
        return false;
    }
    *header_present = false;
    policy[0] = '\0';
    if (result->security.version
            == FETCH_RESPONSE_SECURITY_METADATA_VERSION) {
        if (!fetch_referrer_policy_normalized(result->security.referrer_policy)) {
            return false;
        }
        *header_present = result->security.referrer_policy_state
            != FETCH_SECURITY_FIELD_ABSENT;
        snprintf(policy, FETCH_REFERRER_POLICY_LIMIT, "%s",
                 result->security.referrer_policy);
        return true;
    }
    /* v8 replay records and a few synthetic unit-test results predate the
       direct metadata. Preserve their bounded snapshot behavior without
       allowing a modern live/v9 result to silently fall back after overflow. */
    size_t offset = 0;
    while (offset < result->response_headers_length) {
        const char *line = result->response_headers + offset;
        const char *newline = memchr(
            line, '\n', result->response_headers_length - offset);
        size_t length = newline == NULL
            ? result->response_headers_length - offset
            : (size_t) (newline - line);
        const char *colon = memchr(line, ':', length);
        if (colon != NULL
            && fetch_header_name_equals(
                line, (size_t) (colon - line), "referrer-policy")) {
            *header_present = true;
            (void) fetch_update_referrer_policy_tokens(
                colon + 1, length - (size_t) (colon + 1 - line), policy);
        }
        offset += length + (newline == NULL ? 0 : 1);
    }
    return true;
}

bool fetch_compute_referrer(const char *document_url,
                            const char *target_url,
                            const char *policy,
                            char *output, size_t output_size)
{
    if (document_url == NULL || target_url == NULL || output == NULL
        || output_size == 0) return false;
    output[0] = '\0';
    char selected[FETCH_REFERRER_POLICY_LIMIT];
    fetch_select_referrer_policy(policy, selected);
    bool same_origin = tilefinch_url_same_origin(document_url, target_url);
    bool downgrade = tilefinch_url_is_downgrade(document_url, target_url);
    bool full = false, origin = false;
    if (strcmp(selected, "no-referrer") == 0) {
        return true;
    } else if (strcmp(selected, "same-origin") == 0) {
        full = same_origin;
    } else if (strcmp(selected, "origin") == 0) {
        origin = true;
    } else if (strcmp(selected, "strict-origin") == 0) {
        origin = !downgrade;
    } else if (strcmp(selected, "origin-when-cross-origin") == 0) {
        full = same_origin;
        origin = !same_origin;
    } else if (strcmp(selected,
                      "strict-origin-when-cross-origin") == 0) {
        full = same_origin;
        origin = !same_origin && !downgrade;
    } else if (strcmp(selected, "unsafe-url") == 0) {
        full = true;
    } else {
        full = !downgrade;
    }
    if (full) {
        char normalized[TILEFINCH_URL_SERIALIZED_LIMIT];
        if (!tilefinch_url_normalize(document_url, normalized,
                                  sizeof(normalized))) return false;
        char *fragment = strchr(normalized, '#');
        if (fragment != NULL) *fragment = '\0';
        size_t length = strlen(normalized);
        if (length >= output_size) return false;
        memcpy(output, normalized, length + 1);
        return true;
    } else if (origin) {
        char serialized[TILEFINCH_ORIGIN_SERIALIZED_LIMIT];
        if (!tilefinch_url_origin(document_url, serialized,
                               sizeof(serialized))) return false;
        size_t length = strlen(serialized);
        if (length + 1 >= output_size) return false;
        memcpy(output, serialized, length);
        output[length++] = '/';
        output[length] = '\0';
        return true;
    } else {
        return true;
    }
}

size_t fetch_receive_header(char *data, size_t size, size_t count,
                             void *opaque)
{
    WriteContext *context = opaque;
    if (size != 0 && count > SIZE_MAX / size) return 0;
    size_t length = size * count;
    /* After a drained redirect's headers, libcurl hands its trailers (and
       the blank line ending them) to this callback too. They are not the
       redirect's headers: a set-cookie there is never staged. Only the next
       hop's status line is read. */
    if (context->redirect_drain
        && !(length >= 5 && strncasecmp(data, "HTTP/", 5) == 0))
        return length;
    const char *colon = memchr(data, ':', length);
    if (colon == NULL) {
        if (length >= 5 && strncasecmp(data, "HTTP/", 5) == 0) {
            fetch_reset_response_metadata(context->result);
            context->result->negotiated_http_version =
                fetch_http_version_from_status_line(data, length);
            /* The negotiated protocol version is readable only while this
               transfer still owns its connection, so sample it here rather
               than from the completed handle. */
            fetch_result_capture_tls_version(context->easy, context->result);
            if (context->metrics != NULL) {
                context->metrics->download_total_bytes = 0;
                context->metrics->downloaded_bytes = 0;
            }
            context->response_cookie_start =
                context->result->set_cookie_count;
            context->response_cookies_truncated = false;
            context->has_response_location = false;
            fetch_hop_clear_location(context->hop);
            context->redirect_response = false;
            context->redirect_callback_aborted = false;
            context->redirect_drain = false;
            context->redirect_drained_bytes = 0;
            context->interim_response = false;
#ifdef TILEFINCH_HAVE_BOUNDED_WOFF2
            context->response_encoding_brotli = false;
            context->response_encoding_other = false;
            fetch_write_context_reset_brotli(context);
#endif
            const char *space = memchr(data, ' ', length);
            if (space != NULL) {
                const char *at = space + 1;
                const char *end = data + length;
                while (at < end && (*at == ' ' || *at == '\t')) at++;
                long parsed_status = 0;
                while (at < end && *at >= '0' && *at <= '9') {
                    if (parsed_status <= 999999L) {
                        parsed_status = parsed_status * 10L + (*at - '0');
                    }
                    at++;
                }
                context->result->status_code = parsed_status;
                fetch_copy_status_text(
                    context->result->status_text,
                    sizeof(context->result->status_text), space + 1,
                    length - (size_t) (space + 1 - data));
            }
            context->interim_response =
                context->result->status_code >= 100
                && context->result->status_code < 200;
            context->headers_delivered = false;
        } else if ((length == 2 && data[0] == '\r' && data[1] == '\n')
                   || (length == 1 && data[0] == '\n')) {
            if (context->easy != NULL) {
                char *effective = NULL, *content_type = NULL;
                (void) curl_easy_getinfo(
                    context->easy, CURLINFO_RESPONSE_CODE,
                    &context->result->status_code);
                (void) curl_easy_getinfo(
                    context->easy, CURLINFO_EFFECTIVE_URL, &effective);
                (void) curl_easy_getinfo(
                    context->easy, CURLINFO_CONTENT_TYPE, &content_type);
                fetch_write_context_set_effective_url(context, effective);
                if (content_type != NULL) {
                    snprintf(context->result->content_type,
                             sizeof(context->result->content_type), "%s",
                             content_type);
                }
            }
            /* 1xx fields describe only the informational response. They
               must never enter the page-visible result or influence a
               later redirect. The transport never enables libcurl's cookie
               engine, so discarding the staged field is sufficient. */
            if (context->interim_response) {
                fetch_result_discard_cookies_from(
                    context->result, context->response_cookie_start);
                fetch_reset_response_metadata(context->result);
                context->has_response_location = false;
                fetch_hop_clear_location(context->hop);
                context->redirect_response = false;
                context->response_cookies_truncated = false;
                context->headers_delivered = false;
                return length;
            }
            const char *cookie_url = fetch_hop_wire_url(context->hop);
            if (!remember_response_cookie_urls(
                    context, cookie_url == NULL
                               ? context->result->effective_url : cookie_url)) {
                return 0;
            }
            fetch_chain_note_response(context->result, context->hop,
                                      context->response_cookie_start, true);
            long status = context->result->status_code;
            context->redirect_response = !context->single_hop
                && (status == 301 || status == 302 || status == 303
                    || status == 307 || status == 308)
                && context->has_response_location;
            if (context->response_cookies_truncated) {
                if (context->redirect_response) {
                    context->cookie_header_rejected = true;
                    context->result->chain.limit = FETCH_CHAIN_LIMIT_COOKIES;
                    snprintf(
                        context->result->error,
                        sizeof(context->result->error),
                        "redirect response exceeded the %u-cookie transport limit",
                        (unsigned) FETCH_RESPONSE_COOKIE_CAPACITY);
                    return 0;
                }
                context->result->set_cookies_truncated = true;
            }
            /* A chain may pass through an address longer than a document's
               may be, not end on one: nothing past the transport can hold
               it. (The rejection travels as the cookie-limit ones do.) */
            if (!context->redirect_response
                && fetch_hop_ends_on_long_url(context->hop)) {
                context->cookie_header_rejected = true;
                context->result->chain.limit =
                    FETCH_CHAIN_LIMIT_DOCUMENT_LENGTH;
                snprintf(context->result->error,
                         sizeof(context->result->error), "%s",
                         FETCH_LONG_DOCUMENT_ERROR);
                return 0;
            }
            if (!fetch_enforce_response_cors_policy(context)) return 0;
            if (!fetch_enforce_response_credential_policy(context)) return 0;
            if (context->redirect_response) {
                context->redirect_drain =
                    fetch_http2_abort_unsafe(context->easy);
                if (context->redirect_drain) return length;
                context->redirect_callback_aborted = true;
                return 0;
            }
            /* A streaming consumer sees the hop's timing as its headers
               arrive (Navigation Timing's connection phases are final by
               then); completion resamples it. */
            if (!context->redirect_response && !context->interim_response
                && context->stream != NULL
                && context->stream->on_headers != NULL)
                fetch_transport_timing_sample(
                    context->easy, &context->result->transport_timing);
            if (!context->redirect_response && !context->interim_response
                && context->stream != NULL
                && context->stream->on_headers != NULL
                && !context->stream->on_headers(context->stream->opaque,
                                                 context->result)) {
                context->consumer_failed = true;
                return 0;
            }
            context->headers_delivered = true;
            TF_PROBE(fetch_stream_headers(context));
            if (context->metrics != NULL) {
                context->metrics->headers_delivered = true;
            }
        }
        return length;
    }
    size_t name_length = (size_t) (colon - data);
    const char *value = colon + 1;
    size_t value_length = length - name_length - 1;
    FetchResult *result = context->result;
    bool forbidden = (name_length == 10
                      && strncasecmp(data, "set-cookie", 10) == 0)
                     || (name_length == 11
                         && strncasecmp(data, "set-cookie2", 11) == 0);
    const char *trimmed = value;
    size_t trimmed_length = value_length;
    while (trimmed_length != 0
           && (*trimmed == ' ' || *trimmed == '\t')) {
        trimmed++; trimmed_length--;
    }
    while (trimmed_length != 0
           && (trimmed[trimmed_length - 1] == '\r'
               || trimmed[trimmed_length - 1] == '\n'
               || isspace((unsigned char) trimmed[trimmed_length - 1]))) {
        trimmed_length--;
    }
#ifdef TILEFINCH_LIBRARY
    if (HOST_HTTP && name_length == 12 && !strncasecmp(data, "content-type", 12)) {
        if (trimmed_length >= sizeof(result->content_type)) return 0;
        memcpy(result->content_type, trimmed, trimmed_length);
        result->content_type[trimmed_length] = 0;
    }
#endif
    size_t required = name_length + 2 + trimmed_length + 1;
    bool stored = false;
    if (!forbidden && name_length != 0
        && required < sizeof(result->response_headers)
                      - result->response_headers_length) {
        size_t at = result->response_headers_length;
        for (size_t i = 0; i < name_length; i++) {
            result->response_headers[at++] =
                (char) tolower((unsigned char) data[i]);
        }
        result->response_headers[at++] = ':';
        result->response_headers[at++] = ' ';
        memcpy(result->response_headers + at, trimmed, trimmed_length);
        at += trimmed_length;
        result->response_headers[at++] = '\n';
        result->response_headers[at] = '\0';
        result->response_headers_length = at;
        stored = true;
    }
    (void) fetch_response_security_metadata_collect(
        &result->security, data, name_length, trimmed, trimmed_length, stored);
    snprintf(result->response_referrer_policy,
             sizeof(result->response_referrer_policy), "%s",
             result->security.referrer_policy);
    result->response_referrer_policy_header_present =
        result->security.referrer_policy_state != FETCH_SECURITY_FIELD_ABSENT;
    result->response_security_headers_truncated =
        result->security.snapshot_truncated;
    if (name_length == 4 && strncasecmp(data, "etag", 4) == 0) {
        fetch_copy_header_value(result->etag, sizeof(result->etag), value,
                          value_length);
    } else if (name_length == 13
               && strncasecmp(data, "last-modified", 13) == 0) {
        fetch_copy_header_value(result->last_modified,
                          sizeof(result->last_modified), value,
                          value_length);
    } else if (name_length == 8
               && strncasecmp(data, "location", 8) == 0) {
        /* Presence is semantically distinct from a missing field.  An empty
           Location is a valid relative reference to the current URL. The
           value is kept whole beside the header snapshot, which a long one
           may not fit. */
        context->has_response_location = true;
        if (!fetch_hop_note_location(context->hop, trimmed, trimmed_length)) {
            context->allocation_failed = true;
            return 0;
        }
    } else if (name_length == 10
               && strncasecmp(data, "set-cookie", 10) == 0) {
        if (trimmed_length >= FETCH_SET_COOKIE_LIMIT) {
            context->cookie_header_rejected = true;
            result->chain.limit = FETCH_CHAIN_LIMIT_COOKIES;
            snprintf(result->error, sizeof(result->error), "%s",
                     "response Set-Cookie exceeded 4095 bytes");
            return 0;
        }
        if (result->set_cookie_count >= FETCH_RESPONSE_COOKIE_CAPACITY) {
            /* Keep parsing so a later malformed or oversized field still
               fails.  Header completion decides whether this bounded loss is
               safe to expose (final response) or must reject (redirect). */
            context->response_cookies_truncated = true;
            return length;
        }
        char *copy = budget_malloc(result->budget, trimmed_length + 1);
        if (copy == NULL) {
            context->allocation_failed = true;
            context->cookie_header_rejected = true;
            snprintf(result->error, sizeof(result->error), "%s",
                     "response Set-Cookie exceeded shared memory budget");
            return 0;
        }
        memcpy(copy, trimmed, trimmed_length);
        copy[trimmed_length] = '\0';
        result->set_cookies[result->set_cookie_count] = copy;
        result->set_cookie_count++;
    } else if (name_length == 12
               && strncasecmp(data, "cf-mitigated", 12) == 0) {
        fetch_copy_header_value(result->cf_mitigated,
                          sizeof(result->cf_mitigated), value, value_length);
    } else if (name_length == 9
               && strncasecmp(data, "accept-ch", 9) == 0) {
        if (!fetch_append_header_list_value(
                result->accept_ch, sizeof(result->accept_ch),
                value, value_length)) {
            context->client_hint_header_rejected = true;
            snprintf(result->error, sizeof(result->error), "%s",
                     "combined Accept-CH response header exceeded 1023 bytes");
            return 0;
        }
    } else if (name_length == 11
               && strncasecmp(data, "critical-ch", 11) == 0) {
        if (!fetch_append_header_list_value(
                result->critical_ch, sizeof(result->critical_ch),
                value, value_length)) {
            context->client_hint_header_rejected = true;
            snprintf(result->error, sizeof(result->error), "%s",
                     "combined Critical-CH response header exceeded 1023 bytes");
            return 0;
        }
    } else if (name_length == 6
               && strncasecmp(data, "server", 6) == 0) {
        fetch_copy_header_value(result->server, sizeof(result->server), value,
                          value_length);
    } else if (name_length == 6
               && strncasecmp(data, "cf-ray", 6) == 0) {
        fetch_copy_header_value(result->cf_ray, sizeof(result->cf_ray), value,
                          value_length);
#ifdef TILEFINCH_HAVE_BOUNDED_WOFF2
    } else if (name_length == 16
               && strncasecmp(data, "content-encoding", 16) == 0) {
        if (trimmed_length == 0
            || (trimmed_length == 8
                && strncasecmp(trimmed, "identity", 8) == 0)) {
            /* Plain/identity leaves encoding unchanged. */
        } else if (trimmed_length == 2
                   && strncasecmp(trimmed, "br", 2) == 0
                   && !context->response_encoding_brotli
                   && !context->response_encoding_other) {
            context->response_encoding_brotli = true;
        } else {
            context->response_encoding_brotli = false;
            context->response_encoding_other = true;
        }
#endif
    }
    return length;
}

bool fetch_redirect_callback_failed(const WriteContext *context)
{
    return context == NULL
        || context->cancelled
        || context->limit_exceeded
        || context->allocation_failed
        || context->consumer_failed
        || context->capture_failed
        || context->cookie_header_rejected
        || context->client_hint_header_rejected
        || context->cors_rejected
        || context->result == NULL
        || context->result->error[0] != '\0';
}

int fetch_transfer_progress(void *opaque, curl_off_t download_total,
                             curl_off_t downloaded, curl_off_t upload_total,
                             curl_off_t uploaded)
{
    (void) upload_total; (void) uploaded;
    WriteContext *context = opaque;
    if (context->metrics != NULL) {
        if (download_total > 0) {
            uint64_t total = (uint64_t) download_total;
            context->metrics->download_total_bytes =
                total > SIZE_MAX ? SIZE_MAX : (size_t) total;
        }
        if (downloaded > 0) {
            uint64_t received = (uint64_t) downloaded;
            context->metrics->downloaded_bytes =
                received > SIZE_MAX ? SIZE_MAX : (size_t) received;
        }
    }
    if (context->cancel != NULL && context->cancel(context->cancel_opaque)) {
        context->cancelled = true;
        return 1;
    }
#if !defined(__PSP__)
    if (context->abort_deferred) return 1;
#endif
    return 0;
}

/* The callbacks libcurl calls: fetch_receive_data and fetch_receive_header, plus the
   host libcurl workarounds described at fetch_libcurl_breaks_http2_aborts.
   The PSP's libcurl needs none of them. */
#if defined(__PSP__)

long fetch_curl_fail_on_error(WriteContext *context,
                                     bool allow_http_errors)
{
    (void) context;
    return allow_http_errors ? 0L : 1L;
}
#else
/* CURLOPT_FAILONERROR's value; with an affected libcurl, off, and
   fetch_curl_receive_header rejects the error status instead. */
long fetch_curl_fail_on_error(WriteContext *context,
                                     bool allow_http_errors)
{
    context->fail_on_http_error =
        !allow_http_errors && fetch_libcurl_breaks_http2_aborts();
    return allow_http_errors || context->fail_on_http_error ? 0L : 1L;
}

/* A callback's short count, over HTTP/2 with an affected libcurl, becomes a
   deferred abort: the callback takes the bytes, and so do the callbacks
   after it, until the progress callback ends the transfer. */
static size_t fetch_defer_abort(WriteContext *context, size_t length,
                                size_t taken)
{
    if (taken == length || !fetch_http2_abort_unsafe(context->easy))
        return taken;
    context->abort_deferred = true;
    return length;
}

size_t fetch_curl_receive_data(char *data, size_t size, size_t count,
                                      void *opaque)
{
    WriteContext *context = opaque;
    if (size != 0 && count > SIZE_MAX / size) return 0;
    if (context->abort_deferred) return size * count;
    /* libcurl hands the same bytes over again once it is resumed. */
    if (context->consumer_paced
        && fetch_stream_consumer_capacity(context) == 0) {
        context->receive_paused = true;
        return CURL_WRITEFUNC_PAUSE;
    }
    return fetch_defer_abort(context, size * count,
                             fetch_receive_data(data, size, count, opaque));
}

size_t fetch_curl_receive_header(char *data, size_t size,
                                        size_t count, void *opaque)
{
    WriteContext *context = opaque;
    if (size != 0 && count > SIZE_MAX / size) return 0;
    size_t length = size * count;
    if (context->abort_deferred) return length;
    size_t taken = fetch_receive_header(data, size, count, opaque);
    /* CURLOPT_FAILONERROR rejects an error status at the same point: once
       the final response's headers, blank line included, have reached the
       header callback. */
    if (taken == length && context->fail_on_http_error
        && !context->interim_response && !context->redirect_response
        && context->result->status_code >= 400
        && ((length == 2 && data[0] == '\r' && data[1] == '\n')
            || (length == 1 && data[0] == '\n'))) {
        context->http_error_rejected = true;
        taken = 0;
    }
    return fetch_defer_abort(context, length, taken);
}

/* The scheduler's progress callback, set only with an affected libcurl. */
int fetch_deferred_abort_progress(void *opaque,
                                         curl_off_t download_total,
                                         curl_off_t downloaded,
                                         curl_off_t upload_total,
                                         curl_off_t uploaded)
{
    (void) download_total; (void) downloaded;
    (void) upload_total; (void) uploaded;
    return ((const WriteContext *) opaque)->abort_deferred ? 1 : 0;
}

/* A finished transfer's code as the abort would have left it: libcurl's
   code and message for a rejected error status, a write error for another
   deferred abort. A cancellation, or another error that ended the transfer
   first, stands. Clears the state for the transfer's next hop. */
CURLcode fetch_settle_deferred_abort(WriteContext *context,
                                            CURLcode code, char *error,
                                            size_t capacity)
{
    bool rejected = context->http_error_rejected;
    bool deferred = context->abort_deferred;
    context->http_error_rejected = false;
    context->abort_deferred = false;
    bool ended_by_abort = deferred
        ? code == CURLE_OK || code == CURLE_ABORTED_BY_CALLBACK
        : code == CURLE_WRITE_ERROR;
    if (context->cancelled || !(rejected || deferred) || !ended_by_abort)
        return code;
    if (rejected) {
        snprintf(error, capacity, "The requested URL returned error: %ld",
                 context->result->status_code);
        return CURLE_HTTP_RETURNED_ERROR;
    }
    snprintf(error, capacity, "Failure writing output to destination");
    return CURLE_WRITE_ERROR;
}
#endif

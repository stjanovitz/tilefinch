static NavigationParserCheckpointOutcome navigation_stream_body(
    void *opaque, const unsigned char *data, size_t length)
{
    NavigationDocumentStream *stream = opaque;
    if (stream == NULL) return NAVIGATION_PARSER_CHECKPOINT_HARD_FAILURE;
    stream->parser_checkpoint_outcome = NAVIGATION_PARSER_CHECKPOINT_OK;
    if (stream != NULL && stream->session != NULL
        && stream->session->performance.first_body_byte_us == 0
        && stream->started_us != 0 && length != 0) {
        stream->session->performance.first_body_byte_us =
            navigation_now_us() - stream->started_us;
    }
    /* The fetch scheduler must exist before parsing can discover preloads,
       but the realm is created at the first parser-blocking script after
       metadata scanning has resolved the page's layout viewport. */
    if (!navigation_stream_prepare_runtime(stream, false)) {
        return NAVIGATION_PARSER_CHECKPOINT_HARD_FAILURE;
    }
    /* Head/body close checkpoints are needed for progressive layout even
       when author JavaScript is disabled. The callback itself gates script
       execution on the session policy. */
    document_parser_set_element_closed_callback(
        stream->parser, navigation_stream_element_closed, stream);
    document_parser_set_inline_script_admit_callback(
        stream->parser, navigation_stream_inline_script_admit, stream);
    uint64_t started = navigation_now_us();
    /* Account the bounded feed before entering Lexbor so a close-element
       checkpoint can report the response prefix containing it. The callback
       may occur anywhere within this chunk; the value is therefore an honest
       chunk-boundary upper bound, never an invented byte offset. */
    TILEFINCH_WORK_ADD(parser_bytes, length);
    if (length > SIZE_MAX - stream->parsed_body_bytes) {
        stream->parsed_body_bytes = SIZE_MAX;
    } else {
        stream->parsed_body_bytes += length;
    }
    uint64_t preview_before =
        stream->session->performance.streaming_preview_layout_us
        + stream->session->performance.streaming_preview_paint_us
        + stream->session->performance.streaming_preview_style_refresh_us;
    if (!stream->optional_work_shed
        && budget_pressure_required(
               stream->session->budget, length, 2u * 1024u * 1024u)) {
        /* This early reservation check is also the authoritative decision
           not to spend memory on a provisional frame. Keep the established
           preview-pressure diagnostics coherent even though we never enter
           the later layout estimator. */
        preview_policy_abandon(&stream->preview_policy);
        stream->session->performance.streaming_preview_pressure_skips++;
        budget_record_pressure(
            stream->session->budget, BUDGET_PRESSURE_SPECULATION,
            length, 0u);
        navigation_stream_shed_optional_work(
            stream,
            "Optional page work stopped to finish a large document",
            true);
        if (!document_parser_discard_remaining_script_text(stream->parser)) {
            return NAVIGATION_PARSER_CHECKPOINT_HARD_FAILURE;
        }
    }
    /* The main parser must stop at an author script, but a browser preload
       scanner may inspect already-received bytes beyond that checkpoint.
       Start only fetches here; the normal DOM-derived stylesheet pipeline
       still parses and applies rules in document order. */
    tilefinch_platform_trace_step("preloads");
    navigation_stream_scan_style_preloads(stream, data, length);
    navigation_stream_launch_preloads(stream);
    navigation_stream_progress_preloads(stream, false);
    bool hard_feed_fault = navigation_test_consume_parser_checkpoint_fault(
        NAVIGATION_TEST_PARSER_FEED_HARD_FAILURE);
    tilefinch_platform_trace_step("parser-feed");
    if (hard_feed_fault
        || !document_parser_feed(
               stream->parser, (const char *) data, length)) {
        stream->parser_checkpoint_outcome =
            NAVIGATION_PARSER_CHECKPOINT_HARD_FAILURE;
        return NAVIGATION_PARSER_CHECKPOINT_HARD_FAILURE;
    }
    uint64_t preview_after =
        stream->session->performance.streaming_preview_layout_us
        + stream->session->performance.streaming_preview_paint_us
        + stream->session->performance.streaming_preview_style_refresh_us;
    uint64_t preview_elapsed = preview_after >= preview_before
        ? preview_after - preview_before : 0;
    uint64_t finished = navigation_now_us();
    uint64_t adjusted_started = preview_elapsed <= finished - started
        ? started + preview_elapsed : finished;
    uint64_t elapsed = navigation_record_slice(
        stream->session, NAVIGATION_SLICE_PARSER, adjusted_started, length);
    stream->parse_us += elapsed;
    stream->session->performance.parser_feed_us += elapsed;
    if (stream->session->performance.first_dom_us == 0) {
        lxb_dom_node_t *body = document_body_node(&stream->parser->document);
        if (body != NULL && body->first_child != NULL) {
            stream->session->performance.first_dom_us =
                navigation_now_us() - stream->started_us;
        }
    }
    tilefinch_platform_trace_step("preview-attempt");
    navigation_stream_try_pre_eof_preview(stream);
    return stream->parser_checkpoint_outcome;
}

/* Transport keys omit fragments, but parser-blocking scripts must see the
   same inherited fragment as the eventual history entry. An explicit final
   fragment (including an empty '#') takes precedence. Use scratch because
   the stream updates its document URL in place. */
static bool navigation_response_document_url(
    const char *effective, const char *requested,
    char output[NAVIGATION_URL_LIMIT])
{
    char normalized[NAVIGATION_URL_LIMIT];
    if (!tilefinch_url_normalize(effective, normalized, sizeof(normalized)))
        return false;
    const char *fragment = strchr(requested, '#');
    if (fragment != NULL && strchr(normalized, '#') == NULL) {
        size_t used = strlen(normalized), length = strlen(fragment);
        if (length >= sizeof(normalized) - used) return false;
        memcpy(normalized + used, fragment, length + 1);
    }
    memcpy(output, normalized, strlen(normalized) + 1);
    return true;
}

static bool navigation_stream_headers(void *opaque,
                                      const FetchResult *metadata)
{
    NavigationDocumentStream *stream = opaque;
    if (stream != NULL && stream->session != NULL
        && stream->session->performance.response_headers_us == 0
        && stream->started_us != 0) {
        uint64_t headers_now_us = navigation_now_us();
        stream->session->performance.response_headers_us =
            headers_now_us - stream->started_us;
        stream->response_headers_elapsed_us =
            stream->session->performance.response_headers_us;
    } else if (stream != NULL && stream->started_us != 0
               && stream->response_headers_elapsed_us == 0) {
        stream->response_headers_elapsed_us =
            navigation_now_us() - stream->started_us;
    }
    if (stream != NULL) {
        stream->response_header_timing = metadata->transport_timing;
        stream->response_status = metadata->status_code > 0
            && metadata->status_code <= UINT16_MAX
                ? (uint16_t) metadata->status_code : 0;
        snprintf(stream->next_hop_protocol,
                 sizeof(stream->next_hop_protocol), "%s",
                 fetch_http_version_name(metadata->negotiated_http_version));
        snprintf(stream->response_content_type,
                 sizeof(stream->response_content_type), "%s",
                 metadata->content_type);
        /* The transport charset ranks after a BOM and before <meta>. */
        (void) document_parser_set_transport_encoding(
            stream->parser,
            tilefinch_encoding_from_content_type(metadata->content_type));
    }
    if (metadata->effective_url[0] != '\0') {
        if (!navigation_response_document_url(metadata->effective_url,
                stream->document_url, stream->document_url)) return false;
        snprintf(stream->resource_base_url,
                 sizeof(stream->resource_base_url), "%s",
                 metadata->effective_url);
    }
    const char *security_document_url =
        metadata->effective_url[0] == '\0'
            ? stream->document_url : metadata->effective_url;
    stream->document_referrer[0] = '\0';
    if (stream->referrer_source_url[0] != '\0')
        (void) fetch_compute_referrer(
            stream->referrer_source_url, security_document_url,
            stream->initiator_referrer_policy,
            stream->document_referrer,
            sizeof(stream->document_referrer));
    bool security_snapshot_truncated =
        metadata->security.version
                == FETCH_RESPONSE_SECURITY_METADATA_VERSION
        ? metadata->security.csp_snapshot_state
              == FETCH_SECURITY_FIELD_TRUNCATED
        : metadata->response_security_headers_truncated;
    if (!tilefinch_csp_parse_response_headers(
            &stream->parser->document.content_security_policy,
            security_document_url, metadata->response_headers,
            metadata->response_headers_length,
            security_snapshot_truncated)) {
        snprintf(stream->session->last_error,
                 sizeof(stream->session->last_error),
                 "response security policy is invalid or exceeds limits");
        return false;
    }
    /* A header-delivered policy hides nonce attributes from the page. */
    if (stream->parser->document.content_security_policy.header_present)
        (void) document_nonce_hiding_enable(&stream->parser->document);
    stream->referrer_policy[0] = '\0';
    bool referrer_policy_header_present = false;
    return fetch_response_referrer_policy(
        metadata, &referrer_policy_header_present,
        stream->referrer_policy);
}

static bool navigation_stream_stall(void *opaque)
{
    NavigationDocumentStream *stream = opaque;
    if (stream->session != NULL) {
        stream->session->last_stream.parser_pauses++;
    }
    return true;
}

typedef enum {
    NAVIGATION_FINALIZE_PARSE = 0,
    NAVIGATION_FINALIZE_BUILD,
    NAVIGATION_FINALIZE_COMMIT,
    NAVIGATION_FINALIZE_DONE
} NavigationFinalizePhase;

struct NavigationLoad {
    NavigationSession *session;
    uint64_t generation;
    uint64_t started_us;
    uint64_t response_completed_us;
    FetchScheduler *scheduler;
    uint64_t request_id;
    FetchResult response;
    FetchStreamOptions stream_options;
    TilefinchRequestContext request_context;
    DocumentParser parser;
    NavigationDocumentStream *document_stream;
    LayoutBuildJob *layout_job;
    bool layout_pressure_retried;
    const FontSet *fonts;
    const ImageResources *images;
    char requested_url[NAVIGATION_URL_LIMIT];
    char request_url[NAVIGATION_URL_LIMIT];
    char effective_url[NAVIGATION_URL_LIMIT];
    char effective_history_url[NAVIGATION_URL_LIMIT];
    char source_url[NAVIGATION_URL_LIMIT];
    char client_hint_tokens[1024];
    char client_hint_origin[TILEFINCH_ORIGIN_SERIALIZED_LIMIT];
    char method[17];
    char content_type[256];
    char *body;
    size_t body_length;
    size_t maximum_bytes;
    long timeout_ms;
    int viewport_width;
    NavigationLoadStatus status;
    NavigationLoadMetrics metrics;
    bool record_history;
    bool parser_active;
    bool response_taken;
    bool response_cookies_accepted;
    bool adapter_redirect;
    char download_filename[FILE_DOWNLOAD_FILENAME_LIMIT];
    bool no_content;
    /* A top-level GET answered MPEG audio: the native player opens
       effective_url instead of the HTML parser reading an endless body. */
    bool media_audio;
    bool expect_feed, automatic_feed, xml_probe, feed_view, local_feed;
    uint16_t feed_start, feed_next;
    unsigned char *feed_xml;
    size_t feed_length;
    bool client_hint_retried;
    bool client_hint_retry_pending;
    bool zero_body_retry_attempted;
    bool suppress_streaming_preview;
    bool staging_released;
    unsigned char *staged_body;
    size_t staged_body_offset;
    size_t staged_body_length;
    size_t staged_body_capacity;
    bool staged_stall;
    NavigationFinalizePhase finalize_phase;
    bool layout_preview_candidate;
    PocDocument finalized_document;
    NavigationSession *candidate_session;
    char commit_url[NAVIGATION_URL_LIMIT];
    char response_referrer_policy[128];
    /* The final response's Refresh header, for the committed document. */
    char refresh_header[NAVIGATION_REFRESH_HEADER_LIMIT];
    /* The armed history "replace" (a followed declarative refresh or
       location.replace()): replace the current entry rather than keep it
       (record_history is false). */
    bool replace_history;
    bool low_memory_replacement;
    bool incumbent_retired;
    bool replacement_outcome_reported;
    ViewportContext incumbent_viewport;
    const FontSet *incumbent_fonts;
    const ImageResources *incumbent_images;
    bool incumbent_images_page_owned;
    uint64_t incumbent_resource_fingerprint;
    bool incumbent_style_rebuild_required;
    bool incumbent_relayout_damage_valid;
    int incumbent_relayout_damage_left;
    int incumbent_relayout_damage_top;
    int incumbent_relayout_damage_right;
    int incumbent_relayout_damage_bottom;
};

void navigation_load_expect_feed(NavigationLoad *load, bool automatic, uint16_t first)
{
    if (load) {
        load->expect_feed = true;
        load->automatic_feed = automatic;
        load->feed_start = first;
    }
}

static bool navigation_load_reset_for_retry(NavigationLoad *load);
static uint64_t navigation_load_enqueue_fetch_request(NavigationLoad *load);

static void navigation_load_saturating_add(size_t *value, size_t amount)
{
    if (value == NULL) return;
    *value = amount > SIZE_MAX - *value ? SIZE_MAX : *value + amount;
}

static void navigation_load_set_error(NavigationLoad *load,
                                      NavigationLoadStatus status,
                                      const char *error)
{
    if (load == NULL) return;
    load->status = status;
    if (load->session != NULL) {
        snprintf(load->session->last_error,
                 sizeof(load->session->last_error), "%s",
                 error == NULL || error[0] == '\0'
                   ? "navigation request failed" : error);
    }
}

/* The search a refused Google navigation falls back to: the search itself,
   or the search page that navigated to Google's /sorry/ interstitial. */
static const char *navigation_load_google_search(const NavigationLoad *load)
{
    return site_identity_google_search_url(load->requested_url)
        ? load->requested_url
        : (site_identity_google_search_url(load->source_url)
           ? load->source_url : NULL);
}

static bool navigation_load_headers(void *opaque,
                                    const FetchResult *metadata)
{
    NavigationLoad *load = opaque;
    if (load == NULL) return false;
    load->session->last_response_started = true;
    const char *effective = metadata->effective_url[0] == '\0'
        ? load->request_url : metadata->effective_url;
    if (!tilefinch_url_normalize(effective, load->effective_history_url,
                              sizeof(load->effective_history_url))
        || !tilefinch_url_request_key(effective, load->effective_url,
                                sizeof(load->effective_url))) {
        snprintf(load->session->last_error,
                 sizeof(load->session->last_error), "%s",
                 "response effective URL is invalid");
        return false;
    }
    /* A refused opted-in Google search (site_identity.h) never commits:
       failing here keeps the incumbent page, clears the opt-in, and leaves
       the browser a fallback to the compatibility page. */
    if (site_identity_google_refusal(
            load->requested_url, effective, metadata->status_code,
            metadata->content_type, false)) {
        site_identity_google_refused(navigation_load_google_search(load));
        snprintf(load->session->last_error,
                 sizeof(load->session->last_error), "%s",
                 "Google didn't accept this search");
        return false;
    }
    /* Set-Cookie takes effect at the response-header boundary.  The parser
       may synchronously execute author code as body chunks arrive, so
       deferring this until transfer completion makes document.cookie lag the
       network response and breaks valid parser-blocking scripts. */
    navigation_accept_response_cookies(
        load->session->browser_session, &load->request_context, metadata,
        effective);
    load->response_cookies_accepted = true;
    /* 204 and 205 tell a navigation to leave the current document in place. */
    if (!load->expect_feed && (metadata->status_code == 204 || metadata->status_code == 205)) {
        load->no_content = true;
        return false;
    }
    if (load->expect_feed && (metadata->status_code != 200
        || file_download_response_candidate(metadata)
        || site_adapter_handles_navigation("GET", effective)
        || media_mp3_content_type(metadata->content_type))) return false;
    if (!strcasecmp(load->method, "GET")
        && file_download_url_supported(load->requested_url)
        && file_download_url_supported(effective)
        && file_download_response_candidate(metadata)) {
        char disposition[4097];
        bool have = fetch_response_header_value(metadata, "content-disposition", disposition, sizeof(disposition));
        if (file_download_filename(effective, have ? disposition : NULL, load->download_filename))
            return false; /* Refuse body delivery; native confirmation owns any save. */
    }
    if (!strcasecmp(load->method, "GET")
        && metadata->status_code >= 200 && metadata->status_code < 300
        && media_mp3_content_type(metadata->content_type)) {
        load->media_audio = true;
        return false; /* Refuse body delivery; the player opens it. */
    }
    /* A redirect from an ordinary sign-in page must not start parsing the
       full service application before the facade can select its provider. */
    if (site_adapter_handles_navigation("GET", effective)) {
        /* This endpoint has already run through the ordinary redirect chain.
           Do not resend its single-use parameters through the provider. */
        const char *history = site_adapter_redirect_history(effective);
        if (history)
            snprintf(load->effective_history_url, sizeof(load->effective_history_url),
                     "%s", history);
        load->adapter_redirect = true;
        return false;
    }
    /* Critical-CH is known at the response-header boundary.  The first
       representation is not page-visible: do not feed it to the HTML
       parser, execute parser-blocking scripts, discover preloads, or
       produce progressive paint.  The completed response is
       still retained long enough to accept its cookies before the request
       is retried with the requested client hints. */
    char accepted_hints[BROWSER_CLIENT_HINT_TOKEN_LIMIT] = {0};
    char critical_hints[BROWSER_CLIENT_HINT_TOKEN_LIMIT] = {0};
    bool hints_valid = fetch_accepted_critical_client_hints(
        metadata->accept_ch, metadata->accept_ch,
        accepted_hints, sizeof(accepted_hints));
    bool critical_valid = fetch_accepted_critical_client_hints(
        metadata->accept_ch, metadata->critical_ch,
        critical_hints, sizeof(critical_hints));
    bool critical_missing = critical_valid && critical_hints[0] != '\0'
        && !fetch_client_hint_tokens_cover(
               load->client_hint_tokens, critical_hints);
    load->client_hint_retry_pending =
        tilefinch_url_potentially_trustworthy(effective)
        && strcasecmp(load->method, "GET") == 0
        && !load->client_hint_retried
        && critical_missing;
    if (hints_valid && accepted_hints[0] != '\0') {
        (void) browser_session_client_hints_put(
            load->session->browser_session, effective, accepted_hints);
        if (load->client_hint_retry_pending) {
            snprintf(load->client_hint_tokens,
                     sizeof(load->client_hint_tokens), "%s",
                     accepted_hints);
        }
    }
    if (load->client_hint_retry_pending) return true;
    load->xml_probe = load->expect_feed || (metadata->status_code == 200
        && !strcasecmp(load->method, "GET")
        && feed_content_type(metadata->content_type, true));
    bool accepted = navigation_stream_headers(
        load->document_stream, metadata);
    if (!accepted && load->session->last_error[0] == '\0') {
        snprintf(load->session->last_error,
                 sizeof(load->session->last_error), "%s",
                 "response metadata is invalid or exceeds limits");
    }
    return accepted;
}

static bool navigation_load_body(void *opaque, const unsigned char *data,
                                 size_t length)
{
    NavigationLoad *load = opaque;
    if (load == NULL) return false;
    if (load->client_hint_retry_pending) return true;
    if (length == 0) return true;
    if (data == NULL || length > load->maximum_bytes
        || load->staged_body_length > load->maximum_bytes - length) {
        return false;
    }
    size_t needed = load->staged_body_length + length;
    /* Ordinary XML keeps its normal streaming path and byte ceiling; hold
       only enough to identify its root. Named feeds are always bounded. */
    bool sniff = load->xml_probe && !load->expect_feed
        && !feed_content_type(load->document_stream->response_content_type, false);
    if (load->xml_probe && needed > FEED_VIEW_BYTES) {
        if (!sniff || (load->staged_body_length
                ? feed_xml_root(load->staged_body, load->staged_body_length)
                : feed_xml_root(data, length))) return false;
        load->xml_probe = false;
    }
    size_t tail = load->staged_body_capacity - load->staged_body_offset;
    if (needed > tail && load->staged_body_offset != 0) {
        memmove(load->staged_body,
                load->staged_body + load->staged_body_offset,
                load->staged_body_length);
        navigation_load_saturating_add(
            &load->session->performance.staged_body_compactions, 1);
        navigation_load_saturating_add(
            &load->session->performance.staged_body_compaction_bytes,
            load->staged_body_length);
        load->staged_body_offset = 0;
        tail = load->staged_body_capacity;
    }
    if (needed > tail) {
        size_t ceiling = load->xml_probe && load->maximum_bytes > FEED_VIEW_BYTES
            ? FEED_VIEW_BYTES : load->maximum_bytes;
        size_t capacity = navigation_staging_capacity(
            load->staged_body_capacity, needed, ceiling);
        if (capacity == 0) return false;
        unsigned char *grown = budget_realloc(
            load->session->budget, load->staged_body, capacity);
        if (grown == NULL) return false;
        load->staged_body = grown;
        load->staged_body_capacity = capacity;
    }
    memcpy(load->staged_body + load->staged_body_offset
               + load->staged_body_length,
           data, length);
    load->staged_body_length = needed;
    if (sniff && load->xml_probe && needed >= 4096
        && needed - length < 4096 && !feed_xml_root(load->staged_body, needed))
        load->xml_probe = false;
    load->metrics.staged_body_bytes += length;
    if (needed > load->metrics.maximum_staged_body_bytes) {
        load->metrics.maximum_staged_body_bytes = needed;
    }
    return true;
}

static bool navigation_load_stall(void *opaque)
{
    NavigationLoad *load = opaque;
    if (load == NULL) return false;
    if (load->client_hint_retry_pending) return true;
    load->staged_stall = true;
    return true;
}

static NavigationParserCheckpointOutcome navigation_load_process_staged_body(
    NavigationLoad *load, const NavigationLoadQuota *quota)
{
    if (load == NULL) return NAVIGATION_PARSER_CHECKPOINT_HARD_FAILURE;
    size_t maximum_bytes = quota == NULL
        || quota->maximum_parser_body_bytes == 0
            ? 64u * 1024u : quota->maximum_parser_body_bytes;
#ifndef TILEFINCH_NO_TRACE
    /* Lab aid: the synchronous host load has no frontend quota; this
       reproduces the PSP's small parser deliveries (psp_navigation_quota)
       so per-feed work (preview checks, fingerprints) is counted as the
       device pays it. */
    if (quota == NULL) {
        const char *chunk = getenv("TILEFINCH_LAB_PARSER_CHUNK_BYTES");
        unsigned long parsed = chunk == NULL ? 0 : strtoul(chunk, NULL, 10);
        if (parsed >= 256u && parsed <= 1024u * 1024u)
            maximum_bytes = (size_t) parsed;
    }
#endif
    uint64_t maximum_time_us = quota == NULL
        || quota->maximum_parser_time_us == 0
            ? UINT64_C(10000) : quota->maximum_parser_time_us;
    size_t length = load->staged_body_length < maximum_bytes
        ? load->staged_body_length : maximum_bytes;
    uint64_t started = navigation_now_us();
    navigation_stream_style_prepare_gate(
        load->document_stream, load->staged_body + load->staged_body_offset,
        &length, load->staged_body_length, started + maximum_time_us);
    NavigationParserCheckpointOutcome outcome =
        NAVIGATION_PARSER_CHECKPOINT_OK;
    bool ok = true;
    if (length != 0) {
        outcome = navigation_stream_body(
            load->document_stream,
            load->staged_body + load->staged_body_offset, length);
        ok = outcome != NAVIGATION_PARSER_CHECKPOINT_HARD_FAILURE;
        if (ok) {
            load->staged_body_length -= length;
            if (load->staged_body_length != 0) {
                load->staged_body_offset += length;
                navigation_load_saturating_add(
                    &load->session->performance.staged_body_slides_avoided,
                    1);
                navigation_load_saturating_add(
                    &load->session->performance
                       .staged_body_slide_bytes_avoided,
                    load->staged_body_length);
            } else {
                load->staged_body_offset = 0;
            }
        }
    } else if (load->document_stream != NULL
               && load->document_stream->preview_resting
               && load->document_stream->style_prepare.phase
                      == NAVIGATION_STYLE_PREPARE_IDLE) {
        /* Nothing to feed: the parser is where the last feed left it, and
           the reader may be waiting for a rest that has now ended. Not
           while a stylesheet is being prepared across pumps (each such
           pump feeds nothing): the sheet is not current until it is done,
           and an attempt then would rebuild it whole in this pump,
           cancelling the preparation. Feeds resume, and attempt, after. */
        navigation_stream_try_pre_eof_preview(load->document_stream);
    }
    if (ok && load->staged_body_length == 0 && load->staged_stall) {
        ok = navigation_stream_stall(load->document_stream);
        if (ok) load->staged_stall = false;
    }
    if (ok && length != 0)
        ok = navigation_stream_parser_timer_checkpoint(load->document_stream);
    uint64_t elapsed = navigation_now_us() - started;
    load->metrics.parser_pump_us += elapsed;
    if (elapsed > load->metrics.maximum_parser_pump_us) {
        load->metrics.maximum_parser_pump_us = elapsed;
    }
    if (elapsed > maximum_time_us) {
        load->metrics.parser_time_quota_exceeded = true;
    }
    if (load->staged_body_length != 0) {
        load->metrics.parser_quota_yields++;
    }
    return ok ? outcome : NAVIGATION_PARSER_CHECKPOINT_HARD_FAILURE;
}

static bool navigation_load_retry_zero_body_deadline(NavigationLoad *load)
{
    if (load == NULL || load->session == NULL
        || load->zero_body_retry_attempted
        || strcasecmp(load->method, "GET") != 0
        || load->metrics.stream.bytes_received != 0
        || strcmp(load->response.error,
                  "request deadline expired before background hop") != 0) {
        return false;
    }
    load->zero_body_retry_attempted = true;
    load->session->performance.zero_body_navigation_retries++;
    if (!navigation_load_reset_for_retry(load)) return false;
    fetch_result_destroy(&load->response);
    load->request_id = navigation_load_enqueue_fetch_request(load);
    if (load->request_id == 0) return false;
    memset(&load->session->last_stream, 0,
           sizeof(load->session->last_stream));
    return true;
}

static void navigation_load_reset_preload_metrics(NavigationLoad *load)
{
    if (load == NULL || load->session == NULL) return;
    NavigationSession *session = load->session;
    session->preloads_discovered = 0;
    session->preloads_launched = 0;
    session->preloads_completed = 0;
    session->preloads_cache_hits = 0;
    session->preloads_failed = 0;
    session->preloads_deferred = 0;
    session->preloads_headroom_skipped = 0;
}

static bool navigation_load_initialize_document_stream(
    NavigationLoad *load, NavigationDocumentStream *stream)
{
    if (load == NULL || stream == NULL) return false;
    memset(stream, 0, sizeof(*stream));
    preview_policy_init(&stream->preview_policy);
    stream->suppress_streaming_preview = load->suppress_streaming_preview;
    stream->session = load->session;
    stream->stylesheet_resources.budget = load->session->budget;
    stream->parser = &load->parser;
    stream->started_us = load->started_us;
    stream->fonts = load->fonts;
    stream->images = load->images;
    stream->viewport_width = load->viewport_width;
    snprintf(stream->document_url, sizeof(stream->document_url), "%s",
             load->requested_url);
    snprintf(stream->resource_base_url,
             sizeof(stream->resource_base_url), "%s", load->request_url);
    snprintf(stream->referrer_source_url,
             sizeof(stream->referrer_source_url), "%s", load->source_url);
    snprintf(stream->initiator_referrer_policy,
             sizeof(stream->initiator_referrer_policy), "%s",
             load->session->page.referrer_policy);
    /* Until the head's metadata resolves the page's own viewport, assume
       it follows the device width at the user's zoom. */
    int device_height = load->session->device_viewport_height;
    if (!viewport_context_init(
            &stream->viewport, load->viewport_width, device_height,
            load->viewport_width, device_height)
        || !viewport_apply_page_zoom(
            &stream->viewport, navigation_page_zoom(load->session)))
        return false;
    /* A transactional candidate joins the incumbent page's domain, so their
       independent scheduler views cannot multiply the per-session bound.
       Initial and post-retirement loads establish a fresh page domain. */
    stream->fetch_domain = load->session->page.fetch_domain == NULL
        ? fetch_scheduler_domain_create(
              load->session->budget, NAVIGATION_PAGE_FETCH_SLOT_LIMIT)
        : fetch_scheduler_domain_retain(
              load->session->page.fetch_domain);
    return stream->fetch_domain != NULL;
}

static bool navigation_load_prepare_document_stream(NavigationLoad *load)
{
    load->document_stream = budget_calloc(
        load->session->budget, 1, sizeof(*load->document_stream));
    return load->document_stream != NULL
        && navigation_load_initialize_document_stream(
               load, load->document_stream);
}

/* Apply the configured source policy to inline text as well as downloads.
   The parser discards an oversized script incrementally; admitted sources
   still pass the cumulative parser-work and compile-memory gates. Disabled
   scripting retains only the separately bounded inert-data allowance. */
static size_t navigation_inline_script_text_limit(
    const NavigationSession *session)
{
    return session->maximum_script_file_bytes
               < session->maximum_script_bytes
        ? session->maximum_script_file_bytes
        : session->maximum_script_bytes;
}

static bool navigation_load_begin_parser(NavigationLoad *load)
{
    if (!document_parser_begin(&load->parser, load->session->budget)) {
        return false;
    }
    load->parser_active = true;
    if (!document_parser_set_scripting(
            &load->parser, load->session->document_scripts_enabled)
        || !document_parser_set_meta_csp(&load->parser, true)) {
        return false;
    }
    if (!document_parser_set_inert_script_policy(
            &load->parser, !load->session->document_scripts_enabled,
            256u * 1024u,
            navigation_inline_script_text_limit(load->session))) {
        return false;
    }
    return true;
}

static bool navigation_load_prepare_dom(NavigationLoad *load)
{
    return navigation_load_begin_parser(load)
        && navigation_load_prepare_document_stream(load);
}

static void navigation_load_release_candidate(NavigationLoad *load)
{
    if (load == NULL) return;
    layout_build_job_destroy(load->layout_job);
    load->layout_job = NULL;
    if (load->candidate_session != NULL) {
        if (load->session != NULL) {
            navigation_compiled_stylesheet_cache_move(
                load->session, load->candidate_session);
        }
        page_destroy_value(load->candidate_session,
                           &load->candidate_session->page);
        budget_free(load->session == NULL ? NULL : load->session->budget,
                    load->candidate_session);
        load->candidate_session = NULL;
    }
    document_destroy(&load->finalized_document);
}

static void navigation_load_release_staging(NavigationLoad *load)
{
    if (load == NULL) return;
    navigation_load_release_candidate(load);
    if (load->staging_released) return;
    NavigationDocumentStream *stream = load->document_stream;
    /* Runtime, style, layout, and preload consumers retain DOM identities.
       Destroy them before the parser's owner rollback reclaims raw Lexbor
       allocations, then release the now-empty stream shell. */
    navigation_stream_destroy_staging(stream);
    if (load->parser_active) {
        document_parser_abort(&load->parser);
        load->parser_active = false;
    }
    budget_free(load->session == NULL ? NULL : load->session->budget,
                stream);
    load->document_stream = NULL;
    budget_free(load->session == NULL ? NULL : load->session->budget,
                load->staged_body);
    load->staged_body = NULL;
    load->staged_body_offset = 0;
    load->staged_body_length = 0;
    load->staged_body_capacity = 0;
    load->staged_stall = false;
    load->staging_released = true;
}

static bool navigation_load_retire_incumbent(NavigationLoad *load)
{
    if (load == NULL || !load->low_memory_replacement
        || load->incumbent_retired) return load != NULL;
    NavigationSession *session = load->session;
    if (session == NULL || !page_has_owned_state(&session->page)) {
        return false;
    }

    size_t before = session->budget->current;
    bool frozen = session->replacement_freeze != NULL
        && session->replacement_freeze(
               session->replacement_hook_opaque, session);
    /* page_destroy only retires native ownership; it deliberately does not
       synthesize beforeunload/unload/pagehide author events. Destroying each
       runtime also drains its callback queues before their DOM can vanish. */
    page_destroy(session);
    size_t after = session->budget->current;
    size_t released = before >= after ? before - after : 0;
    session->performance.low_memory_replacements_started++;
    session->performance.low_memory_last_released_bytes = released;
    if (released
        > session->performance.low_memory_peak_released_bytes) {
        session->performance.low_memory_peak_released_bytes = released;
    }
    session->performance.low_memory_last_rollback_available = false;
    session->performance.low_memory_last_frozen_frame = frozen;
    session->replacement_failure_overlay_active = false;
    session->replacement_failure_message[0] = '\0';
    load->incumbent_retired = true;
    return true;
}

static void navigation_load_report_replacement_outcome(
    NavigationLoad *load, bool success)
{
    if (load == NULL || !load->incumbent_retired
        || load->replacement_outcome_reported) return;
    NavigationSession *session = load->session;
    load->replacement_outcome_reported = true;
    if (success) {
        session->performance.low_memory_replacements_succeeded++;
        session->replacement_failure_overlay_active = false;
        session->replacement_failure_message[0] = '\0';
    } else {
        session->performance.low_memory_replacements_failed++;
        session->viewport = load->incumbent_viewport;
        session->fonts = load->incumbent_fonts;
        session->images = load->incumbent_images_page_owned
            ? NULL : load->incumbent_images;
        session->resource_fingerprint =
            load->incumbent_resource_fingerprint;
        session->style_rebuild_required =
            load->incumbent_style_rebuild_required;
        session->relayout_damage_valid =
            load->incumbent_relayout_damage_valid;
        session->relayout_damage_left =
            load->incumbent_relayout_damage_left;
        session->relayout_damage_top =
            load->incumbent_relayout_damage_top;
        session->relayout_damage_right =
            load->incumbent_relayout_damage_right;
        session->relayout_damage_bottom =
            load->incumbent_relayout_damage_bottom;
        session->replacement_failure_overlay_active = true;
        snprintf(session->replacement_failure_message,
                 sizeof(session->replacement_failure_message), "%s",
                 session->last_error[0] == '\0'
                   ? "replacement navigation failed; retry available"
                   : session->last_error);
    }
    if (session->replacement_outcome != NULL) {
        session->replacement_outcome(
            session->replacement_hook_opaque, session, success);
    }
}

static bool navigation_load_parse_after_incumbent_retirement(
    NavigationLoad *load)
{
    if (load == NULL || !load->low_memory_replacement) return false;
    if (!navigation_load_retire_incumbent(load)
        || !navigation_load_begin_parser(load)
        || !navigation_stream_headers(
               load->document_stream, &load->response)) return false;
    if (load->feed_view)
        (void) document_parser_set_transport_encoding(
            load->document_stream->parser, TILEFINCH_ENCODING_UTF8);

    const size_t chunk_bytes = 64u * 1024u;
    size_t offset = 0;
    uint64_t started = navigation_now_us();
    while (offset < load->staged_body_length) {
        size_t remaining = load->staged_body_length - offset;
        size_t part = remaining < chunk_bytes ? remaining : chunk_bytes;
        NavigationParserCheckpointOutcome outcome = navigation_stream_body(
            load->document_stream,
            load->staged_body + load->staged_body_offset + offset,
            part);
        if (outcome == NAVIGATION_PARSER_CHECKPOINT_HARD_FAILURE) {
            return false;
        }
        offset += part;
        if (offset < load->staged_body_length) {
            load->metrics.parser_quota_yields++;
        }
    }
    if (load->staged_stall
        && !navigation_stream_stall(load->document_stream)) return false;
    uint64_t elapsed = navigation_now_us() - started;
    load->metrics.parser_pump_us += elapsed;
    if (elapsed > load->metrics.maximum_parser_pump_us) {
        load->metrics.maximum_parser_pump_us = elapsed;
    }
    budget_free(load->session->budget, load->staged_body);
    load->staged_body = NULL;
    load->staged_body_offset = 0;
    load->staged_body_length = 0;
    load->staged_body_capacity = 0;
    load->staged_stall = false;
    return true;
}

static bool navigation_load_reset_for_retry(NavigationLoad *load)
{
    load->client_hint_retry_pending = false;
    load->xml_probe = false;
    load->response_cookies_accepted = false;
    load->staged_body_length = 0;
    load->staged_body_offset = 0;
    load->staged_stall = false;
    navigation_load_reset_preload_metrics(load);
    snprintf(load->effective_url, sizeof(load->effective_url), "%s",
             load->request_url);
    snprintf(load->effective_history_url,
             sizeof(load->effective_history_url), "%s",
             load->requested_url);
    navigation_stream_destroy_staging(load->document_stream);
    /* Leave the retained stream shell destructible even if the replacement
       parser allocation fails.  Every owned preload/resource pointer was
       released above; clearing the shell also prevents a retry from
       observing stale node identities, counts, or deadlines. */
    memset(load->document_stream, 0, sizeof(*load->document_stream));
    load->document_stream->session = load->session;
    if (load->parser_active) document_parser_abort(&load->parser);
    load->parser_active = false;
    if (load->low_memory_replacement && !load->incumbent_retired) {
        return navigation_load_initialize_document_stream(
            load, load->document_stream);
    }
    if (!document_parser_begin(&load->parser, load->session->budget)) {
        return false;
    }
    load->parser_active = true;
    if (!document_parser_set_scripting(
            &load->parser, load->session->document_scripts_enabled)
        || !document_parser_set_meta_csp(&load->parser, true)) {
        return false;
    }
    if (!document_parser_set_inert_script_policy(
            &load->parser, !load->session->document_scripts_enabled,
            256u * 1024u,
            navigation_inline_script_text_limit(load->session))) {
        return false;
    }
    NavigationDocumentStream *stream = load->document_stream;
    return navigation_load_initialize_document_stream(load, stream);
}

static uint64_t navigation_load_enqueue_fetch_request(NavigationLoad *load)
{
    if (load == NULL || load->session == NULL || load->scheduler == NULL) {
        return 0;
    }
    bool contextual = load->source_url[0] != '\0';
    FetchPageSecurityContext security = {
        .document_url = contextual ? load->source_url : NULL,
        .top_level_url = contextual ? load->source_url : load->request_url,
        .referrer_policy = load->session->page.referrer_policy,
        .session = load->session->browser_session
    };
    FetchPageRequestDescriptor descriptor = {
        .target_url = load->request_url,
        .method = load->method,
        .mode = TILEFINCH_REQUEST_MODE_NAVIGATE,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_DOCUMENT,
        .top_level_navigation = true,
        .user_activated = load->request_context.user_activated,
        .transport = {
            .body = load->body, .body_length = load->body_length,
            .content_type = load->content_type[0] == '\0'
                ? NULL : load->content_type,
            .allow_http_errors = true, .send_low_client_hints = true,
            .send_client_hints = load->client_hint_tokens[0] != '\0',
            .client_hint_tokens = load->client_hint_tokens[0] == '\0'
                ? NULL : load->client_hint_tokens,
            .client_hint_origin = load->client_hint_origin[0] == '\0'
                ? NULL : load->client_hint_origin,
            .accept = "text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8",
            .upgrade_insecure_requests = true
        }
    };
    /* The scheduler takes owned copies of the request and its context before
       returning. Keep the 7 KiB string envelope transient instead of pinning
       it in NavigationLoad for the entire parser/layout lifetime. */
    FetchPreparedPageRequest prepared;
    if (!fetch_prepare_page_request(
            &security, &descriptor, &prepared, NULL)) return 0;
    const FetchRequest *request = fetch_prepared_page_request(&prepared);
    const TilefinchRequestContext *context =
        fetch_prepared_page_request_context(&prepared);
    if (request == NULL || context == NULL) return 0;
    load->request_context = *context;
    return fetch_scheduler_enqueue_stream(
        load->scheduler, load->request_url, request,
        load->maximum_bytes, load->timeout_ms, &load->stream_options);
}

static bool navigation_load_retarget_client_hint_retry(NavigationLoad *load)
{
    if (load == NULL || load->session == NULL) return false;
    char retry_url[NAVIGATION_URL_LIMIT];
    const char *effective = load->response.effective_url[0] == '\0'
        ? load->effective_url : load->response.effective_url;
    if (!tilefinch_url_request_key(effective, retry_url, sizeof(retry_url))) {
        return false;
    }
    if (load->client_hint_tokens[0] == '\0'
        || !tilefinch_url_potentially_trustworthy(retry_url)
        || !tilefinch_url_origin(retry_url, load->client_hint_origin,
                              sizeof(load->client_hint_origin))) return false;

    /* The final response origin requested these hints.  Restart it directly;
       restarting the pre-redirect URL would disclose high-entropy hints to a
       redirector and would build the Cookie header for the wrong path/origin. */
    snprintf(load->request_url, sizeof(load->request_url), "%s", retry_url);
    return true;
}

static bool navigation_render_feed(NavigationLoad *load)
{
    NavigationPage *page = &load->session->page;
    const unsigned char *xml = load->local_feed ? page->feed_xml : load->staged_body;
    size_t length = load->local_feed ? page->feed_length : load->staged_body_length;
    char *html = feed_render_page(load->session->budget, load->effective_url,
        xml, length, (int64_t)time(NULL), load->automatic_feed,
        load->feed_start, &load->feed_next);
    if (!html) return false;
    if (!load->local_feed && (load->feed_next || load->feed_start)) {
        load->feed_xml = load->staged_body;
        load->feed_length = length;
    } else {
        budget_free(load->session->budget, load->staged_body);
    }
    load->staged_body = (unsigned char *)html;
    load->staged_body_length = load->staged_body_capacity = strlen(html);
    load->feed_view = true;
    if (!load->low_memory_replacement)
        (void) document_parser_set_transport_encoding(
            load->document_stream->parser, TILEFINCH_ENCODING_UTF8);
    return true;
}

static NavigationLoad *navigation_load_begin_attempt(
    NavigationSession *session, uint64_t generation, const char *url,
    const char *method, const char *body, size_t body_length,
    const char *content_type, size_t maximum_bytes, long timeout_ms,
    int viewport_width, const FontSet *fonts,
    const ImageResources *images, bool record_history, const uint16_t *local_feed,
    bool *admission_failed)
{
    /* The compiled sheet is an optional RAM acceleration. Do not carry it
       into candidate construction when the page budget has lost its reserve;
       this is the sole pressure-eviction point and never touches persistence. */
    navigation_compiled_stylesheet_cache_reclaim_under_pressure(session);
    NavigationLoad *load = budget_calloc(
        session->budget, 1, sizeof(*load));
    if (load == NULL) {
        *admission_failed = true;
        return NULL;
    }
    load->session = session;
    load->generation = generation;
    load->started_us = navigation_now_us();
    load->maximum_bytes = maximum_bytes;
    load->timeout_ms = timeout_ms;
    load->viewport_width = viewport_width;
    load->fonts = fonts;
    load->images = images;
    load->record_history = record_history;
    load->replace_history = navigation_take_history_replace(
        session, generation, url, record_history);
    bool low_memory_once = session->replacement_low_memory_next;
    session->replacement_low_memory_next = false;
    session->parser_script_stage_extended =
        session->parser_script_stage_extended_next;
    session->parser_script_stage_extended_next = false;
    bool low_memory_requested =
        (session->replacement_mode == NAVIGATION_REPLACEMENT_LOW_MEMORY
         || low_memory_once)
        && page_has_owned_state(&session->page);
    /* Keep the demonstrated complex-runtime safety boundary without forcing
       a small progressively-enhanced document onto the overlapping path. A
       live AWS challenge with a large external-script state exposed Bellard
       exception-backtrace corruption during retirement. Small bounded states
       are exercised through the same drain-and-destroy path as inline-only
       pages; larger static or dynamic graphs retain transactional rollback. */
    const ScriptResult *incumbent_result = &session->page.script_result;
    bool external_script_incumbent = session->script_loaded != 0
        || session->script_bytes != 0;
    bool bounded_external_script_incumbent = external_script_incumbent
        && session->script_loaded <= 2
        && session->script_bytes <= 128u * 1024u
        && incumbent_result->dynamic_scripts_completed <= 4
        && incumbent_result->dynamic_script_bytes <= 128u * 1024u;
    /* An incumbent whose realms are already retired has no runtime left
       to drain, which is what the bound above protects. */
    load->low_memory_replacement = low_memory_requested && !local_feed
        && !session->replacement_preserve_incumbent
        && (!external_script_incumbent || bounded_external_script_incumbent
            || (low_memory_once && session->page.runtime == NULL));
    if (low_memory_requested && !load->low_memory_replacement) {
        session->performance.low_memory_transactional_fallbacks++;
    }
    if (load->low_memory_replacement) {
        load->incumbent_viewport = session->viewport;
        load->incumbent_fonts = session->fonts;
        load->incumbent_images = session->images;
        load->incumbent_images_page_owned =
            session->images == &session->page.images;
        load->incumbent_resource_fingerprint =
            session->resource_fingerprint;
        load->incumbent_style_rebuild_required =
            session->style_rebuild_required;
        load->incumbent_relayout_damage_valid =
            session->relayout_damage_valid;
        load->incumbent_relayout_damage_left =
            session->relayout_damage_left;
        load->incumbent_relayout_damage_top =
            session->relayout_damage_top;
        load->incumbent_relayout_damage_right =
            session->relayout_damage_right;
        load->incumbent_relayout_damage_bottom =
            session->relayout_damage_bottom;
    }
    load->response.budget = session->budget;
    const char *actual_method = method == NULL ? "GET" : method;
    /* A pending Google fallback belongs to the navigation that failed; a
       new navigation supersedes it. */
    site_identity_clear_google_fallback();
    bool normalized = strlen(actual_method) < sizeof(load->method)
        && tilefinch_url_normalize(url, load->requested_url,
                                   sizeof(load->requested_url));
    /* "Try Google anyway" carries tilefinch_raw=1 only as far as this
       point: opt the session in and drop the marker before the URL becomes
       a request, a history entry, or a Referer. effective_url is scratch
       until it is assigned below. */
    if (normalized
        && site_identity_take_google_opt_in_marker(
               load->requested_url, load->effective_url,
               sizeof(load->effective_url))) {
        normalized = tilefinch_url_normalize(
            load->effective_url, load->requested_url,
            sizeof(load->requested_url));
    }
    if (!normalized
        || !tilefinch_url_request_key(load->requested_url, load->request_url,
                                   sizeof(load->request_url))) {
        navigation_load_set_error(
            load, NAVIGATION_LOAD_FAILED,
            "navigation URL or method failed canonical policy");
        navigation_load_destroy(load);
        return NULL;
    }
    snprintf(load->effective_url, sizeof(load->effective_url), "%s",
             load->request_url);
    snprintf(load->effective_history_url,
             sizeof(load->effective_history_url), "%s",
             load->requested_url);
    snprintf(load->method, sizeof(load->method), "%s", actual_method);
    (void) browser_session_client_hints_get(
        session->browser_session, load->request_url,
        load->client_hint_tokens, sizeof(load->client_hint_tokens),
        load->client_hint_origin, sizeof(load->client_hint_origin));
    if (content_type != NULL) {
        if (strlen(content_type) >= sizeof(load->content_type)) {
            navigation_load_set_error(load, NAVIGATION_LOAD_FAILED,
                                      "navigation content type is too long");
            navigation_load_destroy(load);
            return NULL;
        }
        snprintf(load->content_type, sizeof(load->content_type), "%s",
                 content_type);
    }
    if (body_length != 0) {
        load->body = budget_malloc(session->budget, body_length + 1);
        if (load->body == NULL) {
            navigation_load_set_error(load, NAVIGATION_LOAD_FAILED,
                                      "navigation body allocation failed");
            navigation_load_destroy(load);
            return NULL;
        }
        memcpy(load->body, body, body_length);
        load->body[body_length] = '\0';
        load->body_length = body_length;
    }
    bool contextual_navigation =
        session->pending_navigation_referer[0] != '\0';
    bool user_activated = contextual_navigation
        ? session->pending_navigation_user_activated : true;
    if (contextual_navigation
        && !tilefinch_url_request_key(session->pending_navigation_referer,
                                   load->source_url,
                                   sizeof(load->source_url))) {
        navigation_load_set_error(load, NAVIGATION_LOAD_FAILED,
                                  "navigation source URL is invalid");
        navigation_load_destroy(load);
        return NULL;
    }
    load->request_context = (TilefinchRequestContext) {
        .target_url = load->request_url,
        .initiator_url = contextual_navigation ? load->source_url : NULL,
        .top_level_url = contextual_navigation
            ? load->source_url : load->request_url,
        .method = load->method,
        .mode = TILEFINCH_REQUEST_MODE_NAVIGATE,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_DOCUMENT,
        .top_level_navigation = true,
        .user_activated = user_activated
    };
    session->performance.first_dom_us = 0;
    session->performance.first_layout_us = 0;
    session->performance.first_paint_us = 0;
    session->performance.completion_us = 0;
    session->performance.partial_layouts = 0;
    session->performance.partial_paints = 0;
    navigation_load_reset_preload_metrics(load);
    bool staging_ready = load->low_memory_replacement
        ? navigation_load_prepare_document_stream(load)
        : navigation_load_prepare_dom(load);
    if (local_feed) {
        /* Reuse the current response with its original policies. Only move
           ownership once the replacement and its history entry are ready. */
        NavigationPage *page = &session->page;
        load->local_feed = true;
        load->feed_start = *local_feed;
        strcpy(load->effective_url, load->request_url);
        strcpy(load->effective_history_url, load->requested_url);
        load->response.status_code = 200;
        load->response_taken = true;
        if (!staging_ready || !navigation_render_feed(load)) {
            navigation_load_set_error(load, NAVIGATION_LOAD_FAILED,
                                      "Could not prepare this feed page");
            navigation_load_destroy(load);
            return NULL;
        }
        NavigationDocumentStream *stream = load->document_stream;
        stream->parser->document.content_security_policy = page->document.content_security_policy;
        snprintf(stream->referrer_policy, sizeof(stream->referrer_policy), "%s", page->referrer_policy);
        stream->response_status = 200;
        load->status = NAVIGATION_LOAD_PENDING;
        return load;
    }
    char scheduler_error[96] = {0};
    load->scheduler = fetch_scheduler_create_ex(
        session->budget, 1, maximum_bytes,
        scheduler_error, sizeof(scheduler_error));
    if (!staging_ready || load->scheduler == NULL) {
        *admission_failed = true;
        char startup_error[160];
        snprintf(
            startup_error, sizeof(startup_error),
            "navigation streaming startup failed: %s",
            !staging_ready ? "document staging exceeded page memory"
                           : (scheduler_error[0] == '\0'
                                  ? "scheduler unavailable"
                                  : scheduler_error));
        navigation_load_set_error(
            load, NAVIGATION_LOAD_FAILED, startup_error);
        navigation_load_destroy(load);
        return NULL;
    }
    /* A document navigation owns one serial redirect chain, so moving its
       DNS/TLS/body transport off the browser thread cannot reduce resource
       parallelism. The page-resource schedulers use the same service through
       their separate six-lane opt-in; this scheduler still needs only one. */
    (void) fetch_scheduler_enable_background_transport(
        load->scheduler, true);
    load->stream_options = (FetchStreamOptions) {
        .on_headers = navigation_load_headers,
        .on_body = navigation_load_body,
        .on_stall = navigation_load_stall,
        .opaque = load,
        .chunk_bytes = session->stream_delivery.chunk_bytes,
        .irregular_seed = session->stream_delivery.irregular_seed,
        .irregular_max_chunk_bytes =
            session->stream_delivery.irregular_max_chunk_bytes,
        .stall_every_chunks = session->stream_delivery.stall_every_chunks,
        .cancel_after_bytes = session->stream_delivery.cancel_after_bytes,
        .truncate_after_bytes = session->stream_delivery.truncate_after_bytes
    };
    load->request_id = navigation_load_enqueue_fetch_request(load);
    if (load->request_id == 0) {
        char enqueue_error[160];
        snprintf(
            enqueue_error, sizeof(enqueue_error),
            "navigation request could not be queued: %s",
            fetch_scheduler_last_error(load->scheduler));
        navigation_load_set_error(load, NAVIGATION_LOAD_FAILED,
                                  enqueue_error);
        navigation_load_destroy(load);
        return NULL;
    }
    memset(&session->last_stream, 0, sizeof(session->last_stream));
    load->status = NAVIGATION_LOAD_PENDING;
    return load;
}

/* One generation, one initiator, at most two attempts at reserving the
   candidate. Never replay an enqueue, a provider action or a submission.
   Reclaim only after the unsuccessful attempt released all staging. */
static NavigationLoad *navigation_load_begin_common(
    NavigationSession *session, uint64_t generation, const char *url,
    const char *method, const char *body, size_t body_length,
    const char *content_type, size_t maximum_bytes, long timeout_ms,
    int viewport_width, const FontSet *fonts,
    const ImageResources *images, bool record_history, const uint16_t *local_feed)
{
    if (!session || !session->budget || !generation || generation != session->generation
        || session->cancelled || !url || !maximum_bytes || timeout_ms <= 0
        || viewport_width <= 0 || body_length > NAVIGATION_FORM_BODY_LIMIT
        || (!body && body_length)) return NULL;
    uint64_t replace = session->history_replace_generation;
    bool low = session->replacement_low_memory_next;
    bool extended = session->parser_script_stage_extended_next;
    NavigationLoad *load = NULL;
    for (unsigned attempt = 0; attempt < 2; ++attempt) {
        size_t failures = session->budget->failure_count;
        bool refused = false;
        load = navigation_load_begin_attempt(session, generation, url, method,
            body, body_length, content_type, maximum_bytes, timeout_ms,
            viewport_width, fonts, images, record_history, local_feed, &refused);
        if (load || attempt || !refused || local_feed || body_length
            || (method && strcmp(method, "GET")) || !session->reclaim_optional
            || failures == session->budget->failure_count) break;
        size_t before = budget_remaining(session->budget);
        session->reclaim_optional(session->reclaim_optional_opaque, true);
        if (budget_remaining(session->budget) <= before) break;
        session->history_replace_generation = replace;
        session->replacement_low_memory_next = low;
        session->parser_script_stage_extended_next = extended;
        session->last_error[0] = '\0';
    }
    session->pending_navigation_referer[0] = '\0';
    session->pending_navigation_same_origin = false;
    session->pending_navigation_user_activated = false;
    return load;
}

void navigation_load_prepare_basic_history(NavigationLoad *load)
{
    if (load == NULL) return;
    load->suppress_streaming_preview = true;
    if (load->document_stream != NULL)
        load->document_stream->suppress_streaming_preview = true;
}

bool navigation_load_parser_script_time(const NavigationLoad *load,
                                       uint64_t *used_us,
                                       uint64_t *limit_us)
{
    if (used_us != NULL) *used_us = 0;
    if (limit_us != NULL) *limit_us = 0;
    if (load == NULL || load->document_stream == NULL) return false;
    const NavigationDocumentStream *stream = load->document_stream;
    uint64_t used = stream->parser_script_stage_us;
    if (stream->parser_script_turn_started_us != 0) {
        uint64_t now = navigation_now_us();
        uint64_t running = now >= stream->parser_script_turn_started_us
            ? now - stream->parser_script_turn_started_us : 0;
        used = running > UINT64_MAX - used ? UINT64_MAX : used + running;
    }
    if (used_us != NULL) *used_us = used;
    if (limit_us != NULL)
        *limit_us = navigation_parser_script_stage_time_limit_us(load->session);
    return true;
}

NavigationLoad *navigation_load_begin_request(
    NavigationSession *session, uint64_t generation, const char *url,
    const char *method, const char *body, size_t body_length,
    const char *content_type, size_t maximum_bytes, long timeout_ms,
    int viewport_width, const FontSet *fonts,
    const ImageResources *images, bool record_history)
{
    return navigation_load_begin_common(
        session, generation, url, method, body, body_length, content_type,
        maximum_bytes, timeout_ms, viewport_width, fonts, images,
        record_history, NULL);
}

NavigationLoad *navigation_load_begin_feed_page(
    NavigationSession *session, uint64_t generation, uint16_t first,
    size_t maximum_bytes, long timeout_ms, int viewport_width,
    const FontSet *fonts, bool record_history)
{
    if (!session || !session->page.document.feed_view || !session->page.feed_xml
        || session->page.feed_length > maximum_bytes) return NULL;
    return navigation_load_begin_common(session, generation, session->page.document_url,
        "GET", NULL, 0, NULL, maximum_bytes, timeout_ms, viewport_width, fonts,
        NULL, record_history, &first);
}

NavigationLoad *navigation_load_begin_url(
    NavigationSession *session, uint64_t generation, const char *url,
    size_t maximum_bytes, long timeout_ms, int viewport_width,
    const FontSet *fonts, const ImageResources *images,
    bool record_history)
{
    return navigation_load_begin_request(
        session, generation, url, "GET", NULL, 0, NULL, maximum_bytes,
        timeout_ms, viewport_width, fonts, images, record_history);
}

NavigationLoadStatus navigation_load_pump(
    NavigationLoad *load, const NavigationLoadQuota *quota)
{
    if (load == NULL || load->status != NAVIGATION_LOAD_PENDING) {
        return load == NULL ? NAVIGATION_LOAD_FAILED : load->status;
    }
    NavigationSession *session = load->session;
    if (session->cancelled || session->generation != load->generation) {
        navigation_load_cancel(load, "navigation generation was cancelled");
        return load->status;
    }
    bool defer_candidate_parse = load->low_memory_replacement
        && !load->incumbent_retired;
    uint64_t started = navigation_now_us();
    load->metrics.pump_calls++;
    if (!defer_candidate_parse && !load->xml_probe
        && (load->staged_body_length != 0 || load->staged_stall)) {
        NavigationParserCheckpointOutcome parser_outcome =
            navigation_load_process_staged_body(load, quota);
        if (parser_outcome == NAVIGATION_PARSER_CHECKPOINT_HARD_FAILURE) {
            navigation_load_set_error(
                load, NAVIGATION_LOAD_FAILED,
                "HTML parser rejected staged response body");
            navigation_load_release_staging(load);
            return load->status;
        }
        uint64_t elapsed = navigation_now_us() - started;
        load->metrics.total_pump_us += elapsed;
        if (elapsed > load->metrics.maximum_pump_us) {
            load->metrics.maximum_pump_us = elapsed;
        }
        if (load->staged_body_length != 0 || load->staged_stall) {
            return load->status;
        }
        /* Give control back after parser work instead of immediately entering
           transport again. This is the cooperative boundary callers can rely
           on even when a parser dependency overran its observed threshold. */
        load->metrics.quota_yields++;
        return load->status;
    }
    if (load->response_taken) {
        load->status = NAVIGATION_LOAD_READY_TO_FINISH;
        return load->status;
    }
    FetchPumpMetrics pump = {0};
    tilefinch_platform_trace_step("network-pump");
    (void) fetch_scheduler_pump_bounded(
        load->scheduler, 1, 10, quota == NULL ? NULL : &quota->fetch, &pump);
    session->performance.network_us += navigation_record_slice(
        session, NAVIGATION_SLICE_NETWORK, started, pump.body_bytes);
    load->metrics.body_bytes += pump.body_bytes;
    TILEFINCH_WORK_ADD(load_bytes, pump.body_bytes);
    load->metrics.body_callbacks += pump.body_callbacks;
    if (pump.peak_buffered_bytes > load->metrics.peak_buffered_bytes) {
        load->metrics.peak_buffered_bytes = pump.peak_buffered_bytes;
    }
    if (pump.quota_yielded) load->metrics.quota_yields++;
    (void) fetch_scheduler_stream_metrics(
        load->scheduler, load->request_id, &load->metrics.stream);
    if (!defer_candidate_parse && !load->xml_probe) {
        NavigationParserCheckpointOutcome parser_outcome =
            navigation_load_process_staged_body(load, quota);
        if (parser_outcome == NAVIGATION_PARSER_CHECKPOINT_HARD_FAILURE) {
            navigation_load_set_error(
                load, NAVIGATION_LOAD_FAILED,
                "HTML parser rejected staged response body");
            navigation_load_release_staging(load);
            return load->status;
        }
    }
    uint64_t total_elapsed = navigation_now_us() - started;
    load->metrics.total_pump_us += total_elapsed;
    if (total_elapsed > load->metrics.maximum_pump_us) {
        load->metrics.maximum_pump_us = total_elapsed;
    }
    /* Completion cannot be consumed until every callback byte has crossed
       the separately-budgeted parser boundary. */
    if (!defer_candidate_parse && !load->xml_probe
        && (load->staged_body_length != 0 || load->staged_stall)) {
        return load->status;
    }
    bool success = false;
    FetchStreamMetrics stream_metrics = {0};
    if (!fetch_scheduler_take_stream(
            load->scheduler, load->request_id, &success, &stream_metrics,
            &load->response)) return load->status;
    load->request_id = 0;
    load->response_completed_us = navigation_now_us();
    load->metrics.stream = stream_metrics;
    session->last_stream = stream_metrics;
    session->last_http_status = load->response.status_code;
    session->last_transport_code = load->response.transport_code;
    session->last_tls_verify_result = load->response.tls_verify_result;
    session->last_tls_verify_result_available =
        load->response.tls_verify_result_available;
    session->last_tls_verification_failed =
        load->response.tls_verification_failed;
    session->last_transport_timed_out = load->response.timed_out;
    session->last_chain = load->response.chain;
    session->last_response_limit_exceeded =
        load->response.response_limit_exceeded;
    session->last_tls12_compatibility_retry =
        load->response.tls12_compatibility_retry;
    snprintf(session->last_tls_version,
             sizeof(session->last_tls_version), "%s",
             load->response.tls_version);
    snprintf(session->last_tls_peer_issuer,
             sizeof(session->last_tls_peer_issuer), "%s",
             load->response.tls_peer_issuer);
    if (!success) {
        if (navigation_load_retry_zero_body_deadline(load)) {
            return load->status;
        }
        const char *detail = load->response.error;
        if (strcmp(detail, "stream consumer rejected response") == 0
            && session->last_error[0] != '\0') {
            detail = session->last_error;
        }
        if (site_identity_google_refusal(
                load->requested_url, NULL, 0, NULL, true))
            site_identity_google_refused(
                navigation_load_google_search(load));
        navigation_load_set_error(
            load, NAVIGATION_LOAD_FAILED,
            detail[0] == '\0' ? "navigation request failed" : detail);
        navigation_load_release_staging(load);
        return load->status;
    }
    snprintf(session->last_cf_mitigated,
             sizeof(session->last_cf_mitigated), "%s",
             load->response.cf_mitigated);
    snprintf(session->last_server, sizeof(session->last_server), "%s",
             load->response.server);
    const char *bot_wall_vendor = tilefinch_bot_wall_header_vendor(
        load->response.status_code, load->response.server,
        load->response.cf_mitigated, load->response.response_headers,
        load->response.response_headers_length);
    snprintf(session->last_bot_wall_vendor,
             sizeof(session->last_bot_wall_vendor), "%s",
             bot_wall_vendor == NULL ? "" : bot_wall_vendor);
    if (!load->response_cookies_accepted) {
        navigation_accept_response_cookies(
            session->browser_session, &load->request_context, &load->response,
            load->response.effective_url[0] == '\0'
              ? load->request_url : load->response.effective_url);
        load->response_cookies_accepted = true;
    }
    if (load->client_hint_retry_pending) {
        if (!navigation_load_retarget_client_hint_retry(load)) {
            navigation_load_set_error(
                load, NAVIGATION_LOAD_FAILED,
                "client-hint retry request context is invalid");
            navigation_load_release_staging(load);
            return load->status;
        }
        load->client_hint_retried = true;
        session->client_hint_retries++;
        if (!navigation_load_reset_for_retry(load)) {
            navigation_load_set_error(
                load, NAVIGATION_LOAD_FAILED,
                "HTML parser retry startup failed within the page budget");
            navigation_load_release_staging(load);
            return load->status;
        }
        fetch_result_destroy(&load->response);
        load->request_id = navigation_load_enqueue_fetch_request(load);
        if (load->request_id == 0) {
            navigation_load_set_error(load, NAVIGATION_LOAD_FAILED,
                                      "client-hint retry could not be queued");
            navigation_load_release_staging(load);
        }
        memset(&session->last_stream, 0, sizeof(session->last_stream));
        return load->status;
    }
    const char *effective = load->response.effective_url[0] == '\0'
        ? load->request_url : load->response.effective_url;
    if (!tilefinch_url_normalize(effective, load->effective_history_url,
                              sizeof(load->effective_history_url))
        || !tilefinch_url_request_key(effective, load->effective_url,
                                sizeof(load->effective_url))) {
        navigation_load_set_error(load, NAVIGATION_LOAD_FAILED,
                                  "effective navigation URL is invalid");
        navigation_load_release_staging(load);
        return load->status;
    }
    /* Keep XML out of the executable HTML parser until the feed renderer
       has accepted it. Staging owns both cancellation and retry cleanup. */
    if (load->xml_probe) {
        if (load->expect_feed || feed_content_type(load->response.content_type, false)
            || feed_xml_root(load->staged_body, load->staged_body_length)) {
            if (!navigation_render_feed(load)) {
                navigation_load_set_error(load, NAVIGATION_LOAD_FAILED,
                    "Feed unavailable or contains no readable entries");
                navigation_load_release_staging(load);
                return load->status;
            }
        }
        /* Re-enter the ordinary quota-controlled parser on the next pump.
           The scheduler has already handed over its response exactly once. */
        load->xml_probe = false;
        load->response_taken = true;
        if (!defer_candidate_parse && (load->staged_body_length || load->staged_stall))
            return load->status;
    }
    load->response_taken = true;
    load->status = NAVIGATION_LOAD_READY_TO_FINISH;
    return load->status;
}

static bool navigation_load_history_url(
    const NavigationLoad *load, char output[NAVIGATION_URL_LIMIT])
{
    return navigation_response_document_url(load->effective_history_url,
                                            load->requested_url, output);
}

static bool navigation_load_finalize_parse(NavigationLoad *load)
{
    NavigationSession *session = load->session;
    /* A value that fills the buffer was cut short: ignore it rather than
       follow a different URL than the server named. */
    if (fetch_response_header_value(&load->response, "refresh",
                                    load->refresh_header,
                                    sizeof(load->refresh_header))
        && strlen(load->refresh_header) + 1u >= sizeof(load->refresh_header))
        load->refresh_header[0] = '\0';
    load->response_referrer_policy[0] = '\0';
    bool referrer_policy_header_present = false;
    if (!fetch_response_referrer_policy(
            &load->response, &referrer_policy_header_present,
            load->response_referrer_policy)) {
        navigation_load_set_error(
            load, NAVIGATION_LOAD_FAILED,
            "response Referrer-Policy metadata is invalid");
        return false;
    }
    if (load->low_memory_replacement
        && !navigation_load_parse_after_incumbent_retirement(load)) {
        navigation_load_set_error(
            load, NAVIGATION_LOAD_FAILED,
            "low-memory replacement parser startup failed after "
            "incumbent retirement");
        return false;
    }
    NavigationDocumentStream *stream = load->document_stream;
    /* Speculative preloads are opportunistic. Never wait for them at the
       transactional EOF boundary; blocking resources are resolved by the
       candidate pipeline with their normal priority and failure rules. */
    uint64_t metadata_started = navigation_now_us();
    /* A document whose parser never reported its head closed keeps its
       declarations at end of input, before deferred scripts run. */
    if (!stream->optional_work_shed && stream->parser != NULL)
        media_declared_video_keep_parsed(&stream->parser->document);
    NavigationParserCheckpointOutcome metadata =
        navigation_stream_metadata_checkpoint(stream);
    if (metadata == NAVIGATION_PARSER_CHECKPOINT_HARD_FAILURE) {
        load->status = NAVIGATION_LOAD_FAILED;
        return false;
    }
    uint64_t metadata_finished = navigation_now_us();
    session->performance.parser_eof_metadata_us +=
        metadata_finished >= metadata_started
            ? metadata_finished - metadata_started : 0;
    uint64_t preload_started = metadata_finished;
    navigation_stream_launch_preloads(stream);
    navigation_stream_settle_preloads(stream);
    uint64_t preload_finished = navigation_now_us();
    session->performance.parser_eof_preload_us +=
        preload_finished >= preload_started
            ? preload_finished - preload_started : 0;
    /* The stream begins with the response policy and applies each valid
       document metadata update in tree order.  Persist that final policy
       even when the response header was nonempty. */
    snprintf(load->response_referrer_policy,
             sizeof(load->response_referrer_policy), "%s",
             stream->referrer_policy);
    if (!tilefinch_platform_cooperate(
            "navigation-eof", load->metrics.body_bytes)) {
        navigation_load_set_error(
            load, NAVIGATION_LOAD_CANCELLED,
            "navigation cancelled before parser finalization");
        return false;
    }
    uint64_t started = navigation_now_us();
    if (!document_parser_end_input(&load->parser)) {
        navigation_load_set_error(
            load, NAVIGATION_LOAD_FAILED,
            "HTML parser finalization failed within the page budget");
        return false;
    }
    /* EOF inserts nodes too, and nothing after the last parser-blocking
       script has reached an observer yet. The checkpoint accounts its
       own author time; keep it out of the parser slice. */
    uint64_t checkpoint_started = navigation_now_us();
    if (!navigation_stream_eof_parser_mutation_checkpoint(stream)) {
        load->status = NAVIGATION_LOAD_FAILED;
        return false;
    }
    uint64_t checkpoint_us = navigation_elapsed_us(
        checkpoint_started, navigation_now_us());
    started = checkpoint_us > UINT64_MAX - started
        ? UINT64_MAX : started + checkpoint_us;
    if (!document_parser_finish(&load->parser,
                                &load->finalized_document)) {
        navigation_load_set_error(
            load, NAVIGATION_LOAD_FAILED,
            "HTML parser finalization failed within the page budget");
        return false;
    }
    load->parser_active = false;
    load->finalized_document.feed_view = load->feed_view;
    uint64_t elapsed = navigation_record_slice(
        session, NAVIGATION_SLICE_PARSER, started,
        load->finalized_document.node_count);
    session->performance.parser_finish_us += elapsed;
    session->performance.parse_us += stream->parse_us + elapsed;
    load->metrics.finalize_work_units =
        load->finalized_document.node_count;
    stylesheet_document_resources_open_final_retry(
        &stream->stylesheet_resources);
    /* A fully successful parser sheet is authoritative at EOF and may
       be adopted by the final page. Preserve the existing rebuild path
       after any parser-time CSS failure so the final bounded retry is
       still attempted once transport pressure has cleared. */
    if (stream->blocking_stylesheets.failed != 0) {
        navigation_stream_release_blocking_stylesheet(stream);
    }
    load->finalize_phase = NAVIGATION_FINALIZE_BUILD;
    load->status = NAVIGATION_LOAD_FINALIZING;
    return true;
}

static void navigation_load_close_stream_after_build(NavigationLoad *load)
{
    if (load->document_stream != NULL) {
        navigation_stream_release(load->document_stream);
        load->document_stream = NULL;
    }
    load->parser_active = false;
    load->staging_released = true;
    budget_free(load->session->budget, load->staged_body);
    load->staged_body = NULL;
    load->staged_body_offset = 0;
    load->staged_body_length = 0;
    load->staged_body_capacity = 0;
    load->staged_stall = false;
}

static void navigation_load_record_timing_for_runtime(
    NavigationLoad *load, ScriptRuntime *runtime)
{
    if (load == NULL || runtime == NULL) return;
    uint64_t headers_elapsed_us = load->document_stream == NULL
        ? 0 : load->document_stream->response_headers_elapsed_us;
    ScriptNavigationTiming timing = navigation_timing_from_fetch(
        load->started_us, load->response_completed_us,
        headers_elapsed_us, &load->response);
    (void) script_runtime_record_navigation_timing(runtime, &timing);
}

static bool navigation_load_finalize_build(NavigationLoad *load)
{
    NavigationSession *session = load->session;
    NavigationSession *candidate = load->candidate_session;
    bool built = true;
    if (candidate == NULL) {
        if (load->document_stream != NULL) {
            /* Request keys are normalized and omit fragments. An effective
               target different from the saved document needs the full path. */
            load->document_stream->basic_history_target =
                load->suppress_streaming_preview
                && strcmp(load->request_url, load->effective_url) == 0;
        }
        /* The network response is complete before final parser scripts run.
           Update the retained navigation entry on the streaming realm now,
           so author code observes the same responseEnd a browser would. */
        if (load->document_stream != NULL) {
            navigation_load_record_timing_for_runtime(
                load, load->document_stream->runtime);
        }
        candidate = budget_malloc(session->budget, sizeof(*candidate));
        if (candidate == NULL
            && load->document_stream != NULL
            && !load->document_stream->optional_work_shed) {
            /* The parsed server DOM is authoritative and already complete.
               If only the fixed transactional shell no longer fits beside
               optional author/runtime resource state, shed that state and
               retry once.  This preserves rollback and the PSP page ceiling
               while allowing large server-rendered pages to commit as
               navigable static documents. */
            navigation_stream_shed_optional_work(
                load->document_stream,
                "Optional page work stopped to finish a large document",
                true);
            candidate = budget_malloc(
                session->budget, sizeof(*candidate));
        }
        if (candidate == NULL) {
            navigation_load_set_error(
                load, NAVIGATION_LOAD_FAILED,
                "candidate session staging exceeded the page budget");
            return false;
        }
        *candidate = *session;
        candidate->form_submission_body = NULL;
        memset(&candidate->compiled_stylesheet_cache, 0,
               sizeof(candidate->compiled_stylesheet_cache));
        memset(&candidate->compiled_stylesheet_cache_external_stats, 0,
               sizeof(candidate->compiled_stylesheet_cache_external_stats));
        candidate->compiled_stylesheet_cache_fingerprint = 0;
        candidate->compiled_stylesheet_cache_resource_signature = 0;
        candidate->compiled_stylesheet_cache_retained_bytes = 0;
        candidate->compiled_stylesheet_cache_ready = false;
        navigation_compiled_stylesheet_cache_move(candidate, session);
        memset(&candidate->page, 0, sizeof(candidate->page));
        candidate->candidate_prepare = NULL;
        candidate->candidate_graph_prepare = NULL;
        candidate->candidate_abort = NULL;
        candidate->candidate_commit = NULL;
        candidate->candidate_commit_opaque = NULL;
        snprintf(candidate->pending_response_referrer_policy,
                 sizeof(candidate->pending_response_referrer_policy), "%s",
                 load->response_referrer_policy);
        snprintf(candidate->pending_refresh_header,
                 sizeof(candidate->pending_refresh_header), "%s",
                 load->refresh_header);
        load->candidate_session = candidate;
        built = navigation_commit_document(
            candidate, load->generation, load->commit_url,
            &load->finalized_document, load->viewport_width,
            load->fonts, load->images, false,
            load->document_stream, NULL,
            true, true, &load->layout_job,
            &load->layout_preview_candidate);
#ifdef TILEFINCH_PSP_VALIDATION_LOG
        char phase_message[320];
        snprintf(phase_message, sizeof(phase_message),
            "tilefinch-candidate-phases: built=%d layout-pending=%d "
            "script=%lluus style=%lluus resource=%lluus layout=%lluus "
            "runtime=%lluus counter-rules=%zu nodes=%zu "
            "css-commit=%lluus adopted=%zu commit-appends=%zu\n",
            built, load->layout_job != NULL,
            (unsigned long long) candidate->performance.script_us,
            (unsigned long long) candidate->performance.style_us,
            (unsigned long long) candidate->performance.resource_us,
            (unsigned long long) candidate->performance.layout_us,
            (unsigned long long) candidate->performance.runtime_us,
            candidate->page.stylesheet.count,
            candidate->page.document.node_count,
            (unsigned long long)
                candidate->performance.stylesheet_resource_us,
            candidate->performance.blocking_stylesheet_adoptions,
            candidate->performance
                .blocking_stylesheet_commit_continuations);
        tilefinch_platform_log_message(phase_message);
        snprintf(phase_message, sizeof(phase_message),
            "tilefinch-candidate-images: deferred=%zu runtime=%d attempted=%zu loaded=%zu "
            "traverse=%lluus node-style=%lluus pseudo-style=%lluus drain=%lluus "
            "prefilter=%zu/%zu",
            candidate->page.deferred_image_count, candidate->page.runtime != NULL,
            candidate->page.images.stats.attempted, candidate->page.images.stats.loaded,
            (unsigned long long) candidate->page.images.stats.traversal_us,
            (unsigned long long) candidate->page.images.stats.node_style_resolve_us,
            (unsigned long long) candidate->page.images.stats.pseudo_style_resolve_us,
            (unsigned long long) candidate->page.images.stats.drain_us,
            candidate->page.images.stats.discovery_prefilter_skips,
            candidate->page.images.stats.discovery_prefilter_checks);
        tilefinch_platform_log_message(phase_message);
#endif
        if (built) navigation_load_record_timing_for_runtime(
            load, candidate->page.runtime);
        if (built && load->layout_job != NULL) {
            load->layout_pressure_retried =
                candidate->performance.stylesheet_pressure_fallbacks
                    > session->performance.stylesheet_pressure_fallbacks;
            return true;
        }
    } else if (load->layout_job != NULL) {
        size_t failures_before = session->budget->failure_count;
        size_t injected_before = session->budget->injected_failure_count;
        LayoutBuildStatus layout_status =
            layout_build_job_pump(load->layout_job);
        if (layout_status == LAYOUT_BUILD_PENDING) return true;
        if (layout_status == LAYOUT_BUILD_FAILED
            && !load->layout_pressure_retried
            && session->budget->failure_count > failures_before
            && session->budget->injected_failure_count == injected_before) {
            /* Startup admission only covers the job shell. Its later context
               and flow allocations can also refuse beside the incumbent.
               Release the failed job before replacing optional author CSS,
               and resume once; never retry cancellation or injected faults. */
            load->layout_pressure_retried = true;
            layout_build_job_destroy(load->layout_job);
            load->layout_job = NULL;
            layout_reuse_cache_destroy(candidate->page.layout_reuse);
            candidate->page.layout_reuse = NULL;
            if (navigation_install_minimal_stylesheet_fallback(candidate)) {
                const ImageResources *candidate_images =
                    candidate->external_resources_enabled
                        ? &candidate->page.images : load->images;
                load->layout_job = layout_build_job_begin(
                    session->budget, &candidate->page.document,
                    &candidate->page.stylesheet, load->fonts, candidate_images,
                    &candidate->viewport, NULL);
                if (load->layout_job != NULL) return true;
            }
        }
#ifdef TILEFINCH_LAYOUT_DIFF
        layout_validation_set_cause("load-commit");
#endif
        if (layout_status != LAYOUT_BUILD_COMPLETE
            || !layout_build_job_take(
                   load->layout_job, &candidate->page.layout)) {
            navigation_note_layout_failure(
                candidate, load->layout_job == NULL
                    ? LAYOUT_BUILD_FAILED_AT_STARTUP
                    : layout_build_job_failure_phase(load->layout_job),
                layout_status == LAYOUT_BUILD_CANCELLED,
                session->budget->failure_count - failures_before);
            built = false;
        } else {
            layout_build_job_destroy(load->layout_job);
            load->layout_job = NULL;
            uint64_t final_layout_elapsed =
                navigation_record_layout_slices_elapsed(
                    candidate, candidate->page.layout.performance.total_us,
                    &candidate->page.layout);
            candidate->performance.layout_us += final_layout_elapsed;
            candidate->performance.final_layout_us += final_layout_elapsed;
            const ImageResources *candidate_images =
                candidate->external_resources_enabled
                    ? &candidate->page.images : load->images;
            built = navigation_finish_authoritative_layout(
                candidate, load->commit_url,
                load->document_stream,
                NULL, load->layout_preview_candidate,
                load->fonts, candidate_images);
            if (built) {
                candidate->replacement_failure_overlay_active = false;
                candidate->replacement_failure_message[0] = '\0';
                candidate->page.committed_us = navigation_now_us();
                candidate->loads_committed++;
            }
        }
    }
    load->metrics.finalize_work_units = candidate->page.document.node_count;
    if (candidate->page.layout.count
        <= SIZE_MAX - load->metrics.finalize_work_units) {
        load->metrics.finalize_work_units += candidate->page.layout.count;
    } else {
        load->metrics.finalize_work_units = SIZE_MAX;
    }
    if (!built) {
        snprintf(session->last_error, sizeof(session->last_error), "%s",
                 candidate->last_error[0] == '\0'
                   ? "candidate page construction failed"
                   : candidate->last_error);
        session->last_layout_failure = candidate->last_layout_failure;
        snprintf(session->last_script_error_context,
                 sizeof(session->last_script_error_context), "%s",
                 candidate->last_script_error_context);
        navigation_load_release_candidate(load);
        return false;
    }
    navigation_load_record_timing_for_runtime(
        load, candidate->page.runtime);
    navigation_load_close_stream_after_build(load);
    load->finalize_phase = NAVIGATION_FINALIZE_COMMIT;
    return true;
}

static void navigation_page_relocate_runtime_storage(
    NavigationSession *session)
{
    if (session == NULL) return;
    if (session->page.runtime != NULL) {
        script_runtime_set_canvas_author_font_policy(session->page.runtime,
            navigation_canvas_author_fonts_allowed, session);
        script_runtime_relocate_document_storage(
            session->page.runtime, &session->page.document);
        /* set_layout snapshots the stylesheet generations. Rebind every
           input it reads before touching the moved layout: the candidate
           session which held the old inline stylesheet is already freed. */
        script_runtime_set_stylesheet(session->page.runtime,
                                      &session->page.stylesheet);
        script_runtime_set_layout(session->page.runtime,
                                  &session->page.layout,
                                  session->viewport.css_height);
        script_runtime_set_geometry_layout_callback(session->page.runtime,
            navigation_flush_committed_geometry, session);
        script_runtime_set_sheet_settle_callback(session->page.runtime,
            navigation_settle_read_sheets, session);
        /* Transactional promotion memcpy-moves the inline NavigationPage.
           The realm's publication target must follow that move just like
           its document, layout, and stylesheet views.  Otherwise a later
           canvas/WebGL animation frame writes through the freed candidate
           session address and its native surface becomes orphaned. */
        script_runtime_set_images(session->page.runtime,
                                  &session->page.images);
        script_runtime_relocate_messaging_opaque(session->page.runtime,
                                                 session);
        /* The retirement observer also retains the session address. */
        script_runtime_relocate_node_retirement_opaque(session->page.runtime,
                                                       session);
        navigation_bind_node_retirement(session);
    }
    for (size_t i = 0; i < session->page.frame_count; i++) {
        NavigationFrame *frame = &session->page.frames[i];
        script_runtime_set_canvas_author_font_policy(frame->runtime,
            navigation_canvas_author_fonts_allowed, session);
        script_runtime_set_images(frame->runtime, &frame->images);
        script_runtime_relocate_document_storage(frame->runtime,
                                                 &frame->document);
        script_runtime_relocate_messaging_opaque(frame->runtime, session);
    }
}

static bool navigation_load_finalize_commit(NavigationLoad *load)
{
    NavigationSession *session = load->session;
    NavigationSession *candidate = load->candidate_session;
    if (candidate == NULL || !candidate->page.loaded) {
        navigation_load_set_error(load, NAVIGATION_LOAD_FAILED,
                                  "candidate page is not prepared");
        return false;
    }
    /* Managed verification pages sometimes navigate themselves to a second
       challenge response whose script cannot complete on this platform.  A
       one-command, visually empty candidate must not replace the already
       useful verification screen: the transactional incumbent is both more
       informative and still owns the live challenge runtime.  This is a
       presentation safeguard, not a challenge bypass; a candidate with any
       visible text or image commits normally. */
    if (strcmp(load->response.cf_mitigated, "challenge") == 0
        && session->page.loaded
        && !navigation_preview_has_visible_content(
               &candidate->page.layout,
               candidate->viewport.css_width,
               candidate->viewport.css_height)) {
        navigation_load_set_error(
            load, NAVIGATION_LOAD_FAILED,
            "verification response did not produce a visible page");
        return false;
    }
    NavigationCandidatePrepareCallback prepare = session->candidate_prepare;
    NavigationCandidatePrepareCallback graph_prepare = session->candidate_graph_prepare;
    NavigationCandidateFinalizeCallback abort = session->candidate_abort;
    NavigationCandidateFinalizeCallback commit = session->candidate_commit;
    void *hook_opaque = session->candidate_commit_opaque;
    bool hook_prepared = false;
    if (prepare != NULL && graph_prepare != NULL
        && !graph_prepare(hook_opaque, candidate)) {
        abort(hook_opaque);
        navigation_load_set_error(load, NAVIGATION_LOAD_FAILED,
                                  "candidate state restoration failed");
        return false;
    }
    lxb_html_document_t *candidate_document = candidate->page.document.html;
    ScriptRuntime *candidate_runtime = candidate->page.runtime;
    DrawCommand *candidate_commands = candidate->page.layout.commands;
    FetchScheduler *candidate_scheduler =
        candidate->page.resource_scheduler;
    FetchSchedulerDomain *candidate_domain = candidate->page.fetch_domain;
    if (prepare != NULL) {
        hook_prepared = true;
        if (!prepare(hook_opaque, candidate)
            || session->generation != load->generation
            || session->cancelled
            || candidate->page.document.html != candidate_document
            || candidate->page.runtime != candidate_runtime
            || candidate->page.layout.commands != candidate_commands
            || candidate->page.resource_scheduler != candidate_scheduler
            || candidate->page.fetch_domain != candidate_domain) {
            abort(hook_opaque);
            snprintf(session->last_error, sizeof(session->last_error), "%s",
                     "candidate commit preparation failed or changed "
                     "candidate");
            navigation_load_set_error(
                load, NAVIGATION_LOAD_FAILED,
                "candidate commit preparation failed or changed candidate");
            return false;
        }
    }
    if ((load->record_history
         && !history_push(session, load->commit_url,
                          candidate->page.document.title,
                          candidate->page.history_document_id))
        || (load->replace_history
            && !history_replace_current(session, load->commit_url,
                                        candidate->page.document.title,
                                        candidate->page.history_document_id))) {
        if (hook_prepared) abort(hook_opaque);
        navigation_load_set_error(load, NAVIGATION_LOAD_FAILED,
                                  "history entry allocation failed");
        return false;
    }
    NavigationEntry *history = session->history;
    size_t history_capacity = session->history_capacity;
    size_t history_count = session->history_count;
    size_t history_index = session->history_index;
    size_t history_pruned = session->history_pruned;
    char *user_css = session->user_css;
    size_t user_css_length = session->user_css_length;
    char *form_submission_body = session->form_submission_body;
    /* The live session's refresh run: user input during the load reset it
       after the candidate copied the session. */
    NavigationRefreshStats refresh_stats = session->refresh;
    bool candidate_uses_page_images =
        candidate->images == &candidate->page.images;
    /* Charge incumbent teardown to the candidate's accumulated performance
       record, then move the fully prepared page in one no-fail boundary. */
    if (load->feed_view) {
        candidate->page.feed_start = load->feed_start;
        candidate->page.feed_next = load->feed_next;
        if (load->local_feed) {
            candidate->page.feed_xml = session->page.feed_xml;
            candidate->page.feed_length = session->page.feed_length;
            session->page.feed_xml = NULL;
        } else {
            candidate->page.feed_xml = load->feed_xml;
            candidate->page.feed_length = load->feed_length;
            load->feed_xml = NULL;
        }
    }
    navigation_compiled_stylesheet_cache_store(candidate, &session->page);
    page_destroy_value(candidate, &session->page);
    Budget *budget = session->budget;
    memcpy(session, candidate, sizeof(*session));
    /* The stylesheet allocation and generation survive this move. Preserve
       style reuse across the first resource/font relayout after adoption. */
    layout_reuse_cache_rebind_stylesheet(
        session->page.layout_reuse, &candidate->page.stylesheet,
        &session->page.stylesheet);
    session->history = history;
    session->history_capacity = history_capacity;
    session->history_count = history_count;
    session->history_index = history_index;
    session->history_pruned = history_pruned;
    session->user_css = user_css;
    session->user_css_length = user_css_length;
    session->form_submission_body = form_submission_body;
    session->refresh = refresh_stats;
    if (candidate_uses_page_images) {
        /* images is a convenience pointer used by later relayouts. The
           candidate's inline NavigationPage changes address when its session
           is memcpy-promoted, even though the owned item allocations do not. */
        session->images = &session->page.images;
    }
    session->candidate_prepare = prepare;
    session->candidate_graph_prepare = graph_prepare;
    session->candidate_abort = abort;
    session->candidate_commit = commit;
    session->candidate_commit_opaque = hook_opaque;
    memset(&candidate->page, 0, sizeof(candidate->page));
    budget_free(budget, candidate);
    load->candidate_session = NULL;
    navigation_page_relocate_runtime_storage(session);
    if (load->record_history || load->replace_history) navigation_attach_history(session);
    /* The shell was staged against candidate's address. Publish the moved
       NavigationSession first, then let the no-fail commit callback repair
       its owner pointers before exposing the promoted shell. */
    if (hook_prepared) commit(hook_opaque);
    session->performance.completion_us = navigation_now_us()
                                         - load->started_us;
    load->finalize_phase = NAVIGATION_FINALIZE_DONE;
    load->status = NAVIGATION_LOAD_SUCCEEDED;
    navigation_load_report_replacement_outcome(load, true);
    return true;
}

static bool navigation_load_finish_step(NavigationLoad *load)
{
    switch (load->finalize_phase) {
    case NAVIGATION_FINALIZE_PARSE:
        return navigation_load_finalize_parse(load);
    case NAVIGATION_FINALIZE_BUILD:
        return navigation_load_finalize_build(load);
    case NAVIGATION_FINALIZE_COMMIT:
        return navigation_load_finalize_commit(load);
    case NAVIGATION_FINALIZE_DONE:
        return true;
    default:
        return false;
    }
}

bool navigation_load_finish(NavigationLoad *load,
                            const NavigationLoadQuota *quota)
{
    if (load == NULL) return false;
    if (load->status == NAVIGATION_LOAD_SUCCEEDED) return true;
    if (load->status != NAVIGATION_LOAD_READY_TO_FINISH
        && load->status != NAVIGATION_LOAD_FINALIZING) return false;
    if (load->session->cancelled
        || load->session->generation != load->generation) {
        navigation_load_cancel(load, "navigation generation was cancelled");
        return false;
    }
    if (load->commit_url[0] == '\0'
        && !navigation_load_history_url(load, load->commit_url)) {
        navigation_load_set_error(load, NAVIGATION_LOAD_FAILED,
                                  "history URL canonicalization failed");
        navigation_load_release_staging(load);
        return false;
    }
    do {
        uint64_t started = navigation_now_us();
        size_t before_work = load->metrics.finalize_work_units;
        bool advanced = navigation_load_finish_step(load);
        uint64_t elapsed = navigation_now_us() - started;
#ifdef TILEFINCH_PSP_VALIDATION_LOG
        if (elapsed >= UINT64_C(100000)) {
            char message[160];
            snprintf(message, sizeof(message),
                "tilefinch-finalize-step: next=%u elapsed=%lluus layout-pending=%d",
                (unsigned) load->finalize_phase, (unsigned long long) elapsed,
                load->layout_job != NULL);
            tilefinch_platform_log_message(message);
        }
#endif
        load->metrics.finalize_us += elapsed;
        load->metrics.finalize_slices++;
        load->metrics.finalize_phase = (size_t) load->finalize_phase;
        size_t phase_work = load->metrics.finalize_work_units >= before_work
            ? load->metrics.finalize_work_units - before_work
            : load->metrics.finalize_work_units;
        if (quota != NULL
            && ((quota->maximum_finalize_time_us != 0
                 && elapsed > quota->maximum_finalize_time_us)
                || (quota->maximum_finalize_work_units != 0
                    && phase_work
                       > quota->maximum_finalize_work_units))) {
            load->metrics.finalize_quota_exceeded = true;
        }
        if (!advanced) {
            if (load->status != NAVIGATION_LOAD_CANCELLED) {
                load->status = NAVIGATION_LOAD_FAILED;
                navigation_load_release_staging(load);
            }
            if (load->session->last_script_error_context[0] == '\0') {
                capture_cached_script_error(
                    load->session, load->session->last_error);
            }
            navigation_load_report_replacement_outcome(load, false);
            return false;
        }
        if (load->status == NAVIGATION_LOAD_SUCCEEDED) return true;
        if (quota != NULL) {
            load->metrics.finalize_yields++;
            return false;
        }
    } while (load->status == NAVIGATION_LOAD_FINALIZING);
    return load->status == NAVIGATION_LOAD_SUCCEEDED;
}

NavigationLoadStatus navigation_load_status(const NavigationLoad *load)
{
    return load == NULL ? NAVIGATION_LOAD_FAILED : load->status;
}

#if !defined(__PSP__)
bool navigation_test_load_blocking_stylesheet_ready(
    const NavigationLoad *load)
{
    return load != NULL && load->document_stream != NULL
        && load->document_stream->blocking_stylesheet_ready;
}
#endif

bool navigation_load_metrics(const NavigationLoad *load,
                             NavigationLoadMetrics *metrics)
{
    if (load == NULL || metrics == NULL) return false;
    *metrics = load->metrics;
    if (load->status == NAVIGATION_LOAD_PENDING && load->request_id != 0) {
        (void) fetch_scheduler_stream_metrics(
            load->scheduler, load->request_id, &metrics->stream);
    }
    metrics->progress_units = metrics->body_bytes
        + metrics->stream.downloaded_bytes + metrics->finalize_slices
        + metrics->finalize_work_units;
    /* A blocking sheet deliberately pauses HTML delivery while its CSS is
       consumed in slices. Count actual source advancement, not preparation
       polls, so slow parsing progresses without keeping a stuck fetch alive. */
    metrics->parser_progress_units = 0;
    if (load->document_stream != NULL) {
        metrics->progress_units += stylesheet_sliced_parse_progress(
            load->document_stream->style_prepare.deferral.parse);
        metrics->parser_progress_units =
            load->document_stream->parsed_body_bytes;
    }
    if (load->candidate_session != NULL
        && load->candidate_session->page.runtime != NULL) {
        ScriptRuntimeTelemetry telemetry;
        script_runtime_telemetry(load->candidate_session->page.runtime,
                                 &telemetry);
        metrics->progress_units += telemetry.scripts_evaluated
            + telemetry.dom_mutations;
        metrics->scripts_evaluated = telemetry.scripts_evaluated;
    } else if (load->document_stream != NULL
               && load->document_stream->runtime != NULL
               && !load->document_stream->runtime_transferred) {
        /* The parser's realm, before the candidate page adopts it. */
        ScriptRuntimeTelemetry telemetry;
        script_runtime_telemetry(load->document_stream->runtime, &telemetry);
        metrics->scripts_evaluated = telemetry.scripts_evaluated;
        metrics->parser_progress_units += telemetry.scripts_evaluated;
    }
    metrics->response_received = load->response_taken
        || (load->status == NAVIGATION_LOAD_PENDING && load->request_id != 0
            && fetch_scheduler_request_complete(load->scheduler,
                                                load->request_id));
    if (load->status == NAVIGATION_LOAD_SUCCEEDED) {
        metrics->completion_per_mille = 1000;
    } else if (metrics->finalize_slices != 0
               || load->status == NAVIGATION_LOAD_FINALIZING) {
        static const size_t phase_progress[] = {740, 830, 940, 990};
        size_t phase = metrics->finalize_phase;
        if (phase >= sizeof(phase_progress) / sizeof(phase_progress[0]))
            phase = sizeof(phase_progress) / sizeof(phase_progress[0]) - 1u;
        metrics->completion_per_mille = phase_progress[phase];
    } else if (load->status == NAVIGATION_LOAD_READY_TO_FINISH) {
        metrics->completion_per_mille = 720;
    } else {
        size_t received = metrics->stream.downloaded_bytes != 0
            ? metrics->stream.downloaded_bytes : metrics->body_bytes;
        size_t total = metrics->stream.download_total_bytes;
        size_t network_progress = 0;
        if (total != 0) {
            if (received > total) received = total;
            network_progress = received > SIZE_MAX / 650u
                ? 650u : received * 650u / total;
        } else if (received != 0) {
            /* An honest bounded estimate for chunked/unknown-length bodies:
               it approaches, but never claims, the end of the network phase. */
            const size_t horizon = 128u * 1024u;
            size_t denominator = received > SIZE_MAX - horizon
                ? SIZE_MAX : received + horizon;
            network_progress = received > SIZE_MAX / 600u
                ? 600u : received * 600u / denominator;
        }
        metrics->completion_per_mille =
            (metrics->stream.headers_delivered ? 50u : 10u)
            + network_progress;
        if (metrics->completion_per_mille > 700u)
            metrics->completion_per_mille = 700u;
    }
    return true;
}

void navigation_load_cancel(NavigationLoad *load, const char *reason)
{
    if (load == NULL || load->status == NAVIGATION_LOAD_SUCCEEDED
        || load->status == NAVIGATION_LOAD_FAILED
        || load->status == NAVIGATION_LOAD_CANCELLED) return;
    const char *message = reason == NULL || reason[0] == '\0'
        ? "navigation cancelled" : reason;
    if (load->request_id != 0) {
        (void) fetch_scheduler_cancel(load->scheduler, load->request_id,
                                     message);
        bool ignored = false;
        FetchStreamMetrics stream = {0};
        (void) fetch_scheduler_take_stream(
            load->scheduler, load->request_id, &ignored, &stream,
            &load->response);
        load->metrics.stream = stream;
        load->session->last_stream = stream;
        load->request_id = 0;
    }
    if (load->session->generation == load->generation
        && !load->session->cancelled) {
        navigation_cancel(load->session, load->generation);
    }
    navigation_load_set_error(load, NAVIGATION_LOAD_CANCELLED, message);
    navigation_load_release_staging(load);
    navigation_load_report_replacement_outcome(load, false);
}

const LayoutDocument *navigation_load_retained_preview(
    NavigationLoad *load, bool *images_changed)
{
    if (images_changed != NULL) *images_changed = false;
    if (load == NULL || load->document_stream == NULL) return NULL;
    NavigationDocumentStream *stream = load->document_stream;
    NavigationRetainedPreview *live = navigation_stream_live_preview(stream);
    if (live == NULL) return NULL;
    bool changed = navigation_retained_preview_resolve_images(
        live, navigation_stream_preview_images(stream));
    if (images_changed != NULL) *images_changed = changed;
    return &live->layout;
}

bool navigation_load_resolve_preview_link(
    NavigationLoad *load, const char *href, size_t length,
    char *url, size_t capacity, bool *same_document)
{
    if (same_document != NULL) *same_document = false;
    if (load == NULL || load->document_stream == NULL || href == NULL
        || length == 0 || length >= NAVIGATION_URL_LIMIT || url == NULL)
        return false;
    const NavigationDocumentStream *stream = load->document_stream;
    char reference[NAVIGATION_URL_LIMIT];
    memcpy(reference, href, length);
    reference[length] = '\0';
    const char *base = stream->resource_base_url[0] != '\0'
        ? stream->resource_base_url : stream->document_url;
    if (!fetch_resolve_url(base, reference, url, capacity)) return false;
    if (same_document != NULL) {
        const char *hash = strchr(url, '#');
        size_t document_length = strcspn(stream->document_url, "#");
        *same_document = hash != NULL
            && (size_t) (hash - url) == document_length
            && strncmp(url, stream->document_url, document_length) == 0;
    }
    return true;
}

void navigation_load_destroy(NavigationLoad *load)
{
    if (load == NULL) return;
    Budget *budget = load->session == NULL ? NULL : load->session->budget;
    if (load->status == NAVIGATION_LOAD_PENDING
        || load->status == NAVIGATION_LOAD_READY_TO_FINISH
        || load->status == NAVIGATION_LOAD_FINALIZING) {
        navigation_load_cancel(load, "navigation load was released");
    }
    navigation_load_release_staging(load);
    if (load->status != NAVIGATION_LOAD_SUCCEEDED) {
        navigation_load_report_replacement_outcome(load, false);
    }
    fetch_scheduler_destroy(load->scheduler);
    fetch_result_destroy(&load->response);
    budget_free(budget, load->feed_xml);
    budget_free(budget, load->body);
    budget_free(budget, load->staged_body);
    budget_free(budget, load);
}

bool navigation_load_request_handoff(
    NavigationSession *session, uint64_t generation, const char *url,
    const char *method, const char *body, size_t body_length,
    const char *content_type, size_t maximum_bytes, long timeout_ms,
    int viewport_width, const FontSet *fonts, const ImageResources *images,
    bool record_history, char *adapter_redirect, size_t redirect_capacity)
{
    if (adapter_redirect != NULL && redirect_capacity != 0)
        adapter_redirect[0] = '\0';
    NavigationLoad *load = navigation_load_begin_request(
        session, generation, url, method, body, body_length, content_type,
        maximum_bytes, timeout_ms, viewport_width, fonts, images,
        record_history);
    if (load == NULL) return false;
    while (navigation_load_status(load) == NAVIGATION_LOAD_PENDING) {
        (void) navigation_load_pump(load, NULL);
    }
    const char *redirect = navigation_load_adapter_redirect(load);
    if (redirect != NULL && adapter_redirect != NULL) {
        if (strlen(redirect) < redirect_capacity)
            memcpy(adapter_redirect, redirect, strlen(redirect) + 1u);
        else
            snprintf(session->last_error, sizeof(session->last_error), "%s",
                     "site adapter address does not fit the hand-over");
    }
    bool success = redirect == NULL
        && navigation_load_status(load) == NAVIGATION_LOAD_READY_TO_FINISH
        && navigation_load_finish(load, NULL);
    navigation_load_destroy(load);
    return success;
}

bool navigation_load_request(NavigationSession *session,
                             uint64_t generation, const char *url,
                             const char *method, const char *body,
                             size_t body_length, const char *content_type,
                             size_t maximum_bytes, long timeout_ms,
                             int viewport_width, const FontSet *fonts,
                             const ImageResources *images,
                             bool record_history)
{
    return navigation_load_request_handoff(
        session, generation, url, method, body, body_length, content_type,
        maximum_bytes, timeout_ms, viewport_width, fonts, images,
        record_history, NULL, 0);
}

bool navigation_load_chain_facts(const NavigationLoad *load,
                                 FetchChainFacts *chain, long *http_status)
{
    if (load == NULL || chain == NULL || http_status == NULL) return false;
    if (load->request_id != 0)
        return fetch_scheduler_request_chain(
            load->scheduler, load->request_id, chain, http_status);
    *chain = load->response.chain;
    *http_status = load->response.status_code;
    return true;
}

const char *navigation_load_adapter_redirect(const NavigationLoad *load)
{
    return load != NULL && load->adapter_redirect
        ? load->effective_history_url : NULL;
}

const char *navigation_load_download_filename(const NavigationLoad *load)
{
    return load != NULL && load->download_filename[0] != '\0'
        ? load->download_filename : NULL;
}

bool navigation_load_no_content(const NavigationLoad *load)
{
    return load != NULL && load->no_content;
}

const char *navigation_load_media_audio_url(const NavigationLoad *load)
{
    return load != NULL && load->media_audio
        ? load->effective_url : NULL;
}

bool navigation_load_url(NavigationSession *session, uint64_t generation,
                         const char *url, size_t maximum_bytes,
                         long timeout_ms, int viewport_width,
                         const FontSet *fonts,
                         const ImageResources *images,
                         bool record_history)
{
    return navigation_load_request(session, generation, url, "GET", NULL, 0,
                                   NULL, maximum_bytes, timeout_ms,
                                   viewport_width, fonts, images,
                                   record_history);
}

size_t navigation_yield_preloaded_scripts(NavigationLoad *load,
                                          size_t needed)
{
    NavigationDocumentStream *stream =
        load == NULL ? NULL : load->document_stream;
    if (stream == NULL) return 0;
    size_t freed = 0;
    for (size_t i = 0; i < stream->preload_count && freed < needed; i++)
        freed += navigation_stream_release_held_preload(
            stream, &stream->preloads[i]);
    if (freed < needed && !stream->runtime_transferred)
        freed += script_runtime_release_preloaded_scripts(
            stream->runtime, needed - freed);
    return freed;
}

/* Lab diagnostics shared by main() and the command loop: the usage text,
   the HTTP replay ledger, visual evidence records, DOM lookups, text
   checksums, the interaction trace, DOM dumps and the text metrics dump.
   Part of the interactive lab (src/interactive/interactive_internal.h). */

#include "interactive/interactive_internal.h"

void interactive_usage(const char *program)
{
    fprintf(stderr,
            "usage: %s [--fixture FILE | --url URL] [--fetch-scripts] "
            "[--no-javascript] [--ticks N] [--tick-ms N] [--focus-next N] [--type TEXT] "
            "[--media-file MP4 | --media-url URL] "
            "[--pace-real-time] "
            "[--focus-id ID] [--click-selector CSS] [--interaction-ticks N] "
            "[--post-click-selector CSS] [--post-click-from-top] "
            "[--activate] [--follow-action] [--reload N] [--output FILE] "
            "[--user-css FILE] "
            "[--scroll-y N | --scroll-bottom] "
            "[--limit-mb N] [--psp-profile strict|realistic] [--psp-fonts] "
            "[--glyph-pack FILE COMPONENT-ID] "
            "[--low-memory-navigation] "
            "[--adaptive-resources | --no-adaptive-resources] "
            "[--forced-dark] "
            "[--max-download-kb N] "
            "[--stylesheet-count 1..32] "
            "[--no-external-resources] [--manual-images] "
            "[--no-progressive-first-paint] [--relayout-preview-us N] "
            "[--pending-load] [--pending-load-page-downs N] [--pending-load-focus N] "
            "[--wpt-test-rendered] [--hide-cookie-banners] [--hide-page-ads] "
            "[--user-css-before-load] [--reader-mode] "
            "[--script-timeout-ms N] [--parser-script-time-limit-ms N] "
            "[--probe-script FILE] "
            "[--frame-probe-script FILE] [--frame-probe-event EVENT] "
            "[--frame-activate-event EVENT] [--frame-activate-delay-ticks N] "
            "[--frame-activate-pointer X Y] "
            "[--script-heap-mb N] [--script-total-mb N] "
            "[--script-file-kb N] [--script-count N] "
            "[--visual-state-marker TEXT] [--visual-evidence] "
            "[--viewport-css-width N] [--viewport-css-height N] [--page-zoom N] "
            "[--block-origin HOST]... "
            "[--content-blocker off|basic|custom] "
            "[--content-blocker-list FILE] "
            "[--trace-frames] [--trace-page] "
            "[--probe-usability] "
            "[--capture-http DIR | --capture-http-from-top-level N DIR | "
            "--replay-http DIR | --replay-http-response-keyed DIR] "
            "[--deterministic-replay-seed N] "
            "[--diagnostic-frame-safari] "
            "[--commands FILE | --interactive] [--loop-output-dir DIR] "
            "[--dump-text-metrics FILE] "
            "[--no-loop-capture] [--platform-sim]\n"
            "Scripted runs: use render PATH for checkpoints or --loop-output-dir DIR for all frames.\n",
            program);
}

void interactive_print_http_replay_ledger(void)
{
    FetchTraceReplayStats stats;
    if (!fetch_trace_replay_stats(&stats)) return;
    printf("http-replay-ledger mode=%s records=%zu claimed=%zu "
           "requests=%zu matched=%zu served=%zu rejected=%zu unmatched=%zu "
           "conflicts=%zu invalid=%zu shape-mismatches=%zu claimed-routes=",
           stats.response_keyed ? "response-keyed" : "strict",
           stats.record_count, stats.claimed_record_count,
           stats.request_count, stats.matched_request_count,
           stats.served_request_count, stats.rejected_request_count,
           stats.unmatched_request_count,
           stats.conflicting_request_count,
           stats.invalid_route_request_count,
           stats.request_shape_mismatch_count);
    bool any = false;
    for (size_t start = 0; start < stats.record_count;) {
        if (!fetch_trace_replay_record_was_claimed(start)) {
            start++;
            continue;
        }
        size_t end = start;
        while (end + 1 < stats.record_count
               && fetch_trace_replay_record_was_claimed(end + 1)) end++;
        printf("%s%zu", any ? "," : "", start);
        if (end != start) printf("-%zu", end);
        any = true;
        start = end + 1;
    }
    if (!any) printf("none");
    putchar('\n');
    if (stats.media_lane_request_count != 0 || stats.range_slice_count != 0
        || stats.media_alias_count != 0) {
        printf("http-replay-media lane-requests=%zu lane-served=%zu "
               "range-slices=%zu aliases=%zu\n",
               stats.media_lane_request_count, stats.media_lane_served_count,
               stats.range_slice_count, stats.media_alias_count);
    }
}

static size_t visual_evidence_decimal_digits(size_t value)
{
    size_t digits = 1;
    while (value >= 10) {
        value /= 10;
        digits++;
    }
    return digits;
}

static void visual_evidence_print_hex(const char *value, size_t length)
{
    static const char hexadecimal[] = "0123456789abcdef";
    if (length == 0) {
        putchar('-');
        return;
    }
    const unsigned char *bytes = (const unsigned char *) value;
    for (size_t index = 0; index < length; index++) {
        putchar(hexadecimal[bytes[index] >> 4]);
        putchar(hexadecimal[bytes[index] & 15]);
    }
}

bool interactive_visual_evidence_record_frame(VisualEvidenceFrames *frames,
                                              const NavigationSession *navigation)
{
    if (frames == NULL) return true;
    if (frames->frame_count >= VISUAL_EVIDENCE_MAX_FRAMES) {
        frames->overflow = true;
        return false;
    }
    const NavigationEntry *entry = navigation_current(navigation);
    frames->scroll_y[frames->frame_count++] = entry == NULL ? 0 : entry->scroll_y;
    return true;
}

static bool visual_evidence_clock_valid(
    const ScriptDeterministicReplayDiagnostics *replay)
{
    if (replay == NULL
        || replay->host_elapsed_ms
               > SCRIPT_DETERMINISTIC_CLOCK_MAX_HOST_ELAPSED_MS
        || replay->wall_elapsed_ms
               > SCRIPT_DETERMINISTIC_CLOCK_MAX_DOMAIN_ELAPSED_MS
        || replay->monotonic_elapsed_ms
               > SCRIPT_DETERMINISTIC_CLOCK_MAX_DOMAIN_ELAPSED_MS) {
        return false;
    }
    const uint64_t sources[] = {
        replay->sources.date_now,
        replay->sources.date_function,
        replay->sources.date_constructor,
        replay->sources.performance_now,
        replay->sources.performance_mark,
        replay->sources.performance_measure,
        replay->sources.animation_timeline,
        replay->sources.idle_deadline_time_remaining,
        replay->sources.animation_frame,
        replay->sources.event_timestamp,
        replay->sources.intersection_observer,
        replay->sources.idle_callback_start
    };
    uint64_t total = 0;
    for (size_t index = 0; index < sizeof(sources) / sizeof(sources[0]);
         index++) {
        if (sources[index]
                > SCRIPT_DETERMINISTIC_CLOCK_MAX_SOURCE_EVENTS
            || total
                 > SCRIPT_DETERMINISTIC_CLOCK_MAX_SOURCE_EVENTS
                       - sources[index]) {
            return false;
        }
        total += sources[index];
    }
    uint64_t wall = sources[0] + sources[1] + sources[2];
    uint64_t monotonic = sources[3] + sources[4] + sources[5]
                       + sources[6] + sources[7];
    uint64_t samples = sources[8] + sources[9] + sources[10] + sources[11];
    return replay->wall_observations == wall
        && replay->monotonic_observations == monotonic
        && replay->monotonic_samples == samples
        && replay->wall_elapsed_ms == replay->host_elapsed_ms + wall
        && replay->monotonic_elapsed_ms
               == replay->host_elapsed_ms + monotonic;
}

/* Emit one fixed-order ASCII record for machine qualification. Page-derived
   strings are hexadecimal UTF-8, so document newlines can remain useful in the
   human diagnostics without ever becoming forged evidence fields. The Python
   consumer requires exactly one complete v2 record and rejects all duplicates,
   reordered keys, unknown keys, or values outside these shared bounds. */
bool interactive_print_visual_evidence_record(
    const NavigationSession *navigation, const char *marker,
    bool marker_found, const char *body_preview, size_t body_preview_length,
    const ExternalScriptMetrics *script_metrics,
    const ScriptDeterministicReplayDiagnostics *replay,
    const VisualEvidenceFrames *frames)
{
    if (navigation == NULL || marker == NULL || body_preview == NULL
        || script_metrics == NULL || replay == NULL || frames == NULL
        || frames->overflow || frames->frame_count == 0
        || replay->seed != replay->clock_origin_ms
        || !visual_evidence_clock_valid(replay)) {
        return false;
    }
    FetchTraceReplayStats stats;
    if (!fetch_trace_replay_stats(&stats) || !stats.response_keyed
        || stats.record_count > 4096
        || stats.claimed_record_count > stats.record_count) {
        return false;
    }
    const NavigationEntry *entry = navigation_current(navigation);
    const char *final_url = entry == NULL ? "" : entry->url;
    const char *title = navigation->page.document.title;
    if (title == NULL) title = "";
    size_t title_length = strlen(title);
    size_t url_length = strlen(final_url);
    size_t marker_length = strlen(marker);
    if (title_length > VISUAL_EVIDENCE_TEXT_LIMIT
        || url_length >= NAVIGATION_URL_LIMIT
        || marker_length > VISUAL_EVIDENCE_TEXT_LIMIT
        || body_preview_length > 512) {
        return false;
    }

    size_t route_characters = 0;
    bool any_route = false;
    for (size_t start = 0; start < stats.record_count;) {
        if (!fetch_trace_replay_record_was_claimed(start)) {
            start++;
            continue;
        }
        size_t end = start;
        while (end + 1 < stats.record_count
               && fetch_trace_replay_record_was_claimed(end + 1)) end++;
        route_characters += (any_route ? 1 : 0)
                          + visual_evidence_decimal_digits(start);
        if (end != start) {
            route_characters += 1 + visual_evidence_decimal_digits(end);
        }
        any_route = true;
        start = end + 1;
    }
    if (!any_route) route_characters = 4; /* none */
    size_t scroll_characters = 0;
    for (size_t index = 0; index < frames->frame_count; index++) {
        if (frames->scroll_y[index] < 0) return false;
        scroll_characters += (index == 0 ? 0 : 1)
                           + visual_evidence_decimal_digits(
                                 (size_t) frames->scroll_y[index]);
    }
    size_t encoded_characters = (title_length == 0 ? 1 : title_length * 2)
                              + (url_length == 0 ? 1 : url_length * 2)
                              + (body_preview_length == 0
                                   ? 1 : body_preview_length * 2)
                              + (marker_length == 0 ? 1 : marker_length * 2);
    if (encoded_characters + route_characters + scroll_characters + 4096
        > VISUAL_EVIDENCE_LINE_LIMIT) {
        return false;
    }

    fputs("tilefinch-visual-evidence-v2 schema=2 title-hex=", stdout);
    visual_evidence_print_hex(title, title_length);
    fputs(" url-hex=", stdout);
    visual_evidence_print_hex(final_url, url_length);
    fputs(" body-preview-hex=", stdout);
    visual_evidence_print_hex(body_preview, body_preview_length);
    printf(" http-status=%ld marker-hex=", navigation->last_http_status);
    visual_evidence_print_hex(marker, marker_length);
    printf(" marker-found=%s marker-bytes=%zu stylesheets-loaded=%zu "
           "images-loaded=%zu scripts-loaded=%zu network-completions=%zu "
           "active-native=%zu pending-logical=%zu seed=%llu "
           "seed-source=%s rng=%s clock=%s clock-scope=%s "
           "host-elapsed-ms=%llu wall-elapsed-ms=%llu "
           "monotonic-elapsed-ms=%llu wall-observations=%llu "
           "monotonic-observations=%llu monotonic-samples=%llu "
           "clock-date-now=%llu clock-date-function=%llu "
           "clock-date-constructor=%llu clock-performance-now=%llu "
           "clock-performance-mark=%llu clock-performance-measure=%llu "
           "clock-animation-timeline=%llu "
           "clock-idle-deadline-time-remaining=%llu "
           "clock-animation-frame=%llu clock-event-timestamp=%llu "
           "clock-intersection-observer=%llu "
           "clock-idle-callback-start=%llu performance-entries=%s "
           "intl=%s frames=%zu scrolls=",
           marker_found ? "yes" : "no", marker_length,
           navigation->page.external_stylesheets.loaded,
           navigation->page.images.stats.loaded, script_metrics->loaded,
           navigation->page.script_result.async_network_logical_completed,
           navigation->page.script_result.async_network_active_native,
           navigation->page.script_result.async_network_pending_logical,
           (unsigned long long) replay->seed,
           SCRIPT_DETERMINISTIC_REPLAY_SEED_SOURCE,
           SCRIPT_DETERMINISTIC_ENTROPY_CONTRACT,
           replay->fixed_wall_clock
               ? SCRIPT_DETERMINISTIC_FIXED_WALL_CLOCK_CONTRACT
               : SCRIPT_DETERMINISTIC_CLOCK_CONTRACT,
           SCRIPT_DETERMINISTIC_CLOCK_EVIDENCE_SCOPE,
           (unsigned long long) replay->host_elapsed_ms,
           (unsigned long long) replay->wall_elapsed_ms,
           (unsigned long long) replay->monotonic_elapsed_ms,
           (unsigned long long) replay->wall_observations,
           (unsigned long long) replay->monotonic_observations,
           (unsigned long long) replay->monotonic_samples,
           (unsigned long long) replay->sources.date_now,
           (unsigned long long) replay->sources.date_function,
           (unsigned long long) replay->sources.date_constructor,
           (unsigned long long) replay->sources.performance_now,
           (unsigned long long) replay->sources.performance_mark,
           (unsigned long long) replay->sources.performance_measure,
           (unsigned long long) replay->sources.animation_timeline,
           (unsigned long long)
               replay->sources.idle_deadline_time_remaining,
           (unsigned long long) replay->sources.animation_frame,
           (unsigned long long) replay->sources.event_timestamp,
           (unsigned long long) replay->sources.intersection_observer,
           (unsigned long long) replay->sources.idle_callback_start,
           SCRIPT_DETERMINISTIC_PERFORMANCE_ENTRIES,
           SCRIPT_DETERMINISTIC_INTL_SURFACE, frames->frame_count);
    for (size_t index = 0; index < frames->frame_count; index++) {
        printf("%s%d", index == 0 ? "" : ",", frames->scroll_y[index]);
    }
    printf(" replay-mode=response-keyed route-selection=%s "
           "occurrence-claims=%zu reusable-claims=%zu occurrence-exhausted=%zu "
           "records=%zu claimed=%zu requests=%zu "
           "matched=%zu served=%zu rejected=%zu unmatched=%zu conflicts=%zu "
           "invalid=%zu shape-mismatches=%zu claimed-routes=",
           FETCH_TRACE_RESPONSE_KEY_ROUTE_SELECTION_VERSION,
           stats.occurrence_claim_count, stats.reusable_claim_count,
           stats.occurrence_exhausted_count,
           stats.record_count, stats.claimed_record_count, stats.request_count,
           stats.matched_request_count, stats.served_request_count,
           stats.rejected_request_count, stats.unmatched_request_count,
           stats.conflicting_request_count, stats.invalid_route_request_count,
           stats.request_shape_mismatch_count);
    any_route = false;
    for (size_t start = 0; start < stats.record_count;) {
        if (!fetch_trace_replay_record_was_claimed(start)) {
            start++;
            continue;
        }
        size_t end = start;
        while (end + 1 < stats.record_count
               && fetch_trace_replay_record_was_claimed(end + 1)) end++;
        printf("%s%zu", any_route ? "," : "", start);
        if (end != start) printf("-%zu", end);
        any_route = true;
        start = end + 1;
    }
    if (!any_route) fputs("none", stdout);
    putchar('\n');
    return !ferror(stdout);
}

lxb_dom_node_t *interactive_find_element_id(lxb_dom_node_t *node,
                                            const char *wanted)
{
    for (; node != NULL; node = node->next) {
        size_t length = 0;
        const char *id = document_attribute(node, "id", &length);
        if (id != NULL && strlen(wanted) == length
            && memcmp(id, wanted, length) == 0) return node;
        lxb_dom_node_t *found = interactive_find_element_id(node->first_child, wanted);
        if (found != NULL) return found;
    }
    return NULL;
}

void interactive_collect_node_text(lxb_dom_node_t *node, char *output,
                                   size_t capacity, size_t *used)
{
    for (; node != NULL && *used + 1 < capacity; node = node->next) {
        size_t length = 0;
        const char *text = document_text_data(node, &length);
        if (text != NULL) {
            size_t room = capacity - *used - 1;
            size_t copy = length < room ? length : room;
            memcpy(output + *used, text, copy);
            *used += copy;
        } else if (node->first_child != NULL) {
            interactive_collect_node_text(node->first_child, output, capacity, used);
        }
    }
    output[*used] = '\0';
}

/* Allocation-free continuity receipt, including when author JS has exhausted
   its heap. Traverse only this subtree and refuse oversized diagnostics rather
   than silently reporting a hash of a truncated prefix. */
bool interactive_diagnostic_text_checksum(lxb_dom_node_t *root, size_t *bytes,
                                          uint32_t *hash)
{
    *bytes = 0;
    *hash = UINT32_C(2166136261);
    size_t visited = 0;
    for (lxb_dom_node_t *node = root; node != NULL;) {
        if (++visited > 262144u) return false;
        size_t length = 0;
        const unsigned char *text = (const unsigned char *)
            document_text_data(node, &length);
        if (text != NULL) {
            if (length > 1048576u - *bytes) return false;
            for (size_t i = 0; i < length; i++)
                *hash = (*hash ^ text[i]) * UINT32_C(16777619);
            *bytes += length;
        }
        if (node->first_child != NULL) {
            node = node->first_child;
            continue;
        }
        while (node != root && node->next == NULL) node = node->parent;
        if (node == root) break;
        node = node->next;
    }
    return true;
}

lxb_dom_node_t *interactive_find_external_script(lxb_dom_node_t *node)
{
    for (; node != NULL; node = node->next) {
        size_t name_length = 0, source_length = 0;
        const char *name = document_element_name(node, &name_length);
        const char *source = name != NULL && name_length == 6
                             && memcmp(name, "script", 6) == 0
            ? document_attribute(node, "src", &source_length) : NULL;
        if (source != NULL && source_length != 0) return node;
        lxb_dom_node_t *found = interactive_find_external_script(node->first_child);
        if (found != NULL) return found;
    }
    return NULL;
}

void interactive_trace_interaction_state(NavigationSession *navigation,
                                         const char *phase)
{
    if (getenv("TILEFINCH_TRACE_INTERACTION") == NULL
        || navigation == NULL || navigation->page.runtime == NULL) return;
    static const char probe[] =
        "(()=>{const p=document.querySelector('[data-mobile-composer-prompt]'),"
        "b=document.querySelector('[data-composer-submit]'),"
        "f=document.querySelector('[data-mobile-composer]'),"
        "v=document.querySelector('.wm-app-threadViewport'),"
        "d=globalThis.__webMobileDeclarativePartialUpdates?.getPerformanceSnapshot?.(),"
        "ab=document.querySelectorAll('[data-assistant-stream-block]');"
        "if(f&&!globalThis.__tilefinchInteractionSubmitInstalled){"
        "globalThis.__tilefinchInteractionSubmitInstalled=true;"
        "globalThis.__tilefinchInteractionSubmitEvents=0;"
        "globalThis.__tilefinchConversationControlEvents=[];"
        "f.addEventListener('submit',()=>globalThis.__tilefinchInteractionSubmitEvents++);"
        "document.addEventListener('web-mobile-conversation-control',event=>{const kind=event?.detail?.kind;if(kind&&globalThis.__tilefinchConversationControlEvents.length<32)globalThis.__tilefinchConversationControlEvents.push(String(kind));});}"
        "globalThis.pocSummary='promptLength='+(p?String(p.value.length):'missing')+"
        "',submitDisabled='+(b?String(b.disabled):'missing')+"
        "',submitType='+(b?String(b.type):'missing')+"
        "',submitEvents='+String(globalThis.__tilefinchInteractionSubmitEvents||0)+"
        "',clickDefault='+String(globalThis.__tilefinchLastClickDefault||'none')+"
        "',dpuApply='+String(d?.applyCalls ?? -1)+"
        "',dpuTemplates='+String(d?.templatesApplied ?? -1)+"
        "',dpuStale='+String(d?.presentationStaleTargetCount ?? -1)+"
        "',dpuQueued='+String(d?.presentationUnitQueuedCount ?? -1)+"
        "',dpuAdmitted='+String(d?.presentationUnitAdmittedCount ?? -1)+"
        "',answerBlocks='+String(ab.length)+"
        "',viewportScroll='+(v?String(v.scrollTop)+'/'+String(v.scrollHeight)+'/'+String(v.clientHeight):'missing')+"
        "',windowScroll='+String(globalThis.scrollY||0)+"
        "',controls='+String(globalThis.__tilefinchConversationControlEvents||[]);})()";
    if (script_runtime_evaluate_diagnostic(
            navigation->page.runtime, probe, "<interaction-state>",
            &navigation->page.script_result)) {
        fprintf(stderr, "interaction-state phase=%s %s\n", phase,
                navigation->page.script_result.summary);
    }
}

void interactive_dump_probe_dom(lxb_dom_node_t *node, unsigned depth,
                                size_t *remaining)
{
    for (; node != NULL && *remaining != 0; node = node->next) {
        size_t name_length = 0, id_length = 0, class_length = 0;
        const char *name = document_element_name(node, &name_length);
        if (name != NULL) {
            const char *id = document_attribute(node, "id", &id_length);
            const char *class_name = document_attribute(node, "class",
                                                        &class_length);
            size_t style_length = 0;
            const char *style = document_attribute(node, "style",
                                                   &style_length);
            if (style_length > 160) style_length = 160;
            printf("probe-dom depth=%u tag=%.*s id=\"%.*s\" class=\"%.*s\" "
                   "style=\"%.*s\"",
                   depth, (int) name_length, name,
                   (int) id_length, id == NULL ? "" : id,
                   (int) class_length,
                   class_name == NULL ? "" : class_name,
                   (int) style_length, style == NULL ? "" : style);
            /* Geometry-bearing attributes (SVG sizing, form controls). */
            static const char *const extra[] = {
                "width", "height", "viewBox", "type", "d", "role",
                "data-tilefinch-reader-kind", "data-tilefinch-reader-root"
            };
            for (size_t e = 0; e < sizeof(extra) / sizeof(extra[0]); e++) {
                size_t value_length = 0;
                const char *value = document_attribute(node, extra[e],
                                                       &value_length);
                if (value == NULL) continue;
                if (value_length > 400) value_length = 400;
                printf(" %s=\"%.*s\"", extra[e], (int) value_length, value);
            }
            printf("\n");
            (*remaining)--;
        } else {
            size_t text_length = 0;
            const char *text_value = document_text_data(node, &text_length);
            size_t parent_name_length = 0;
            const char *parent_name = node->parent == NULL ? NULL
                : document_element_name(node->parent, &parent_name_length);
            bool sensitive_source = parent_name != NULL
                && ((parent_name_length == 6
                     && memcmp(parent_name, "script", 6) == 0)
                    || (parent_name_length == 5
                        && memcmp(parent_name, "style", 5) == 0));
            if (!sensitive_source && text_value != NULL && text_length != 0) {
                size_t shown = text_length < 160 ? text_length : 160;
                printf("probe-dom depth=%u text=\"%.*s\"\n", depth,
                       (int) shown, text_value);
                (*remaining)--;
            }
        }
        interactive_dump_probe_dom(node->first_child, depth + 1, remaining);
    }
}

static bool text_metrics_write_json_string(FILE *file, const char *text,
                                           size_t length)
{
    if (file == NULL || (text == NULL && length != 0) || fputc('"', file) == EOF) {
        return false;
    }
    for (size_t i = 0; i < length; i++) {
        unsigned char byte = (unsigned char) text[i];
        if (byte == '"' || byte == '\\') {
            if (fputc('\\', file) == EOF || fputc(byte, file) == EOF) {
                return false;
            }
        } else if (byte == '\b' || byte == '\f' || byte == '\n'
                   || byte == '\r' || byte == '\t') {
            const char escaped = byte == '\b' ? 'b'
                : (byte == '\f' ? 'f' : (byte == '\n' ? 'n'
                   : (byte == '\r' ? 'r' : 't')));
            if (fputc('\\', file) == EOF || fputc(escaped, file) == EOF) {
                return false;
            }
        } else if (byte < 0x20) {
            if (fprintf(file, "\\u%04x", (unsigned) byte) < 0) return false;
        } else if (fputc(byte, file) == EOF) {
            return false;
        }
    }
    return fputc('"', file) != EOF;
}

static const char *text_metrics_backend_name(const FontFace *face)
{
    if (face == NULL) return "bitmap-fallback";
    if (face->backend == FONT_FACE_BACKEND_FREETYPE_WEB) return "freetype-web";
    if (face->backend == FONT_FACE_BACKEND_STB_TRUSTED) return "stb-trusted";
    return "none";
}

static int text_metrics_advance_fixed(const LayoutDocument *layout,
                                      const DrawCommand *command,
                                      const FontFace *face,
                                      bool synthetic_bold)
{
    if (layout == NULL || command == NULL || face == NULL) return -1;
    FontFamily metric_family = font_context_metric_family(
        layout->web_fonts, draw_command_font_family(command), face);
    int advance = font_text_width_for_family_at_size_fixed(
        face, metric_family, command->text, command->text_length,
        draw_command_text_font_size_fixed(command), synthetic_bold,
        draw_uses_bold_face(command));
    if (advance < 0) return advance;
    size_t characters = 0;
    for (size_t at = 0; at < command->text_length;) {
        unsigned codepoint = 0;
        size_t used = font_utf8_next(
            command->text + at, command->text_length - at, &codepoint);
        if (used == 0) break;
        characters++;
        at += used;
    }
    int64_t spaced = advance;
    if (characters > 1) {
        spaced += (int64_t) draw_command_text_letter_spacing_fixed(command)
                  * (int64_t) (characters - 1);
    }
    return spaced > INT_MAX ? INT_MAX
           : (spaced < INT_MIN ? INT_MIN : (int) spaced);
}

static bool text_metrics_command_eligible(const LayoutDocument *layout,
                                          const DrawCommand *command)
{
    if (layout == NULL || command == NULL || command->type != DRAW_TEXT
        || command->text == NULL || command->text_length == 0
        || command->width <= 0 || command->height <= 0) return false;
    int64_t right = (int64_t) command->x + command->width;
    return right > 0 && command->x < layout->viewport.css_width;
}

bool interactive_dump_text_metrics(const char *path, const LayoutDocument *layout)
{
    if (path == NULL) return true;
    if (layout == NULL) return false;
    FILE *file = fopen(path, "w");
    if (file == NULL) return false;
    size_t eligible = 0, written = 0, skipped_long = 0;
    for (size_t i = 0; i < layout->count; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (!text_metrics_command_eligible(layout, command)) continue;
        eligible++;
        if (command->text_length > TEXT_METRICS_TEXT_LIMIT) skipped_long++;
    }
    bool truncated = eligible > TEXT_METRICS_RUN_LIMIT || skipped_long != 0;
    bool ok = fprintf(
        file,
        "{\n  \"schema\": \"tilefinch-text-metrics-v1\",\n"
        "  \"source\": \"tilefinch\",\n"
        "  \"viewport\": {\"width\": %d, \"height\": %d},\n"
        "  \"document_height\": %d,\n"
        "  \"eligible_runs\": %zu,\n"
        "  \"truncated\": %s,\n"
        "  \"runs\": [\n",
        layout->viewport.css_width, layout->viewport.css_height,
        layout->height, eligible, truncated ? "true" : "false") >= 0;
    for (size_t i = 0; ok && i < layout->count
         && written < TEXT_METRICS_RUN_LIMIT; i++) {
        const DrawCommand *command = &layout->commands[i];
        if (!text_metrics_command_eligible(layout, command)
            || command->text_length > TEXT_METRICS_TEXT_LIMIT) continue;
        DrawTextFace resolved = draw_command_text_face(layout, command);
        const FontFace *face = resolved.face;
        unsigned weight = resolved.weight;
        bool synthetic_bold = resolved.synthetic_bold;
        int advance_fixed = text_metrics_advance_fixed(
            layout, command, face, synthetic_bold);
        int line_baseline = font_line_baseline_at_size(
            face, draw_command_text_font_size_fixed(command),
            command->height);
        int64_t baseline = line_baseline < 0 ? -1
            : (int64_t) command->y + line_baseline;
        if (written != 0 && fputs(",\n", file) == EOF) ok = false;
        if (!ok || fprintf(
                file,
                "    {\"index\": %zu, \"text\": ", i) < 0
            || !text_metrics_write_json_string(
                file, command->text, command->text_length)
            || fprintf(
                file,
                ", \"x_26_6\": %d, \"y\": %d, "
                "\"advance_26_6\": %d, \"coverage_width\": %d, "
                "\"line_height\": %d, \"baseline\": %lld, "
                "\"font_size\": %d, \"font_size_26_6\": %d, "
                "\"font_family\": %u, "
                "\"font_weight\": %u, \"font_italic\": %s, "
                "\"letter_spacing\": %.6g, \"face_backend\": \"%s\"}",
                draw_command_text_x_fixed(command), command->y,
                advance_fixed, command->width, command->height,
                (long long) baseline, command->font_size,
                draw_command_text_font_size_fixed(command),
                (unsigned) draw_command_font_family(command), weight,
                draw_command_font_italic(command) ? "true" : "false",
                draw_command_text_letter_spacing_fixed(command) / 64.0,
                text_metrics_backend_name(face)) < 0) {
            ok = false;
            break;
        }
        written++;
    }
    if (ok) {
        ok = fprintf(file, "\n  ],\n  \"run_count\": %zu\n}\n", written) >= 0;
    }
    if (fclose(file) != 0) ok = false;
    if (!ok) remove(path);
    return ok;
}

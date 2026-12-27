#include "tilefinch/budget.h"
#include "tilefinch/fetch.h"
#include "tilefinch/platform.h"
#include "tilefinch/session.h"
#include "tilefinch/sha256.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#ifndef TILEFINCH_TEST_SOURCE_DIR
#define TILEFINCH_TEST_SOURCE_DIR "."
#endif

typedef struct {
    unsigned char bytes[512];
    size_t length;
    size_t headers;
    size_t stalls;
    /* The transport timing the headers callback saw. */
    FetchTransportTiming header_timing;
} Consumer;

static bool headers(void *opaque, const FetchResult *metadata)
{
    Consumer *consumer = opaque;
    consumer->headers++;
    consumer->header_timing = metadata->transport_timing;
    return metadata->status_code == 200
        && strstr(metadata->content_type, "text/html") != NULL;
}

static bool body(void *opaque, const unsigned char *data, size_t length)
{
    Consumer *consumer = opaque;
    if (length > sizeof(consumer->bytes) - consumer->length) return false;
    memcpy(consumer->bytes + consumer->length, data, length);
    consumer->length += length;
    return true;
}

static bool stall(void *opaque)
{
    Consumer *consumer = opaque;
    consumer->stalls++;
    return true;
}

static bool replay_begin(void)
{
    char error[256] = {0};
    return fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-stream", error,
        sizeof(error));
}

static FetchRequest request(void)
{
    return (FetchRequest) {
        .method = "GET",
        .send_low_client_hints = true,
        .sec_fetch_user = true,
        .upgrade_insecure_requests = true
    };
}

static bool test_ca_bundle_configuration(void)
{
    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);
    uint32_t bundle_version = 0;
    size_t bundle_length = 1;
    uint8_t bundle_digest[TILEFINCH_CA_BUNDLE_SHA256_BYTES];
    memset(bundle_digest, 0xa5, sizeof(bundle_digest));
    bool ok = fetch_transport_version() != NULL
        && fetch_transport_version()[0] != '\0'
        && fetch_transport_tls_version() != NULL
        && fetch_transport_tls_version()[0] != '\0'
        && fetch_transport_http2_version() != NULL
        && fetch_transport_http2_version()[0] != '\0'
        && !fetch_ca_bundle_identity(
               &bundle_version, &bundle_length, bundle_digest)
        && bundle_version == TILEFINCH_CA_BUNDLE_VERSION
        && bundle_length == 0 && bundle_digest[0] == 0
        && strcmp(fetch_http_version_name(0), "") == 0
        && fetch_set_ca_bundle_path("/tmp/tilefinch-roots.pem")
        && fetch_ca_bundle_path() != NULL
        && strcmp(
               fetch_ca_bundle_path(), "/tmp/tilefinch-roots.pem") == 0
        && !fetch_set_ca_bundle_path("/tmp/roots.pem\ninjected")
        && strcmp(
               fetch_ca_bundle_path(), "/tmp/tilefinch-roots.pem") == 0;
    FetchScheduler *scheduler =
        fetch_scheduler_create(&budget, 1, 4096);
    ok = ok && scheduler != NULL
        && !fetch_set_ca_bundle_path("/tmp/replaced.pem")
        && strcmp(
               fetch_ca_bundle_path(), "/tmp/tilefinch-roots.pem") == 0;
    fetch_scheduler_destroy(scheduler);
    ok = ok && fetch_set_ca_bundle_path(NULL)
        && fetch_ca_bundle_path() == NULL
        && budget.current == 0;
    return ok;
}

static bool write_text_file(const char *path, const char *text)
{
    FILE *file = fopen(path, "wb");
    if (file == NULL) return false;
    bool ok = fwrite(text, 1, strlen(text), file) == strlen(text);
    return fclose(file) == 0 && ok;
}

static bool published_digest_is(const uint8_t expected[32])
{
    uint8_t digest[TILEFINCH_CA_BUNDLE_SHA256_BYTES];
    return fetch_ca_bundle_identity(NULL, NULL, digest)
        && memcmp(digest, expected, sizeof(digest)) == 0;
}

/* A custom root bundle is validated by reading the file, and the transport
   reads it again later. The trusted bytes must be the validated bytes: a
   file that changed or became unreadable in between is never trusted, and
   the transport falls back to the bundled roots configured before it. */
static bool test_pinned_ca_bundle(void)
{
    char directory[] = "/tmp/tilefinch-pinned-roots-XXXXXX";
    if (mkdtemp(directory) == NULL) return false;
    char bundled[96], custom[96], missing[96];
    snprintf(bundled, sizeof(bundled), "%s/roots.pem", directory);
    snprintf(custom, sizeof(custom), "%s/custom-roots.pem", directory);
    snprintf(missing, sizeof(missing), "%s/missing.pem", directory);
    static const char bundled_text[] = "bundled roots\n";
    static const char validated_text[] = "validated custom roots\n";
    uint8_t bundled_digest[32], validated_digest[32];
    bool ok = write_text_file(bundled, bundled_text)
        && write_text_file(custom, validated_text)
        && tilefinch_sha256_digest((const uint8_t *) bundled_text,
                                   strlen(bundled_text), bundled_digest)
        && tilefinch_sha256_digest((const uint8_t *) validated_text,
                                   strlen(validated_text), validated_digest);

    /* Unchanged file: trusted as validated. The pin names the bytes
       before the transport has loaded anything. */
    uint8_t pin[32] = {0};
    ok = ok && fetch_set_ca_bundle_path(bundled)
        && !fetch_ca_bundle_pinned_digest(pin)
        && fetch_set_pinned_ca_bundle_path(custom, validated_digest)
        && fetch_ca_bundle_pinned()
        && !fetch_ca_bundle_identity(NULL, NULL, NULL)
        && fetch_ca_bundle_pinned_digest(pin)
        && memcmp(pin, validated_digest, sizeof(pin)) == 0
        && fetch_prepare_ca_bundle()
        && published_digest_is(validated_digest)
        && fetch_ca_bundle_pinned()
        && strcmp(fetch_ca_bundle_path(), custom) == 0;

    /* Replaced after validation: the bundled roots are trusted instead. */
    ok = ok && fetch_set_ca_bundle_path(bundled)
        && fetch_set_pinned_ca_bundle_path(custom, validated_digest)
        && write_text_file(custom, "replaced after validation\n")
        && fetch_prepare_ca_bundle()
        && published_digest_is(bundled_digest)
        && !fetch_ca_bundle_pinned()
        && !fetch_ca_bundle_pinned_digest(pin)
        && strcmp(fetch_ca_bundle_path(), bundled) == 0;

    /* Unreadable after validation: likewise. */
    ok = ok && fetch_set_pinned_ca_bundle_path(missing, validated_digest)
        && fetch_prepare_ca_bundle()
        && published_digest_is(bundled_digest)
        && !fetch_ca_bundle_pinned();

    /* No usable fallback: nothing is trusted (HTTPS fails closed). */
    ok = ok && fetch_set_ca_bundle_path(missing)
        && !fetch_set_pinned_ca_bundle_path(missing, validated_digest)
        && fetch_set_ca_bundle_path(NULL)
        && !fetch_set_pinned_ca_bundle_path(custom, validated_digest);
    char gone[96];
    snprintf(gone, sizeof(gone), "%s/gone.pem", directory);
    ok = ok && write_text_file(gone, bundled_text)
        && fetch_set_ca_bundle_path(gone)
        && fetch_set_pinned_ca_bundle_path(missing, validated_digest)
        && remove(gone) == 0
        && !fetch_prepare_ca_bundle()
        && !fetch_ca_bundle_identity(NULL, NULL, NULL);

    /* A plain path clears the pin; a transport user blocks a new pin. */
    ok = ok && fetch_set_ca_bundle_path(bundled)
        && fetch_set_pinned_ca_bundle_path(custom, validated_digest)
        && fetch_set_ca_bundle_path(bundled)
        && !fetch_ca_bundle_pinned();
    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);
    FetchScheduler *scheduler = fetch_scheduler_create(&budget, 1, 4096);
    ok = ok && scheduler != NULL
        && !fetch_set_pinned_ca_bundle_path(custom, validated_digest)
        && !fetch_ca_bundle_pinned();
    fetch_scheduler_destroy(scheduler);

    ok = fetch_set_ca_bundle_path(NULL) && ok;
    (void) remove(bundled);
    (void) remove(custom);
    (void) rmdir(directory);
    return ok;
}

/*
 * Handshake counters (docs/engineering/PSP_TRANSPORT.md).
 *
 * The replay transport never opens a socket, so it must report every
 * handshake field as absent rather than as a measured zero: a scheduler that
 * served only replayed responses has classified no transfers at all, and the
 * rendered line must say "absent" instead of "0" for the µs totals.
 */
static bool test_replay_reports_absent_handshake_fields(void)
{
    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);
    fetch_tls_handshake_counters_reset();
    if (!replay_begin()) return false;
    FetchScheduler *scheduler = fetch_scheduler_create(&budget, 1, 4096);
    FetchRequest fetch_request = request();
    uint64_t id = scheduler == NULL ? 0 : fetch_scheduler_enqueue(
        scheduler, "https://stream.test/document", &fetch_request,
        4096, 1000);
    FetchResult result = {.budget = &budget};
    bool success = false;
    bool taken = false;
    for (size_t i = 0; id != 0 && i < 32; i++) {
        (void) fetch_scheduler_pump(scheduler, 1, 0);
        if (fetch_scheduler_take(scheduler, id, &success, &result)) {
            taken = true;
            break;
        }
    }
    FetchTlsHandshakeCounters view = {.transfers = 99};
    FetchTlsHandshakeCounters totals = {.transfers = 99};
    char rendered[128] = {0};
    bool ok = taken && success
        && !result.tls_handshake_measured
        && result.tls_handshake_us == 0
        && !result.tls_connection_reuse_known
        && !result.tls_connection_reused
        && result.tls_version[0] == '\0'
        && fetch_scheduler_tls_handshake_counters(scheduler, &view)
        && view.transfers == 0 && view.full_handshakes == 0
        && view.reused_connections == 0 && view.measured == 0
        && view.total_handshake_us == 0 && view.maximum_handshake_us == 0;
    fetch_tls_handshake_counters(&totals);
    ok = ok && totals.transfers == 0 && totals.measured == 0
        && fetch_tls_handshake_counters_format(
               &totals, rendered, sizeof(rendered))
        && strcmp(rendered,
                  "transfers=0 full=0 reused=0 measured=0 "
                  "total-us=absent max-us=absent") == 0
        && !fetch_scheduler_tls_handshake_counters(NULL, &view)
        && view.transfers == 0;
    if (!ok) {
        fprintf(stderr,
                "replay handshake fields taken=%d success=%d measured=%d "
                "reuse-known=%d rendered=\"%s\"\n",
                (int) taken, (int) success,
                (int) result.tls_handshake_measured,
                (int) result.tls_connection_reuse_known, rendered);
    }
    fetch_result_destroy(&result);
    fetch_scheduler_destroy(scheduler);
    fetch_trace_end();
    return ok && budget.current == 0;
}

/* The rendered line is the transport log's contract, so pin both shapes. */
static bool test_handshake_counter_rendering(void)
{
    FetchTlsHandshakeCounters counters = {
        .transfers = 5,
        .full_handshakes = 2,
        .reused_connections = 3,
        .measured = 2,
        .total_handshake_us = 1900000,
        .maximum_handshake_us = 1100000
    };
    char rendered[128] = {0};
    char narrow[8] = {0};
    bool ok = fetch_tls_handshake_counters_format(
                  &counters, rendered, sizeof(rendered))
        && strcmp(rendered,
                  "transfers=5 full=2 reused=3 measured=2 "
                  "total-us=1900000 max-us=1100000") == 0;
    /* Classified but unmeasured transfers must not render as "0 µs". */
    counters.measured = 0;
    counters.total_handshake_us = 0;
    counters.maximum_handshake_us = 0;
    ok = ok && fetch_tls_handshake_counters_format(
                   &counters, rendered, sizeof(rendered))
        && strcmp(rendered,
                  "transfers=5 full=2 reused=3 measured=0 "
                  "total-us=absent max-us=absent") == 0
        && !fetch_tls_handshake_counters_format(
               &counters, narrow, sizeof(narrow))
        && narrow[0] == '\0'
        && !fetch_tls_handshake_counters_format(NULL, rendered,
                                                sizeof(rendered))
        && !fetch_tls_handshake_counters_format(&counters, NULL, 16);
    if (!ok) fprintf(stderr, "handshake rendering \"%s\"\n", rendered);
    return ok;
}

static bool test_retained_failure_replay_delay(void)
{
    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);
    char error[256] = {0};
    bool ready = fetch_trace_replay_begin_response_keyed(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-response-key-failure",
        error, sizeof(error));
    FetchScheduler *scheduler = ready
        ? fetch_scheduler_create(&budget, 1, 4096) : NULL;
    FetchRequest fetch_request = {.method = "GET"};
    uint64_t id = scheduler == NULL ? 0 : fetch_scheduler_enqueue(
        scheduler, "https://visual-failure.test/resource",
        &fetch_request, 4096, 1000);
    FetchResult result = {.budget = &budget};
    bool success = true;
    bool premature = false;
    size_t first = id == 0 ? SIZE_MAX
        : fetch_scheduler_pump(scheduler, 1, 0);
    premature = id != 0
        && fetch_scheduler_take(scheduler, id, &success, &result);
    size_t second = id == 0 ? SIZE_MAX
        : fetch_scheduler_pump(scheduler, 1, 0);
    premature = premature || (id != 0
        && fetch_scheduler_take(scheduler, id, &success, &result));
    size_t third = id == 0 ? 0
        : fetch_scheduler_pump(scheduler, 1, 0);
    bool taken = id != 0
        && fetch_scheduler_take(scheduler, id, &success, &result);
    FetchTraceReplayStats stats = {0};
    bool ok = ready && scheduler != NULL && id != 0 && !premature
        && first == 0 && second == 0 && third == 1
        && taken && !success
        && result.status_code == 503
        && strcmp(result.error, "fixture retained failure") == 0
        && strcmp(result.server, "fixture") == 0
        && result.trace_delay_pumps == 3
        && result.data == NULL && result.set_cookie_count == 0
        && fetch_trace_replay_stats(&stats)
        && stats.response_keyed && stats.record_count == 3
        && stats.request_count == 1 && stats.matched_request_count == 1
        && stats.served_request_count == 0
        && stats.rejected_request_count == 1
        && stats.unmatched_request_count == 0
        && stats.conflicting_request_count == 0
        && stats.invalid_route_request_count == 0
        && stats.claimed_record_count == 1
        && stats.occurrence_claim_count == 0
        && stats.reusable_claim_count == 1
        && stats.occurrence_exhausted_count == 0
        && fetch_trace_replay_record_was_claimed(0);
    fetch_result_destroy(&result);

    uint64_t external_id = ok ? fetch_scheduler_enqueue(
        scheduler, "https://visual-failure.test/external-cancel",
        &fetch_request, 4096, 1000) : 0;
    result = (FetchResult) {.budget = &budget};
    success = true;
    size_t external_first = external_id == 0 ? SIZE_MAX
        : fetch_scheduler_pump(scheduler, 1, 0);
    bool external_premature = external_id != 0
        && fetch_scheduler_take(
               scheduler, external_id, &success, &result);
    size_t external_second = external_id == 0 ? 0
        : fetch_scheduler_pump(scheduler, 1, 0);
    bool external_taken = external_id != 0
        && fetch_scheduler_take(scheduler, external_id, &success, &result);
    ok = ok && external_id != 0 && external_first == 0
        && !external_premature && external_second == 1
        && external_taken && !success
        && result.trace_external_cancel && !result.timed_out
        && result.trace_delay_pumps == 2 && result.status_code == 0
        && strcmp(result.error,
                  "fixture retained external cancellation") == 0
        && result.data == NULL && result.set_cookie_count == 0
        && fetch_trace_replay_stats(&stats)
        && stats.request_count == 2 && stats.matched_request_count == 2
        && stats.served_request_count == 0
        && stats.rejected_request_count == 2
        && stats.invalid_route_request_count == 0
        && stats.claimed_record_count == 2
        && stats.reusable_claim_count == 2
        && fetch_trace_replay_record_was_claimed(1);
    fetch_result_destroy(&result);

    uint64_t invalid_id = ok ? fetch_scheduler_enqueue(
        scheduler, "https://visual-failure.test/impossible-success",
        &fetch_request, 4096, 1000) : 0;
    result = (FetchResult) {.budget = &budget};
    success = true;
    size_t invalid_pump = invalid_id == 0 ? 0
        : fetch_scheduler_pump(scheduler, 1, 0);
    bool invalid_taken = invalid_id != 0
        && fetch_scheduler_take(scheduler, invalid_id, &success, &result);
    ok = ok && invalid_id != 0 && invalid_pump == 1
        && invalid_taken && !success
        && strstr(result.error, "response is corrupt") != NULL
        && result.data == NULL && result.set_cookie_count == 0
        && fetch_trace_replay_stats(&stats)
        && stats.request_count == 3 && stats.matched_request_count == 2
        && stats.rejected_request_count == 2
        && stats.invalid_route_request_count == 1
        && stats.claimed_record_count == 2
        && !fetch_trace_replay_record_was_claimed(2);
    fetch_result_destroy(&result);
    fetch_scheduler_destroy(scheduler);
    fetch_trace_end();

    memset(error, 0, sizeof(error));
    bool strict_ready = fetch_trace_replay_begin(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-response-key-failure",
        error, sizeof(error));
    scheduler = strict_ready
        ? fetch_scheduler_create(&budget, 1, 4096) : NULL;
    uint64_t strict_id = scheduler == NULL ? 0 : fetch_scheduler_enqueue(
        scheduler, "https://visual-failure.test/external-cancel",
        &fetch_request, 4096, 1000);
    bool strict_completed = false;
    result = (FetchResult) {.budget = &budget};
    success = true;
    for (size_t pump = 0; pump < 3 && strict_id != 0; pump++) {
        ok = ok && fetch_scheduler_pump(scheduler, 1, 0) == 0;
        strict_completed = strict_completed || fetch_scheduler_take(
            scheduler, strict_id, &success, &result);
    }
    bool strict_cancelled = strict_id != 0 && !strict_completed
        && fetch_scheduler_cancel(
               scheduler, strict_id, "strict caller cancellation");
    bool strict_taken = strict_id != 0 && fetch_scheduler_take(
        scheduler, strict_id, &success, &result);
    ok = ok && strict_ready && scheduler != NULL && strict_id != 0
        && !strict_completed && strict_cancelled && strict_taken && !success
        && result.trace_external_cancel && result.trace_delay_pumps == 2
        && strcmp(result.error, "strict caller cancellation") == 0
        && result.data == NULL && result.set_cookie_count == 0;
    fetch_result_destroy(&result);
    fetch_scheduler_destroy(scheduler);
    fetch_trace_end();

    memset(error, 0, sizeof(error));
    bool overflow_ready = fetch_trace_replay_begin_response_keyed(
        TILEFINCH_TEST_SOURCE_DIR "/fixtures/http-response-key-occurrence",
        error, sizeof(error));
    scheduler = overflow_ready
        ? fetch_scheduler_create(&budget, 1, 4096) : NULL;
    uint64_t overflow_id = scheduler == NULL ? 0 : fetch_scheduler_enqueue(
        scheduler, "https://visual-occurrence.test/delay-overflow",
        &fetch_request, 4096, 1000);
    result = (FetchResult) {.budget = &budget};
    success = true;
    size_t overflow_pump = overflow_id == 0 ? 0
        : fetch_scheduler_pump(scheduler, 1, 0);
    bool overflow_taken = overflow_id != 0 && fetch_scheduler_take(
        scheduler, overflow_id, &success, &result);
    ok = ok && overflow_ready && scheduler != NULL && overflow_id != 0
        && overflow_pump == 1 && overflow_taken && !success
        && result.trace_delay_pumps == 1000001
        && strstr(result.error, "metadata is corrupt") != NULL
        && result.data == NULL && result.set_cookie_count == 0
        && fetch_trace_replay_stats(&stats)
        && stats.request_count == 1 && stats.matched_request_count == 0
        && stats.invalid_route_request_count == 1
        && stats.claimed_record_count == 0
        && !fetch_trace_replay_record_was_claimed(10);
    fetch_result_destroy(&result);
    fetch_scheduler_destroy(scheduler);
    fetch_trace_end();
    return ok && budget.current == 0;
}

static bool test_accepted_critical_client_hints(void)
{
    char accepted[128] = "stale";
    if (!fetch_accepted_critical_client_hints(
            "Sec-CH-UA-Arch, Sec-CH-UA-Model",
            "Sec-CH-UA-Arch", accepted, sizeof(accepted))
        || strcmp(accepted, "Sec-CH-UA-Arch") != 0) return false;

    /* Critical-CH is not an opt-in by itself. The bounded device facts cover
       every high-entropy UA-CH value Tilefinch exposes to JavaScript. */
    if (!fetch_accepted_critical_client_hints(
            "Sec-CH-UA-Model", "Sec-CH-UA-Arch",
            accepted, sizeof(accepted))
        || accepted[0] != '\0'
        || !fetch_accepted_critical_client_hints(
            "Sec-CH-UA-WoW64", "Sec-CH-UA-WoW64",
            accepted, sizeof(accepted))
        || strcmp(accepted, "Sec-CH-UA-WoW64") != 0
        || !fetch_accepted_critical_client_hints(
            "Sec-CH-UA-Form-Factors", "Sec-CH-UA-Form-Factors",
            accepted, sizeof(accepted))
        || strcmp(accepted, "Sec-CH-UA-Form-Factors") != 0
        || !fetch_accepted_critical_client_hints(
            "UA, UA-Arch", "UA, UA-Arch",
            accepted, sizeof(accepted))
        || accepted[0] != '\0') return false;

    /* Preserve Critical-CH order while canonicalizing whitespace and removing
       case-insensitive duplicates. Unsupported entries do not poison valid
       supported entries in the same well-formed lists. */
    if (!fetch_accepted_critical_client_hints(
            " sec-ch-ua-model , Sec-CH-UA-Arch, Sec-CH-UA-Arch ",
            " Sec-CH-UA-Arch, sec-ch-ua-arch, Sec-CH-UA-WoW64, "
            "Sec-CH-UA-Model ",
            accepted, sizeof(accepted))
        || strcmp(accepted,
                  "Sec-CH-UA-Arch, Sec-CH-UA-Model") != 0) {
        return false;
    }
    if (!fetch_client_hint_tokens_cover(
            "Sec-CH-UA-Model, Sec-CH-UA-Arch",
            "sec-ch-ua-arch")
        || !fetch_client_hint_tokens_cover(
            "Sec-CH-UA-Arch, Sec-CH-UA-Model",
            "Sec-CH-UA-Model, Sec-CH-UA-Arch")
        || fetch_client_hint_tokens_cover(
            "Sec-CH-UA-Arch", "Sec-CH-UA-Model")
        || fetch_client_hint_tokens_cover(
            "Sec-CH-UA-Arch,", "Sec-CH-UA-Arch")) return false;

    static const struct {
        const char *accept_ch;
        const char *critical_ch;
    } malformed[] = {
        {"Sec-CH-UA-Arch,", "Sec-CH-UA-Arch"},
        {"Sec-CH-UA-Arch", "Sec-CH-UA-Arch,"},
        {"Sec-CH-UA-Arch;v=1", "Sec-CH-UA-Arch"},
        {"Sec-CH-UA-Arch", "Sec-CH-UA-Arch,,Sec-CH-UA-Model"},
        {NULL, "Sec-CH-UA-Arch"},
        {"Sec-CH-UA-Arch", NULL}
    };
    for (size_t i = 0; i < sizeof(malformed) / sizeof(malformed[0]); i++) {
        strcpy(accepted, "stale");
        if (!fetch_accepted_critical_client_hints(
                malformed[i].accept_ch, malformed[i].critical_ch,
                accepted, sizeof(accepted))
            || accepted[0] != '\0') return false;
    }
    return true;
}

/* Header decisions exactly at their bounds and for every browser-owned
   extra header name (each validation of a request walks them): a value of
   the maximum length passes, one byte more or a control byte fails; each
   forbidden name fails in any case, near misses and ordinary page headers
   pass. */
static bool test_request_header_decisions(void)
{
    static const struct {
        size_t offset;
        size_t maximum;
    } fields[] = {
        {offsetof(FetchRequest, content_type), 255},
        {offsetof(FetchRequest, cookie), BROWSER_COOKIE_HEADER_LIMIT - 1u},
        {offsetof(FetchRequest, if_none_match), 191},
        {offsetof(FetchRequest, if_modified_since), 127},
        {offsetof(FetchRequest, referer), 4095},
        {offsetof(FetchRequest, accept), 255},
        {offsetof(FetchRequest, user_agent), 511},
        {offsetof(FetchRequest, referrer_policy), 63},
    };
    static char value[BROWSER_COOKIE_HEADER_LIMIT + 16u];
    for (size_t f = 0; f < sizeof(fields) / sizeof(fields[0]); f++) {
        for (size_t length = fields[f].maximum - 1;
             length <= fields[f].maximum + 1; length++) {
            memset(value, 'a', length);
            value[length] = '\0';
            FetchRequest candidate = request();
            *(const char **) ((char *) &candidate + fields[f].offset) = value;
            FetchRequestValidationError error = FETCH_REQUEST_VALIDATION_OK;
            bool valid = fetch_request_validate(&candidate, &error);
            if (valid != (length <= fields[f].maximum)
                || (!valid && error != FETCH_REQUEST_VALIDATION_HEADER_VALUE))
                return false;
            if (length > fields[f].maximum) continue;
            /* A control byte anywhere, the last included. */
            value[length - 1] = '\x01';
            if (fetch_request_validate(&candidate, NULL)) return false;
            value[length - 1] = '\x7f';
            if (fetch_request_validate(&candidate, NULL)) return false;
        }
    }
    static const char *const forbidden[] = {
        "accept", "accept-charset", "accept-encoding",
        "access-control-request-headers", "access-control-request-method",
        "access-control-request-private-network", "connection",
        "content-length", "content-type", "cookie", "cookie2", "date", "dnt",
        "expect", "host", "if-modified-since", "if-none-match", "keep-alive",
        "origin", "permissions-policy", "referer", "set-cookie",
        "set-cookie2", "te", "trailer", "transfer-encoding", "upgrade",
        "upgrade-insecure-requests", "user-agent", "via", "ua", "ua-mobile",
        "ua-platform", "ua-full-version", "ua-full-version-list", "ua-arch",
        "ua-bitness", "ua-model", "ua-platform-version", "x-http-method",
        "x-http-method-override", "x-method-override", "Sec-Fetch-Site",
        "sec-anything", "Proxy-Authorization", "proxy-x", "USER-AGENT",
        "Accept"
    };
    static const char *const allowed[] = {
        "accepts", "acceptx", "cookies", "tee", "t", "u", "ua-", "uax",
        "x-http-methods", "x-method", "sec", "proxy", "oai-device-id",
        "oai-language", "x-openai-target-path", "authorization",
        "content-language", "x-requested-with", "via-proxy", "hosts"
    };
    char header[128];
    for (size_t i = 0; i < sizeof(forbidden) / sizeof(forbidden[0]); i++) {
        snprintf(header, sizeof(header), "%s: v", forbidden[i]);
        FetchRequest candidate = request();
        candidate.extra_headers = header;
        FetchRequestValidationError error = FETCH_REQUEST_VALIDATION_OK;
        if (fetch_request_validate(&candidate, &error)
            || error != FETCH_REQUEST_VALIDATION_EXTRA_HEADERS) {
            fprintf(stderr, "forbidden header allowed: %s\n", forbidden[i]);
            return false;
        }
        /* The same name after an allowed line. */
        snprintf(header, sizeof(header), "oai-device-id: 1\n%s: v",
                 forbidden[i]);
        if (fetch_request_validate(&candidate, NULL)) return false;
    }
    for (size_t i = 0; i < sizeof(allowed) / sizeof(allowed[0]); i++) {
        snprintf(header, sizeof(header), "%s: v\noai-language: en-US",
                 allowed[i]);
        FetchRequest candidate = request();
        candidate.extra_headers = header;
        if (!fetch_request_validate(&candidate, NULL)) {
            fprintf(stderr, "ordinary header refused: %s\n", allowed[i]);
            return false;
        }
    }
    return true;
}

/* Every request shape the validator admits fits the PSP worker's slot
   hand-off; one that did not ran curl on the browser thread (NW-04). */
static bool test_worker_carries_large_request_shapes(void)
{
    static char body[FETCH_REQUEST_BODY_LIMIT + 1u];
    static char headers[8192];
    memset(body, 'b', sizeof(body));
    size_t at = 0;
    /* Two 3,000-byte lines and a short one: 6,080 bytes in all, past the
       slot's inline 2,048 and a line past its old 2,047-byte line buffer. */
    for (unsigned line = 0; line < 2; line++) {
        at += (size_t) snprintf(headers + at, sizeof(headers) - at,
                                "X-Large-%u: ", line);
        memset(headers + at, 'h', 3000u);
        at += 3000u;
        headers[at++] = '\n';
    }
    at += (size_t) snprintf(headers + at, sizeof(headers) - at,
                            "Authorization: Bearer token");
    FetchRequest request = {
        .method = "POST",
        .body = body,
        .body_length = 16u * 1024u,
        .content_type = "application/json",
        .extra_headers = headers,
        .credentials = FETCH_CREDENTIALS_INCLUDE
    };
    const char *url = "https://example.test/api";
    bool ok = fetch_request_validate(&request, NULL)
        && fetch_background_transport_stream_shape_supported(
               url, &request, 64u * 1024u, 30000, true);
    request.body_length = FETCH_REQUEST_BODY_LIMIT;
    ok = ok && fetch_request_validate(&request, NULL)
        && fetch_background_transport_stream_shape_supported(
               url, &request, 64u * 1024u, 30000, true);
    /* The validator's bounds stay the worker's bounds. */
    request.body_length = FETCH_REQUEST_BODY_LIMIT + 1u;
    ok = ok && !fetch_background_transport_stream_shape_supported(
                   url, &request, 64u * 1024u, 30000, true);
    if (!ok) fprintf(stderr, "large request shape refused (%zu header "
                     "bytes)\n", strlen(headers));
    return ok;
}

/* The worker slot holds every Content-Type the validator admits (255
   bytes); a 128-byte one failed on the PSP as worker-request-shape. */
static bool test_worker_carries_longest_content_type(void)
{
    char type[257];
    memcpy(type, "multipart/form-data; boundary=", 30u);
    memset(type + 30, 'x', sizeof(type) - 30u);
    FetchRequest request = {
        .method = "POST", .body = "a=b", .body_length = 3u,
        .content_type = type,
        .credentials = FETCH_CREDENTIALS_INCLUDE
    };
    const char *url = "https://example.test/upload";
    bool ok = true;
    static const size_t lengths[] = {127u, 128u, 200u, 255u};
    for (size_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); i++) {
        type[lengths[i]] = '\0';
        bool valid = fetch_request_validate(&request, NULL);
        bool carried = fetch_background_transport_stream_shape_supported(
            url, &request, 64u * 1024u, 30000, true);
        if (!valid || !carried) {
            fprintf(stderr, "content type of %zu bytes: valid=%d "
                    "carried=%d\n", lengths[i], valid, carried);
            ok = false;
        }
        type[lengths[i]] = 'x';
    }
    /* One byte past the validator's limit is invalid everywhere. */
    type[256] = '\0';
    ok = ok && !fetch_request_validate(&request, NULL)
        && !fetch_background_transport_stream_shape_supported(
               url, &request, 64u * 1024u, 30000, true);
    return ok;
}

static bool test_request_validation_before_replay(void)
{
    FetchRequest candidate = request();
    FetchRequestValidationError error = FETCH_REQUEST_VALIDATION_OK;

#define REJECT_HEADER(field, value) do {                                    \
    candidate = request();                                                   \
    candidate.field = (value);                                               \
    error = FETCH_REQUEST_VALIDATION_OK;                                     \
    if (fetch_request_validate(&candidate, &error)                            \
        || error != FETCH_REQUEST_VALIDATION_HEADER_VALUE) return false;     \
} while (0)
    REJECT_HEADER(content_type, "text/plain\r\nX-Injected: yes");
    REJECT_HEADER(cookie, "safe=value\nX-Injected: yes");
    REJECT_HEADER(if_none_match, "value\twith-tab");
    REJECT_HEADER(if_modified_since, "date\x7f");
    REJECT_HEADER(referer, "https://example.test/\rbad");
    REJECT_HEADER(origin, "https://example.test/\nbad");
    REJECT_HEADER(accept, "text/html\t,*/*");
    REJECT_HEADER(sec_fetch_dest, "document\r");
    REJECT_HEADER(sec_fetch_dest, "");
    REJECT_HEADER(sec_fetch_mode, "navigate\n");
    REJECT_HEADER(sec_fetch_mode, "");
    REJECT_HEADER(sec_fetch_site, "same-origin\x1f");
    REJECT_HEADER(sec_fetch_site, "");
    REJECT_HEADER(user_agent, "Tilefinch\x7f");
    REJECT_HEADER(referrer_policy, "no-referrer\t");
#undef REJECT_HEADER

    candidate = request();
    candidate.method = "GET\r\nX-Injected: yes";
    error = FETCH_REQUEST_VALIDATION_OK;
    if (fetch_request_validate(&candidate, &error)
        || error != FETCH_REQUEST_VALIDATION_METHOD) return false;
    candidate.method = "GET /";
    if (fetch_request_validate(&candidate, NULL)) return false;
    candidate.method = "";
    if (fetch_request_validate(&candidate, NULL)) return false;
    static const char *const forbidden_methods[] = {
        "CONNECT", "trace", "TrAcK"
    };
    for (size_t i = 0;
         i < sizeof(forbidden_methods) / sizeof(forbidden_methods[0]); i++) {
        candidate = request();
        candidate.method = forbidden_methods[i];
        error = FETCH_REQUEST_VALIDATION_OK;
        if (fetch_request_validate(&candidate, &error)
            || error != FETCH_REQUEST_VALIDATION_METHOD) return false;
    }

    candidate = request();
    candidate.body = "x";
    candidate.body_length = SIZE_MAX;
    error = FETCH_REQUEST_VALIDATION_OK;
    if (fetch_request_validate(&candidate, &error)
        || error != FETCH_REQUEST_VALIDATION_BODY) return false;
    candidate.method = "POST";
    candidate.body_length = FETCH_REQUEST_BODY_LIMIT;
    if (!fetch_request_validate(&candidate, NULL)) return false;
    candidate.body_length = FETCH_REQUEST_BODY_LIMIT + 1u;
    if (fetch_request_validate(&candidate, NULL)) return false;
    candidate = request();
    candidate.body = "x";
    candidate.body_length = 1;
    if (fetch_request_validate(&candidate, NULL)) return false;
    candidate.method = "HEAD";
    if (fetch_request_validate(&candidate, NULL)) return false;

    candidate = request();
    candidate.raw_gzip_encoding = true;
    if (!fetch_request_validate(&candidate, NULL)) return false;
    candidate.identity_encoding = true;
    error = FETCH_REQUEST_VALIDATION_OK;
    if (fetch_request_validate(&candidate, &error)
        || error != FETCH_REQUEST_VALIDATION_CONTEXT) return false;

    /* Cookie header limit matches BROWSER_COOKIE_HEADER_LIMIT - 1 (up to 16 KiB). */
    {
        char big_cookie[BROWSER_COOKIE_HEADER_LIMIT + 1u];
        memset(big_cookie, 'a', BROWSER_COOKIE_HEADER_LIMIT);
        big_cookie[5000] = '\0';
        candidate = request();
        candidate.cookie = big_cookie;
        if (!fetch_request_validate(&candidate, NULL)) return false;
        big_cookie[5000] = 'a';
        big_cookie[BROWSER_COOKIE_HEADER_LIMIT - 1u] = '\0';
        if (!fetch_request_validate(&candidate, NULL)) return false;
        big_cookie[BROWSER_COOKIE_HEADER_LIMIT - 1u] = 'a';
        big_cookie[BROWSER_COOKIE_HEADER_LIMIT] = '\0';
        error = FETCH_REQUEST_VALIDATION_OK;
        if (fetch_request_validate(&candidate, &error)
            || error != FETCH_REQUEST_VALIDATION_HEADER_VALUE) return false;
    }

    candidate = request();
    candidate.cache_mode = FETCH_CACHE_RELOAD;
    if (!fetch_request_validate(&candidate, NULL)) return false;
    candidate.cache_mode = (FetchCacheMode) (FETCH_CACHE_RELOAD + 1);
    error = FETCH_REQUEST_VALIDATION_OK;
    if (fetch_request_validate(&candidate, &error)
        || error != FETCH_REQUEST_VALIDATION_CACHE_MODE) return false;

    candidate = request();
    candidate.credentials = (FetchCredentialPolicy) -1;
    error = FETCH_REQUEST_VALIDATION_OK;
    if (fetch_request_validate(&candidate, &error)
        || error != FETCH_REQUEST_VALIDATION_CREDENTIALS) return false;
    candidate = request();
    candidate.initiator_url = "not an absolute HTTP URL";
    error = FETCH_REQUEST_VALIDATION_OK;
    if (fetch_request_validate(&candidate, &error)
        || error != FETCH_REQUEST_VALIDATION_CONTEXT) return false;

    candidate = request();
    candidate.enforce_cors = true;
    candidate.origin = "https://stream.test";
    error = FETCH_REQUEST_VALIDATION_OK;
    if (fetch_request_validate(&candidate, &error)
        || error != FETCH_REQUEST_VALIDATION_CONTEXT) return false;
    candidate.initiator_url = "https://other.test/page";
    if (fetch_request_validate(&candidate, &error)
        || error != FETCH_REQUEST_VALIDATION_CONTEXT) return false;
    candidate.initiator_url = "https://stream.test/page";
    candidate.origin = "https://stream.test/path";
    if (fetch_request_validate(&candidate, &error)
        || error != FETCH_REQUEST_VALIDATION_CONTEXT) return false;
    candidate.origin = "https://stream.test";
    candidate.credentials = FETCH_CREDENTIALS_SAME_ORIGIN;
    candidate.credential_origin = "https://stream.test";
    if (!fetch_request_validate(&candidate, NULL)) return false;
    candidate.cors_cached_response_validated = true;
    error = FETCH_REQUEST_VALIDATION_OK;
    if (fetch_request_validate(&candidate, &error)
        || error != FETCH_REQUEST_VALIDATION_CONTEXT) return false;
    candidate.if_none_match = "\"cached\"";
    if (!fetch_request_validate(&candidate, NULL)) return false;
    candidate.enforce_cors = false;
    error = FETCH_REQUEST_VALIDATION_OK;
    if (fetch_request_validate(&candidate, &error)
        || error != FETCH_REQUEST_VALIDATION_CONTEXT) return false;
    candidate.enforce_cors = true;
    candidate.credential_origin = "https://other.test";
    error = FETCH_REQUEST_VALIDATION_OK;
    if (fetch_request_validate(&candidate, &error)
        || error != FETCH_REQUEST_VALIDATION_CONTEXT) return false;

    /* Keep the requested token at the end of its allocation. This catches
       token scanners which accidentally classify the terminating NUL as an
       HTTP token character and read beyond the string. */
    char terminal_hint_token[] = "Sec-CH-UA-Arch";
    candidate = request();
    candidate.send_client_hints = true;
    candidate.client_hint_tokens = terminal_hint_token;
    candidate.client_hint_origin = "https://stream.test";
    if (!fetch_request_validate(&candidate, NULL)) return false;
    candidate.client_hint_tokens = "Sec-CH-UA-Arch,";
    error = FETCH_REQUEST_VALIDATION_OK;
    if (fetch_request_validate(&candidate, &error)
        || error != FETCH_REQUEST_VALIDATION_CONTEXT) return false;

    candidate = request();
    candidate.extra_headers = "X-One: value\nX-Two: other";
    if (!fetch_request_validate(&candidate, NULL)) return false;
    const char *bad_extra_headers[] = {
        "Bad Name: value",
        "Host: attacker.test",
        "Content-Length: 0",
        "Transfer-Encoding: chunked",
        "Sec-Fetch-User: ?1",
        "Sec-CH-UA-Woof: forged",
        "Proxy-Authorization: Basic forged",
        "Accept-Encoding: identity",
        "Upgrade-Insecure-Requests: 0",
        "Cookie2: bypass=yes",
        "X-HTTP-Method-Override: TRACE",
        "X-One: value\r\nX-Injected: yes",
        "X-One: value\twith-tab",
        "X-One: value\nInjected",
        "X-One: value\n\nX-Two: value",
        "X-One: value\n"
    };
    for (size_t i = 0;
         i < sizeof(bad_extra_headers) / sizeof(bad_extra_headers[0]); i++) {
        candidate.extra_headers = bad_extra_headers[i];
        error = FETCH_REQUEST_VALIDATION_OK;
        if (fetch_request_validate(&candidate, &error)
            || error != FETCH_REQUEST_VALIDATION_EXTRA_HEADERS) return false;
    }
    candidate = request();
    candidate.extra_headers = "Authorization: Bearer fixture";
    if (!fetch_request_validate(&candidate, NULL)) return false;
    candidate.credentials = FETCH_CREDENTIALS_OMIT;
    candidate.extra_headers = "Cookie: bypass=yes";
    error = FETCH_REQUEST_VALIDATION_OK;
    if (fetch_request_validate(&candidate, &error)
        || error != FETCH_REQUEST_VALIDATION_EXTRA_HEADERS) return false;

    TilefinchRequestContext page_context = {
        .target_url = "https://stream.test/document",
        .initiator_url = "https://stream.test/page",
        .top_level_url = "https://stream.test/page",
        .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_IMAGE
    };
    FetchRequest page_transport = {
        .send_low_client_hints = true,
        .upgrade_insecure_requests = true
    };
    FetchPreparedPageRequest prepared;
    if (!fetch_prepare_page_request_context(
            &page_context, page_context.initiator_url, NULL, NULL,
            NULL, NULL, &page_transport, &prepared, NULL)) return false;
    const FetchRequest *authorized = fetch_prepared_page_request(&prepared);
    if (authorized == NULL) return false;
    candidate = *authorized;
    if (!fetch_request_validate(&candidate, NULL)) return false;
    FetchRequest unprepared = candidate;
    unprepared.prepared_page_version = 0;
    if (fetch_request_validate(&unprepared, NULL)) return false;
    candidate.sec_fetch_dest = "script";
    error = FETCH_REQUEST_VALIDATION_OK;
    if (fetch_request_validate(&candidate, &error)
        || error != FETCH_REQUEST_VALIDATION_CONTEXT) return false;
    page_context.mode = TILEFINCH_REQUEST_MODE_CORS;
    if (!fetch_prepare_page_request_context(
            &page_context, page_context.initiator_url, NULL, NULL,
            NULL, NULL, &page_transport, &prepared, NULL)) return false;
    authorized = fetch_prepared_page_request(&prepared);
    if (authorized == NULL) return false;
    candidate = *authorized;
    if (!candidate.enforce_cors
        || !fetch_request_validate(&candidate, NULL)) {
        fprintf(stderr, "transport-gated page CORS request was rejected\n");
        return false;
    }
    candidate.cors_response_check_deferred = true;
    if (fetch_request_validate(&candidate, NULL)) {
        fprintf(stderr, "double-gated page CORS request was accepted\n");
        return false;
    }
    candidate.enforce_cors = false;
    if (!fetch_request_validate(&candidate, NULL)) {
        fprintf(stderr, "deferred page CORS request was rejected\n");
        return false;
    }

    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);
    if (!replay_begin()) return false;
    FetchResult result = {.budget = &budget};
    candidate = request();
    candidate.credentials = FETCH_CREDENTIALS_OMIT;
    bool rejected_userinfo = !fetch_request_cancelable(
        &budget, "https://user:secret@stream.test/document", &candidate,
        4096, 1000, NULL, NULL, &result);
    bool rejected_non_http = !fetch_request_cancelable(
        &budget, "file:///tmp/document", &candidate, 4096, 1000,
        NULL, NULL, &result);
    page_context.target_url = "https://stream.test/other";
    page_context.mode = TILEFINCH_REQUEST_MODE_NO_CORS;
    if (!fetch_prepare_page_request_context(
            &page_context, page_context.initiator_url, NULL, NULL,
            NULL, NULL, &page_transport, &prepared, NULL)) return false;
    authorized = fetch_prepared_page_request(&prepared);
    if (authorized == NULL) return false;
    candidate = *authorized;
    bool rejected_page_target = !fetch_request_cancelable(
        &budget, "https://stream.test/document", &candidate,
        4096, 1000, NULL, NULL, &result);
    candidate = request();
    candidate.method = "GET\r\nX-Injected: yes";
    bool rejected_method = !fetch_request_cancelable(
        &budget, "https://stream.test/document", &candidate, 4096, 1000,
        NULL, NULL, &result);
    candidate = request();
    candidate.content_type = "text/plain\r\nX-Injected: yes";
    bool rejected_content_type = !fetch_request_cancelable(
        &budget, "https://stream.test/document", &candidate, 4096, 1000,
        NULL, NULL, &result);
    candidate = request();
    bool valid_after_rejections = fetch_request_cancelable(
        &budget, "HTTPS://STREAM.TEST:443/a/../document",
        &candidate, 4096, 1000, NULL, NULL, &result);
    bool sync_ok = rejected_userinfo && rejected_non_http
        && rejected_page_target
        && rejected_method && rejected_content_type
        && valid_after_rejections && result.status_code == 200
        && result.length == 383;
    fetch_result_destroy(&result);
    fetch_trace_end();
    if (!sync_ok || budget.current != 0 || !replay_begin()) return false;

    FetchScheduler *scheduler = fetch_scheduler_create(&budget, 1, 4096);
    if (fetch_scheduler_create(&budget, 1, SIZE_MAX) != NULL) return false;
    candidate = request();
    candidate.credentials = FETCH_CREDENTIALS_OMIT;
    uint64_t bad_url_id = scheduler == NULL ? 1
        : fetch_scheduler_enqueue(
              scheduler, "https://user:secret@stream.test/document",
              &candidate, 4096, 1000);
    candidate = request();
    candidate.method = "POST\nX-Injected: yes";
    uint64_t bad_method_id = scheduler == NULL ? 1
        : fetch_scheduler_enqueue(
              scheduler, "https://stream.test/document", &candidate,
              4096, 1000);
    candidate = request();
    candidate.content_type = "text/plain\rX-Injected: yes";
    uint64_t bad_content_type_id = scheduler == NULL ? 1
        : fetch_scheduler_enqueue(
              scheduler, "https://stream.test/document", &candidate,
              4096, 1000);
    candidate = request();
    uint64_t valid_id = scheduler == NULL ? 0
        : fetch_scheduler_enqueue(
              scheduler,
              "HTTPS://STREAM.TEST:443/a/../document",
              &candidate, 4096, 1000);
    uint64_t oversized_id = scheduler == NULL ? 1
        : fetch_scheduler_enqueue(
              scheduler, "https://stream.test/document", &candidate,
              SIZE_MAX, 1000);
    bool success = false, taken = false;
    memset(&result, 0, sizeof(result));
    result.budget = &budget;
    for (size_t i = 0; valid_id != 0 && i < 4 && !taken; i++) {
        (void) fetch_scheduler_pump(scheduler, 1, 0);
        taken = fetch_scheduler_take(
            scheduler, valid_id, &success, &result);
    }
    bool scheduler_ok = bad_url_id == 0 && bad_method_id == 0
        && bad_content_type_id == 0
        && oversized_id == 0
        && valid_id != 0 && taken && success && result.status_code == 200
        && result.length == 383;
    fetch_result_destroy(&result);
    fetch_scheduler_destroy(scheduler);
    fetch_trace_end();
    return scheduler_ok && budget.current == 0;
}

static bool run_complete(Consumer *consumer, bool irregular)
{
    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);
    if (!replay_begin()) return false;
    FetchScheduler *scheduler = fetch_scheduler_create(&budget, 1, 4096);
    FetchRequest fetch_request = request();
    FetchStreamOptions stream = {
        .on_headers = headers,
        .on_body = body,
        .on_stall = stall,
        .opaque = consumer,
        .chunk_bytes = irregular ? 0 : 31,
        .irregular_seed = irregular ? UINT64_C(0x123456789abcdef) : 0,
        .irregular_max_chunk_bytes = irregular ? 37 : 0,
        .stall_every_chunks = 3
    };
    uint64_t id = scheduler == NULL ? 0 : fetch_scheduler_enqueue_stream(
        scheduler, "https://stream.test/document", &fetch_request,
        4096, 1000, &stream);
    FetchPumpQuota quota = {
        .maximum_body_callbacks = 1,
        .maximum_body_bytes = 13,
        .maximum_time_us = 100000
    };
    bool success = false, taken = false, bounded = id != 0;
    FetchResult result = {.budget = &budget};
    FetchStreamMetrics stream_metrics = {0};
    for (size_t pump_count = 0; bounded && pump_count < 128; pump_count++) {
        FetchPumpMetrics pump;
        (void) fetch_scheduler_pump_bounded(
            scheduler, 1, 0, &quota, &pump);
        bounded = pump.body_callbacks <= 1 && pump.body_bytes <= 13;
        if (fetch_scheduler_take_stream(
                scheduler, id, &success, &stream_metrics, &result)) {
            taken = true;
            break;
        }
    }
    bool ok = bounded && taken && success && consumer->length == 383
        && result.length == 383 && consumer->headers == 1
        && stream_metrics.bytes_received == 383
        && stream_metrics.maximum_pump_bytes <= 13
        && stream_metrics.pump_calls > 1
        && stream_metrics.quota_yields > 0
        && consumer->stalls == stream_metrics.replay_stalls;
    fetch_result_destroy(&result);
    fetch_scheduler_destroy(scheduler);
    fetch_trace_end();
    return ok && budget.current == 0;
}

static bool test_deterministic_irregular(void)
{
    Consumer left = {0}, right = {0}, regular = {0};
    return run_complete(&left, true) && run_complete(&right, true)
        && run_complete(&regular, false)
        && left.length == right.length && left.length == regular.length
        && memcmp(left.bytes, right.bytes, left.length) == 0
        && memcmp(left.bytes, regular.bytes, left.length) == 0;
}

/* A caller-owned response ceiling is distinct from an ordinary transport
   failure. Parser-script admission uses this typed fact to open its cumulative
   work breaker; it must not infer exhaustion from an error string. */
static bool test_response_limit_attribution(void)
{
    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);
    if (!replay_begin()) return false;
    FetchScheduler *scheduler = fetch_scheduler_create(&budget, 1, 4096);
    FetchRequest fetch_request = request();
    uint64_t id = scheduler == NULL ? 0 : fetch_scheduler_enqueue(
        scheduler, "https://stream.test/document", &fetch_request, 32, 1000);
    FetchResult result = {.budget = &budget};
    bool success = true, taken = false;
    for (size_t i = 0; id != 0 && i < 8; i++) {
        (void) fetch_scheduler_pump(scheduler, 1, 0);
        if (fetch_scheduler_take(scheduler, id, &success, &result)) {
            taken = true;
            break;
        }
    }
    bool ok = taken && !success && result.response_limit_exceeded
        && !result.timed_out && result.data == NULL && result.length == 0u
        && strstr(result.error, "exceeds request quota") != NULL;
    fetch_result_destroy(&result);
    fetch_scheduler_destroy(scheduler);
    fetch_trace_end();
    if (!ok || budget.current != 0 || !replay_begin()) return false;

    scheduler = fetch_scheduler_create(&budget, 1, 4096);
    id = scheduler == NULL ? 0 : fetch_scheduler_enqueue(
        scheduler, "https://stream.test/document", &fetch_request, 4096, 1000);
    result = (FetchResult) {.budget = &budget};
    success = false;
    taken = false;
    for (size_t i = 0; id != 0 && i < 8; i++) {
        (void) fetch_scheduler_pump(scheduler, 1, 0);
        if (fetch_scheduler_take(scheduler, id, &success, &result)) {
            taken = true;
            break;
        }
    }
    ok = taken && success && !result.response_limit_exceeded
        && result.length == 383u;
    fetch_result_destroy(&result);
    fetch_scheduler_destroy(scheduler);
    fetch_trace_end();
    return ok && budget.current == 0;
}

static bool test_cancel_and_truncate(void)
{
    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);
    if (!replay_begin()) return false;
    FetchScheduler *scheduler = fetch_scheduler_create(&budget, 1, 4096);
    Consumer consumer = {0};
    FetchRequest fetch_request = request();
    FetchStreamOptions stream = {
        .on_headers = headers, .on_body = body, .opaque = &consumer,
        .chunk_bytes = 7
    };
    uint64_t id = scheduler == NULL ? 0 : fetch_scheduler_enqueue_stream(
        scheduler, "https://stream.test/document", &fetch_request,
        4096, 1000, &stream);
    FetchPumpQuota quota = {1, 7, 100000};
    (void) fetch_scheduler_pump_bounded(scheduler, 1, 0, &quota, NULL);
    bool cancelled = id != 0
        && fetch_scheduler_cancel(scheduler, id, "test cancellation");
    bool success = true;
    FetchResult result = {.budget = &budget};
    FetchStreamMetrics metrics = {0};
    bool taken = fetch_scheduler_take_stream(
        scheduler, id, &success, &metrics, &result);
    bool ok = cancelled && taken && !success && metrics.cancelled
        && result.length == consumer.length && consumer.length <= 7;
    fetch_result_destroy(&result);
    fetch_scheduler_destroy(scheduler);
    fetch_trace_end();
    if (!ok || budget.current != 0 || !replay_begin()) return false;

    scheduler = fetch_scheduler_create(&budget, 1, 4096);
    memset(&consumer, 0, sizeof(consumer));
    stream.opaque = &consumer;
    stream.truncate_after_bytes = 29;
    id = scheduler == NULL ? 0 : fetch_scheduler_enqueue_stream(
        scheduler, "https://stream.test/document", &fetch_request,
        4096, 1000, &stream);
    taken = false;
    for (size_t i = 0; id != 0 && i < 32; i++) {
        (void) fetch_scheduler_pump_bounded(scheduler, 1, 0, &quota, NULL);
        if (fetch_scheduler_take_stream(
                scheduler, id, &success, &metrics, &result)) {
            taken = true;
            break;
        }
    }
    ok = taken && !success && metrics.truncated
        && metrics.bytes_received == 29 && consumer.length == 29;
    fetch_result_destroy(&result);
    fetch_scheduler_destroy(scheduler);
    fetch_trace_end();
    if (!ok || budget.current != 0) return false;

    /*
     * A platform network restart must be able to retire every easy handle
     * before its native stack disappears while leaving ordinary failure
     * results for the page/resource owners to consume.
     */
    scheduler = fetch_scheduler_create(&budget, 2, 8192);
    FetchRequest cancel_request = request();
    uint64_t cancel_ids[2] = {
        scheduler == NULL ? 0 : fetch_scheduler_enqueue(
            scheduler, "https://cancel-all.invalid/one",
            &cancel_request, 4096, 1000),
        scheduler == NULL ? 0 : fetch_scheduler_enqueue(
            scheduler, "https://cancel-all.invalid/two",
            &cancel_request, 4096, 1000)
    };
    size_t pending_before = fetch_scheduler_pending(scheduler);
    size_t cancelled_all = fetch_scheduler_cancel_all(
        scheduler, "platform network restart");
    ok = scheduler != NULL && cancel_ids[0] != 0 && cancel_ids[1] != 0
        && pending_before == 2
        && cancelled_all == 2
        && fetch_scheduler_pending(scheduler) == 0
        && fetch_scheduler_cancel_all(
               scheduler, "duplicate restart") == 0;
    for (size_t i = 0; i < 2; i++) {
        success = true;
        result = (FetchResult) {.budget = &budget};
        ok = ok && fetch_scheduler_take(
            scheduler, cancel_ids[i], &success, &result)
            && !success
            && strcmp(result.error, "platform network restart") == 0;
        fetch_result_destroy(&result);
    }
    fetch_scheduler_destroy(scheduler);
    if (!ok) {
        fprintf(stderr,
                "cancel-all state ids=%llu,%llu pending=%zu cancelled=%zu\n",
                (unsigned long long) cancel_ids[0],
                (unsigned long long) cancel_ids[1],
                pending_before, cancelled_all);
    }
    return ok && budget.current == 0;
}

static bool test_buffered_fetch_respects_pump_quota(void)
{
    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);
    if (!replay_begin()) return false;
    FetchScheduler *scheduler = fetch_scheduler_create(&budget, 1, 4096);
    FetchRequest fetch_request = request();
    uint64_t id = scheduler == NULL ? 0 : fetch_scheduler_enqueue(
        scheduler, "https://stream.test/document", &fetch_request,
        4096, 1000);
    FetchPumpQuota quota = {
        .maximum_body_callbacks = 1,
        .maximum_body_bytes = 13,
        .maximum_time_us = 100000
    };
    bool success = false, taken = false, bounded = id != 0;
    bool yielded = false;
    bool progress_observed = false;
    bool completion_observed = false;
    size_t previous_received = 0;
    size_t pumps = 0;
    FetchResult result = {.budget = &budget};
    for (; bounded && pumps < 128; pumps++) {
        FetchPumpMetrics pump;
        (void) fetch_scheduler_pump_bounded(
            scheduler, 1, 0, &quota, &pump);
        bounded = pump.body_callbacks <= 1 && pump.body_bytes <= 13;
        yielded = yielded || pump.quota_yielded;
        FetchRequestProgress progress;
        if (fetch_scheduler_request_progress(scheduler, id, &progress)) {
            progress_observed = true;
            bounded = bounded
                && progress.received_body_bytes >= previous_received;
            previous_received = progress.received_body_bytes;
            completion_observed = completion_observed || progress.complete;
        }
        if (fetch_scheduler_take(
                scheduler, id, &success, &result)) {
            taken = true;
            break;
        }
    }
    bool ok = bounded && yielded && progress_observed && completion_observed
        && previous_received == 383 && pumps > 1 && taken && success
        && result.status_code == 200 && result.length == 383
        && result.data != NULL && result.data[result.length] == '\0';
    fetch_result_destroy(&result);
    fetch_scheduler_destroy(scheduler);
    fetch_trace_end();
    return ok && budget.current == 0;
}

static bool test_allocation_failure(void)
{
    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);
    if (!replay_begin()) return false;
    FetchScheduler *scheduler = fetch_scheduler_create(&budget, 1, 4096);
    Consumer consumer = {0};
    FetchRequest fetch_request = request();
    FetchStreamOptions stream = {
        .on_body = body, .opaque = &consumer, .chunk_bytes = 7
    };
    budget_inject_failure_after(&budget, 0);
    uint64_t id = scheduler == NULL ? 0 : fetch_scheduler_enqueue_stream(
        scheduler, "https://stream.test/document", &fetch_request,
        4096, 1000, &stream);
    budget_clear_failure_injection(&budget);
    bool success = true;
    FetchResult result = {.budget = &budget};
    FetchStreamMetrics metrics = {0};
    if (id != 0) (void) fetch_scheduler_pump(scheduler, 1, 0);
    bool taken = id != 0 && fetch_scheduler_take_stream(
        scheduler, id, &success, &metrics, &result);
    bool ok = id == 0 || (taken && !success);
    fetch_result_destroy(&result);
    fetch_scheduler_destroy(scheduler);
    fetch_trace_end();
    return ok && budget.current == 0;
}

static bool test_deferred_transport_startup(void)
{
    Budget budget;
    budget_init(&budget, 4u * 1024u * 1024u);
    BudgetReservation ballast = {0};
    bool ok = budget_reservation_acquire(&ballast, &budget,
        BUDGET_CATEGORY_RESOURCE, budget.limit - 65536u);
    FetchSchedulerDomain *domain = fetch_scheduler_domain_create(&budget, 1);
    FetchScheduler *scheduler = fetch_scheduler_create_deferred_in_domain(domain, 1, 4096);
    size_t idle_bytes = budget.current;
    FetchSchedulerDomainMetrics metrics = {0};
    ok = ok && domain != NULL && scheduler != NULL
        && fetch_scheduler_domain_metrics(domain, &metrics)
        && metrics.active_views == 1 && metrics.active_slots == 0
        && idle_bytes - (budget.limit - 65536u) < 4096u
        && fetch_scheduler_pump(scheduler, 1, 1) == 0
        && budget.current == idle_bytes;
    FetchRequest shape = request();
    uint64_t id = fetch_scheduler_enqueue(scheduler,
        "https://stream.test/document", &shape, 4096, 1000);
    ok = ok && id == 0 && budget.current == idle_bytes
        && fetch_scheduler_domain_metrics(domain, &metrics)
        && metrics.active_slots == 0
        && strstr(fetch_scheduler_last_error(scheduler), "reservation") != NULL;
    budget_reservation_release(&ballast);
    /* A refused first setup must not poison the later request or its cancel. */
    bool replay = replay_begin();
    ok = replay && ok;
    id = replay ? fetch_scheduler_enqueue(scheduler,
        "https://stream.test/document", &shape, 4096, 1000) : 0;
    ok = ok && id != 0 && fetch_scheduler_cancel(scheduler, id, "test cancellation");
    bool success = true;
    FetchResult result = {0};
    ok = ok && fetch_scheduler_take(scheduler, id, &success, &result)
        && !success && fetch_scheduler_domain_metrics(domain, &metrics)
        && metrics.active_slots == 0;
    fetch_result_destroy(&result);
    fetch_trace_end();
    fetch_scheduler_destroy(scheduler);
    fetch_scheduler_domain_release(domain);
    /* Empty deferred schedulers also tear down without transport ownership. */
    domain = fetch_scheduler_domain_create(&budget, 1);
    scheduler = fetch_scheduler_create_deferred_in_domain(domain, 1, 4096);
    ok = ok && scheduler != NULL;
    fetch_scheduler_destroy(scheduler);
    fetch_scheduler_domain_release(domain);
    return ok && budget.current == 0;
}

static bool refuse_secure_random(void *context, void *data, size_t length)
{
    (void) data;
    (void) length;
    (*(size_t *) context)++;
    return false;
}

static bool grant_secure_random(void *context, void *data, size_t length)
{
    (*(size_t *) context)++;
    memset(data, 0x5a, length);
    return true;
}

/* curl's global initialization must not run until secure random is ready
   (curl 8.22 keeps a failed TLS init as done). A refusal fails the first
   user with its own error, costs nothing, and is asked again by the next
   first user rather than remembered. */
static bool test_secure_random_gate(void)
{
    Budget budget;
    budget_init(&budget, 4u * 1024u * 1024u);
    size_t draws = 0;
    TilefinchPlatformServices services = {
        .context = &draws, .secure_random = refuse_secure_random
    };
    tilefinch_platform_set_services(&services);
    char error[96] = {0};
    FetchScheduler *scheduler = fetch_scheduler_create_ex(
        &budget, 1, 4096, error, sizeof(error));
    bool ok = scheduler == NULL && draws == 1u
        && strcmp(error, "secure random source is not ready") == 0
        && budget.current == 0;
    scheduler = fetch_scheduler_create_ex(
        &budget, 1, 4096, error, sizeof(error));
    ok = ok && scheduler == NULL && draws == 2u
        && strcmp(error, "secure random source is not ready") == 0;
    /* A deferred scheduler reports the same refusal at its first request. */
    FetchSchedulerDomain *domain = fetch_scheduler_domain_create(&budget, 1);
    FetchScheduler *deferred = domain == NULL ? NULL
        : fetch_scheduler_create_deferred_in_domain(domain, 1, 4096);
    FetchRequest shape = request();
    ok = ok && deferred != NULL && draws == 2u
        && fetch_scheduler_enqueue(deferred, "https://stream.test/document",
                                   &shape, 4096, 1000) == 0
        && draws == 3u
        && strcmp(fetch_scheduler_last_error(deferred),
                  "secure random source is not ready") == 0;
    fetch_scheduler_destroy(deferred);
    fetch_scheduler_domain_release(domain);

    services.secure_random = grant_secure_random;
    tilefinch_platform_set_services(&services);
    scheduler = fetch_scheduler_create_ex(
        &budget, 1, 4096, error, sizeof(error));
    ok = ok && scheduler != NULL && draws == 4u && error[0] == '\0';
    /* Later users share the initialized transport without drawing again. */
    FetchScheduler *second = fetch_scheduler_create(&budget, 1, 4096);
    ok = ok && second != NULL && draws == 4u;
    fetch_scheduler_destroy(second);
    fetch_scheduler_destroy(scheduler);
    tilefinch_platform_set_services(NULL);
    return ok && budget.current == 0;
}

static bool test_lazy_shared_scheduler_domain(void)
{
    Budget budget;
    budget_init(&budget, 4u * 1024u * 1024u);

    /* Keep libcurl's process-wide bounded pool alive so the measurements below
       isolate scheduler/domain metadata rather than first-user transport
       initialization. */
    FetchScheduler *sentinel = fetch_scheduler_create(&budget, 1, 4096);
    if (sentinel == NULL) return false;
    size_t baseline = budget.current;

    char create_error[96] = {0};
    budget_inject_failure_after(&budget, 0);
    FetchScheduler *diagnostic_failure = fetch_scheduler_create_ex(
        &budget, 1, 4096, create_error, sizeof(create_error));
    budget_clear_failure_injection(&budget);
    bool diagnostic_ok = diagnostic_failure == NULL
        && strstr(create_error, "memory") != NULL
        && budget.current == baseline;
    fetch_scheduler_destroy(diagnostic_failure);

    FetchSchedulerDomain *domain = fetch_scheduler_domain_create(&budget, 2);
    FetchScheduler *left = fetch_scheduler_create_in_domain(
        domain, 2, 8192);
    FetchScheduler *right = fetch_scheduler_create_in_domain(
        domain, 2, 8192);
    FetchSchedulerDomainMetrics metrics = {0};
    bool ok = diagnostic_ok && domain != NULL && left != NULL && right != NULL
        && fetch_scheduler_domain_metrics(domain, &metrics)
        && metrics.maximum_active_slots == 2
        && metrics.active_slots == 0 && metrics.peak_active_slots == 0
        && metrics.rejected_enqueues == 0
        && metrics.active_views == 2 && metrics.peak_active_views == 2
        /* Two idle views and their domain must not contain even one former
           10-KiB ScheduledFetch payload. */
        && budget.current >= baseline
        && budget.current - baseline < 4096;

    size_t idle_current = budget.current;
    budget_inject_failure_after(&budget, 0);
    FetchScheduler *failed_view = fetch_scheduler_create_in_domain(
        domain, 1, 4096);
    budget_clear_failure_injection(&budget);
    ok = ok && failed_view == NULL && budget.current == idle_current
        && fetch_scheduler_domain_metrics(domain, &metrics)
        && metrics.active_views == 2 && metrics.peak_active_views == 2;

    FetchRequest fetch_request = request();
    fetch_inject_failure_once(FETCH_INJECT_TIMEOUT);
    uint64_t left_id = left == NULL ? 0 : fetch_scheduler_enqueue(
        left, "https://stream.test/document", &fetch_request, 4096, 1000);
    ok = ok && left_id != 0
        && fetch_scheduler_domain_metrics(domain, &metrics)
        && metrics.active_slots == 1 && metrics.peak_active_slots == 1;

    fetch_inject_failure_once(FETCH_INJECT_TLS);
    uint64_t right_id = right == NULL ? 0 : fetch_scheduler_enqueue(
        right, "https://stream.test/document", &fetch_request, 4096, 1000);
    ok = ok && right_id != 0
        && fetch_scheduler_domain_metrics(domain, &metrics)
        && metrics.active_slots == 2 && metrics.peak_active_slots == 2;

    /* Local space remains in both independent views, but their shared domain
       applies creator-independent backpressure. The rejected request does not
       consume the one-shot fault. */
    fetch_inject_failure_once(FETCH_INJECT_REDIRECT);
    uint64_t rejected = left == NULL ? 1 : fetch_scheduler_enqueue(
        left, "https://stream.test/document", &fetch_request, 4096, 1000);
    fetch_inject_failure_once(FETCH_INJECT_NONE);
    ok = ok && rejected == 0
        && strstr(fetch_scheduler_last_error(left), "slots") != NULL
        && fetch_scheduler_domain_metrics(domain, &metrics)
        && metrics.active_slots == 2 && metrics.rejected_enqueues == 1;

    bool success = true;
    FetchResult result = {.budget = &budget};
    ok = ok && fetch_scheduler_take(left, left_id, &success, &result)
        && !success;
    fetch_result_destroy(&result);
    ok = ok && fetch_scheduler_domain_metrics(domain, &metrics)
        && metrics.active_slots == 1;

    /* Slot reservation and lazy metadata allocation roll back together. */
    budget_inject_failure_after(&budget, 0);
    uint64_t allocation_failure = fetch_scheduler_enqueue(
        left, "https://stream.test/document", &fetch_request, 4096, 1000);
    budget_clear_failure_injection(&budget);
    ok = ok && allocation_failure == 0
        && strstr(fetch_scheduler_last_error(left), "memory") != NULL
        && fetch_scheduler_domain_metrics(domain, &metrics)
        && metrics.active_slots == 1 && metrics.rejected_enqueues == 1;

    fetch_inject_failure_once(FETCH_INJECT_CANCELLED);
    uint64_t discard_id = fetch_scheduler_enqueue(
        left, "https://stream.test/document", &fetch_request, 4096, 1000);
    ok = ok && discard_id != 0
        && fetch_scheduler_discard(left, discard_id)
        && fetch_scheduler_domain_metrics(domain, &metrics)
        && metrics.active_slots == 1;
    /* Abandon a completed result without consuming the other owner's slot. */
    fetch_inject_failure_once(FETCH_INJECT_CANCELLED);
    uint64_t abandoned = fetch_scheduler_enqueue(
        left, "https://stream.test/document", &fetch_request, 4096, 1000);
    ok = ok && abandoned != 0;
    fetch_scheduler_release_request(left, &abandoned, "retired");
    fetch_scheduler_release_request(left, &abandoned, "already retired");
    ok = ok && !abandoned && fetch_scheduler_domain_metrics(domain, &metrics)
        && metrics.active_slots == 1;
    result = (FetchResult) {.budget = &budget};
    ok = ok && fetch_scheduler_take(right, right_id, &success, &result)
        && !success;
    fetch_result_destroy(&result);
    ok = ok && fetch_scheduler_domain_metrics(domain, &metrics)
        && metrics.active_slots == 0 && metrics.peak_active_slots == 2;

    fetch_scheduler_destroy(left);
    fetch_scheduler_destroy(right);
    ok = ok && fetch_scheduler_domain_metrics(domain, &metrics)
        && metrics.active_views == 0 && metrics.peak_active_views == 2;
    fetch_scheduler_domain_release(domain);
    ok = ok && budget.current == baseline;

    /* Releasing the creator reference before a view is safe. Destruction of a
       still-occupied view releases both its slot and the final domain ref. */
    domain = fetch_scheduler_domain_create(&budget, 1);
    FetchSchedulerDomain *observer = fetch_scheduler_domain_retain(domain);
    left = fetch_scheduler_create_in_domain(domain, 1, 4096);
    fetch_scheduler_domain_release(domain);
    fetch_inject_failure_once(FETCH_INJECT_TIMEOUT);
    left_id = left == NULL ? 0 : fetch_scheduler_enqueue(
        left, "https://stream.test/document", &fetch_request, 4096, 1000);
    ok = ok && observer != NULL && left != NULL && left_id != 0;
    fetch_scheduler_destroy(left);
    ok = ok && fetch_scheduler_domain_metrics(observer, &metrics)
        && metrics.active_slots == 0 && metrics.active_views == 0;
    fetch_scheduler_domain_release(observer);
    ok = ok && budget.current == baseline;

    fetch_scheduler_destroy(sentinel);
    return ok && budget.current == 0;
}

/*
 * Speculative lanes (the navigation preload scanner) must not spend the byte
 * pool an authoritative fetch is about to need. Reservations are taken in
 * full at enqueue and only released at completion, so on a slow link several
 * requests are outstanding at once; this exercises the headroom predicate the
 * preload launcher gates on, against a pool sized the way
 * navigation_stream_prepare_runtime sizes it (preload lane + authoritative
 * lanes, in units of the largest single file limit).
 */
static bool test_reservation_headroom_gate(void)
{
    enum {
        UNIT = 4096,
        PRELOAD_LANES = 2,
        AUTHORITATIVE_LANES = 4,
        POOL = (PRELOAD_LANES + AUTHORITATIVE_LANES) * UNIT,
        /* What a preload must leave free: the blocking stylesheet checkpoint
           plus the parser-blocking script queued behind it. */
        RESERVE = 2 * UNIT
    };
    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);
    FetchScheduler *scheduler = fetch_scheduler_create(&budget, 12, POOL);
    if (scheduler == NULL) return false;
    FetchRequest fetch_request = {.method = "GET"};

    /* Never pumped, so each stays in flight and keeps its whole reservation -
       the shape a real network produces and hermetic replay never does. */
    static const char *const holds[] = {
        "https://headroom-one.invalid/a", "https://headroom-two.invalid/b",
        "https://headroom-three.invalid/c", "https://headroom-four.invalid/d",
        "https://headroom-five.invalid/e", "https://headroom-six.invalid/f"
    };
    enum { HOLD_LIMIT = sizeof(holds) / sizeof(holds[0]) };
    uint64_t hold_ids[HOLD_LIMIT] = {0};
    bool ok = fetch_scheduler_reservation_available(scheduler, UNIT, RESERVE)
        /* A request larger than the whole pool is refused outright. */
        && !fetch_scheduler_reservation_available(scheduler, POOL + 1u, 0)
        /* Degenerate arguments never claim room. */
        && !fetch_scheduler_reservation_available(NULL, UNIT, RESERVE)
        && !fetch_scheduler_reservation_available(scheduler, 0, 0);

    size_t launched = 0;
    for (size_t i = 0; ok && i < HOLD_LIMIT; i++) {
        /* This is the loop the preload launcher runs: consult the gate, and
           only reserve when the authoritative headroom survives the reserve.
           More candidates are offered than the pool can take, so the gate -
           not the candidate list - has to be what stops the sweep. */
        if (!fetch_scheduler_reservation_available(
                scheduler, UNIT, RESERVE)) break;
        hold_ids[i] = fetch_scheduler_enqueue(
            scheduler, holds[i], &fetch_request, UNIT, 1000);
        if (hold_ids[i] == 0) ok = false;
        launched++;
    }

    size_t reserved = 0, maximum_reserved = 0;
    fetch_scheduler_reservation_state(
        scheduler, &reserved, &maximum_reserved, NULL, NULL);
    /* Four of the six fit. The fifth would drop the pool below the two units
       the authoritative lanes are owed, so speculation stops there however
       many candidates remain queued. */
    ok = ok && launched == 4
        && reserved == 4u * UNIT && maximum_reserved == POOL
        && !fetch_scheduler_reservation_available(scheduler, UNIT, RESERVE)
        /* The point of the gate: what it held back is still enqueueable by an
           authoritative caller, which asks for no headroom of its own. */
        && fetch_scheduler_reservation_available(scheduler, UNIT, 0)
        && fetch_scheduler_reservation_available(scheduler, RESERVE, 0);

    /* Attempted unconditionally: this is the enqueue the device regression
       refused, so it must be exercised even when an assertion above has
       already failed, to name the production symptom in the diagnostic. */
    uint64_t authoritative = fetch_scheduler_enqueue(
        scheduler, "https://headroom-blocking.invalid/app.css",
        &fetch_request, UNIT, 1000);
    ok = ok && authoritative != 0
        && strstr(fetch_scheduler_last_error(scheduler),
                  "exceeds scheduler byte bound") == NULL;

    /* Completions reopen the speculative lane, so a preload the gate skipped
       is deferred rather than lost: the launcher is re-entered on progress and
       finds room again. */
    for (size_t i = 0; ok && i < 2; i++) {
        FetchResult result = {.budget = &budget};
        bool success = false;
        (void) fetch_scheduler_cancel(
            scheduler, hold_ids[i], "headroom test");
        ok = fetch_scheduler_take(scheduler, hold_ids[i], &success, &result);
        fetch_result_destroy(&result);
        hold_ids[i] = 0;
    }
    ok = ok && fetch_scheduler_reservation_available(scheduler, UNIT, RESERVE);

    if (!ok) {
        fprintf(stderr,
                "reservation headroom gate: launched=%zu reserved=%zu/%zu "
                "authoritative=%llu error=\"%s\"\n",
                launched, reserved, maximum_reserved,
                (unsigned long long) authoritative,
                fetch_scheduler_last_error(scheduler));
    }
    (void) fetch_scheduler_cancel_all(scheduler, "headroom test teardown");
    fetch_scheduler_destroy(scheduler);
    return ok && budget.current == 0;
}

typedef struct {
    int listener;
    int client;
} SilentServer;

static void *silent_server_run(void *opaque)
{
    SilentServer *server = opaque;
    server->client = accept(server->listener, NULL, NULL);
    return NULL;
}

static uint64_t test_now_us(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t) now.tv_sec * UINT64_C(1000000)
        + (uint64_t) now.tv_nsec / UINT64_C(1000);
}

/* A module fetch stuck on a connection that accepted the request and never
   answered held chatgpt.com's synchronous module graph for the whole 15 s
   deadline, twice. A request that opts into the stall watchdog fails once
   the window passes with no bytes, leaving the caller time to retry. */
static bool test_stall_abort_window(void)
{
    SilentServer server = {.listener = socket(AF_INET, SOCK_STREAM, 0),
                           .client = -1};
    struct sockaddr_in address = {.sin_family = AF_INET,
                                  .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t address_length = sizeof(address);
    if (server.listener < 0
        || bind(server.listener, (struct sockaddr *) &address,
                sizeof(address)) != 0
        || listen(server.listener, 1) != 0
        || getsockname(server.listener, (struct sockaddr *) &address,
                       &address_length) != 0) return false;
    pthread_t thread;
    if (pthread_create(&thread, NULL, silent_server_run, &server) != 0)
        return false;
    char url[64];
    snprintf(url, sizeof(url), "http://127.0.0.1:%u/module.js",
             (unsigned) ntohs(address.sin_port));
    Budget budget;
    budget_init(&budget, 4u * 1024u * 1024u);
    FetchScheduler *scheduler = fetch_scheduler_create(&budget, 1, 65536);
    FetchRequest candidate = {.method = "GET", .allow_http_errors = true,
                              .stall_abort_seconds = 1};
    FetchResult *result = fetch_result_create(&budget);
    uint64_t started = test_now_us();
    bool fetched = scheduler != NULL && result != NULL
        && fetch_scheduler_request(scheduler, url, &candidate, 4096, 6000,
                                   result);
    uint64_t elapsed = test_now_us() - started;
    if (fetched || elapsed >= UINT64_C(4000000))
        fprintf(stderr, "stall-abort: fetched=%d elapsed=%lluus\n",
                fetched ? 1 : 0, (unsigned long long) elapsed);
    fetch_result_free(result);
    fetch_scheduler_destroy(scheduler);
    pthread_join(thread, NULL);
    if (server.client >= 0) close(server.client);
    close(server.listener);
    return !fetched && elapsed < UINT64_C(4000000) && budget.current == 0;
}

typedef struct {
    int listener;
    bool answer;
} TrickleServer;

/* Accepts one request; when answering, sends headers at once and then the
   body one byte per 250 ms, so the whole response outlasts a 2 s deadline
   while never pausing longer than the stall allowance. */
static void *trickle_server_run(void *opaque)
{
    TrickleServer *server = opaque;
    int client = accept(server->listener, NULL, NULL);
    if (client < 0) return NULL;
    char request_bytes[1024];
    (void) recv(client, request_bytes, sizeof(request_bytes), 0);
    if (server->answer) {
        static const char head[] =
            "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n"
            "Content-Length: 12\r\nConnection: close\r\n\r\n";
        (void) send(client, head, sizeof(head) - 1u, 0);
        for (int i = 0; i < 12; i++) {
            struct timespec pause = {.tv_nsec = 250000000L};
            nanosleep(&pause, NULL);
            (void) send(client, &"abcdefghijkl"[i], 1, 0);
        }
    } else {
        struct timespec pause = {.tv_sec = 4};
        nanosleep(&pause, NULL);
    }
    close(client);
    return NULL;
}

static bool run_trickle(bool answer, bool *success, FetchResult *result,
                        Consumer *consumer, uint64_t *elapsed, Budget *budget)
{
    TrickleServer server = {.listener = socket(AF_INET, SOCK_STREAM, 0),
                            .answer = answer};
    struct sockaddr_in address = {.sin_family = AF_INET,
                                  .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t address_length = sizeof(address);
    if (server.listener < 0
        || bind(server.listener, (struct sockaddr *) &address,
                sizeof(address)) != 0
        || listen(server.listener, 1) != 0
        || getsockname(server.listener, (struct sockaddr *) &address,
                       &address_length) != 0) return false;
    pthread_t thread;
    if (pthread_create(&thread, NULL, trickle_server_run, &server) != 0)
        return false;
    char url[64];
    snprintf(url, sizeof(url), "http://127.0.0.1:%u/answer",
             (unsigned) ntohs(address.sin_port));
    FetchScheduler *scheduler = fetch_scheduler_create(budget, 1, 4096);
    FetchRequest fetch_request = {.method = "GET"};
    FetchStreamOptions stream = {.on_headers = headers, .on_body = body,
                                 .opaque = consumer};
    uint64_t started = test_now_us();
    uint64_t id = scheduler == NULL ? 0 : fetch_scheduler_enqueue_stream(
        scheduler, url, &fetch_request, 4096, 2000, &stream);
    FetchStreamMetrics metrics = {0};
    bool taken = false;
    while (id != 0 && !taken && test_now_us() - started < UINT64_C(8000000)) {
        (void) fetch_scheduler_pump(scheduler, 1, 10);
        taken = fetch_scheduler_take_stream(
            scheduler, id, success, &metrics, result);
    }
    *elapsed = test_now_us() - started;
    fetch_scheduler_destroy(scheduler);
    pthread_join(thread, NULL);
    close(server.listener);
    return taken;
}

/* chatgpt.com's answer page streams for longer than the navigation
   deadline while bytes keep flowing; the deadline bounds only the wait for
   headers. A server that never answers still fails at that deadline. The
   headers callback already sees the hop's measured connection timing
   (Navigation Timing reads it while the body still streams): its first
   byte came before the three-second trickle, and the completed result's
   timing still covers the whole transfer. */
static bool test_stream_deadline_bounds_headers(void)
{
    /* A client that gives up closes the socket mid-trickle; report that as
       a failed case instead of dying on the server's next send. */
    (void) signal(SIGPIPE, SIG_IGN);
    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);
    Consumer flowing = {0}, silent = {0};
    bool flowing_success = false, silent_success = true;
    FetchResult flowing_result = {.budget = &budget};
    FetchResult silent_result = {.budget = &budget};
    uint64_t flowing_us = 0, silent_us = 0;
    bool ran = run_trickle(true, &flowing_success, &flowing_result,
                           &flowing, &flowing_us, &budget)
        && run_trickle(false, &silent_success, &silent_result,
                       &silent, &silent_us, &budget);
    bool ok = ran && flowing_success && flowing.length == 12
        && memcmp(flowing.bytes, "abcdefghijkl", 12) == 0
        && flowing_us > UINT64_C(2500000)
        && flowing.header_timing.measured
        && flowing.header_timing.connect_us
               <= flowing.header_timing.first_byte_us
        && flowing.header_timing.first_byte_us < UINT32_C(2000000)
        && flowing_result.transport_timing.measured
        && flowing_result.transport_timing.total_us > UINT32_C(2500000)
        && !silent_success && silent_result.timed_out
        && silent.headers == 0 && silent_us < UINT64_C(3500000);
    if (!ok)
        fprintf(stderr,
                "stream-deadline: ran=%d flowing=%d/%zu %lluus \"%s\" "
                "header-timing=%d/%u/%u total=%u "
                "silent=%d timed_out=%d %lluus\n",
                ran ? 1 : 0, flowing_success ? 1 : 0, flowing.length,
                (unsigned long long) flowing_us, flowing_result.error,
                flowing.header_timing.measured ? 1 : 0,
                (unsigned) flowing.header_timing.connect_us,
                (unsigned) flowing.header_timing.first_byte_us,
                (unsigned) flowing_result.transport_timing.total_us,
                silent_success ? 1 : 0, silent_result.timed_out ? 1 : 0,
                (unsigned long long) silent_us);
    fetch_result_destroy(&flowing_result);
    fetch_result_destroy(&silent_result);
    return ok && budget.current == 0;
}

/* A page mints fresh UUIDs into a request URL and body on every run and the
   server echoes them back; the page drops a response carrying another
   run's identifiers.  TILEFINCH_REPLAY_VOLATILE_UUIDS (lab/validation only)
   matches UUID-shaped query values as wildcards and rewrites the recorded
   request's UUIDs to the live request's in the served headers and body.
   Without it, replay is unchanged; with it, every other URL byte still
   matches exactly and unpaired or embedded UUIDs are served as recorded. */
#define VOLATILE_FIXTURE TILEFINCH_TEST_SOURCE_DIR \
    "/fixtures/http-response-key-volatile-uuid"
#define RECORDED_OP "11111111-2222-4333-8444-555555555555"
#define LIVE_OP "01234567-89ab-4cde-8f01-23456789abcd"
#define LIVE_PENDING "fedcba98-7654-4321-8fed-cba987654321"
#define LIVE_USER "0f0f0f0f-1e1e-4d2d-8c3c-4b4b4b4b4b4b"

static bool volatile_uuid_fetch(Budget *budget, const char *url,
                                bool streamed, Consumer *consumer,
                                FetchResult *result)
{
    static const char live_body[] =
        "prompt=hi&assistantMessageId=pending-" LIVE_PENDING
        "&userMessageId=" LIVE_USER;
    FetchRequest fetch_request = {
        .method = "POST",
        .body = live_body,
        .body_length = sizeof(live_body) - 1,
        .content_type = "application/x-www-form-urlencoded;charset=UTF-8",
        .send_low_client_hints = true
    };
    if (!streamed) {
        return fetch_request_cancelable(budget, url, &fetch_request, 4096,
                                        1000, NULL, NULL, result);
    }
    FetchScheduler *scheduler = fetch_scheduler_create(budget, 1, 4096);
    FetchStreamOptions stream = {
        .on_headers = headers, .on_body = body, .opaque = consumer,
        .chunk_bytes = 7
    };
    uint64_t id = scheduler == NULL ? 0 : fetch_scheduler_enqueue_stream(
        scheduler, url, &fetch_request, 4096, 1000, &stream);
    bool success = false, taken = false;
    FetchStreamMetrics metrics = {0};
    for (size_t pump = 0; id != 0 && pump < 256 && !taken; pump++) {
        (void) fetch_scheduler_pump(scheduler, 1, 0);
        taken = fetch_scheduler_take_stream(
            scheduler, id, &success, &metrics, result);
    }
    fetch_scheduler_destroy(scheduler);
    return taken && success;
}

static bool test_volatile_uuid_replay(void)
{
    static const char rekeyed[] =
        "op=" LIVE_OP ";for=assistant-pending-" LIVE_PENDING
        "-pending;user=" LIVE_USER
        ";keep=99999999-9999-4999-8999-999999999999"
        ";hex=a" RECORDED_OP ";again=" LIVE_OP "\n";
    const char *live_url =
        "https://volatile-uuid.test/updates?lightweight=0&operationId="
        LIVE_OP;
    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);
    char error[256] = {0};
    FetchTraceReplayStats stats = {0};
    FetchResult result = {.budget = &budget};
    Consumer consumer = {0};

    /* Off: a fresh identifier is a different route. */
    (void) unsetenv("TILEFINCH_REPLAY_VOLATILE_UUIDS");
    bool ok = fetch_trace_replay_begin_response_keyed(
            VOLATILE_FIXTURE, error, sizeof(error))
        && !volatile_uuid_fetch(&budget, live_url, false, NULL, &result)
        && strstr(result.error, "has no record") != NULL
        && fetch_trace_replay_stats(&stats)
        && stats.unmatched_request_count == 1
        && stats.matched_request_count == 0;
    fetch_result_destroy(&result);
    fetch_trace_end();

    /* On: served, identifiers echoed, even across 7-byte chunks. */
    ok = ok && setenv("TILEFINCH_REPLAY_VOLATILE_UUIDS", "1", 1) == 0
        && fetch_trace_replay_begin_response_keyed(
               VOLATILE_FIXTURE, error, sizeof(error));
    char header[96] = {0};
    result = (FetchResult) {.budget = &budget};
    ok = ok && volatile_uuid_fetch(&budget, live_url, true, &consumer,
                                   &result)
        && consumer.headers == 1
        && consumer.length == sizeof(rekeyed) - 1
        && memcmp(consumer.bytes, rekeyed, sizeof(rekeyed) - 1) == 0
        && fetch_response_header_value(&result, "x-turn-id", header,
                                       sizeof(header))
        && strcmp(header, "pending-" LIVE_PENDING) == 0
        && strcmp(result.effective_url, live_url) == 0;
    fetch_result_destroy(&result);
    result = (FetchResult) {.budget = &budget};
    ok = ok && volatile_uuid_fetch(&budget, live_url, false, NULL, &result)
        && result.length == sizeof(rekeyed) - 1
        && memcmp(result.data, rekeyed, sizeof(rekeyed) - 1) == 0;
    fetch_result_destroy(&result);

    /* Every non-UUID byte of the URL still keys the route. */
    static const char *const misses[] = {
        "https://volatile-uuid.test/updates?lightweight=1&operationId="
        LIVE_OP,
        "https://volatile-uuid.test/updates?lightweight=0&operation="
        LIVE_OP,
        "https://volatile-uuid.test/updates?lightweight=0&operationId="
        "not-a-uuid",
        "https://volatile-uuid.test/updates?operationId=" LIVE_OP
        "&lightweight=0",
        "https://volatile-uuid.test/fixed?id=" LIVE_OP "&v=1"
    };
    for (size_t index = 0;
         ok && index < sizeof(misses) / sizeof(misses[0]); index++) {
        result = (FetchResult) {.budget = &budget};
        ok = !volatile_uuid_fetch(&budget, misses[index], false, NULL,
                                  &result)
            && strstr(result.error, "has no record") != NULL;
        fetch_result_destroy(&result);
    }
    ok = ok && fetch_trace_replay_stats(&stats)
        && stats.request_count == 7 && stats.matched_request_count == 2
        && stats.served_request_count == 2
        && stats.unmatched_request_count == 5
        && stats.reusable_claim_count == 2
        && fetch_trace_replay_record_was_claimed(0)
        && !fetch_trace_replay_record_was_claimed(1);
    fetch_trace_end();
    (void) unsetenv("TILEFINCH_REPLAY_VOLATILE_UUIDS");
    return ok && budget.current == 0;
}

static uint64_t pacing_now_us;

static uint64_t pacing_clock_ns(void *context)
{
    (void) context;
    return pacing_now_us * UINT64_C(1000);
}

static bool copy_file(const char *from, const char *to, const char *find,
                      const char *replace)
{
    FILE *in = fopen(from, "rb");
    if (in == NULL) return false;
    char text[16384];
    size_t length = fread(text, 1, sizeof(text) - 1u, in);
    fclose(in);
    text[length] = '\0';
    FILE *out = fopen(to, "wb");
    if (out == NULL) return false;
    const char *at = find == NULL ? NULL : strstr(text, find);
    bool ok = at == NULL
        ? fwrite(text, 1, length, out) == length
        : fwrite(text, 1, (size_t) (at - text), out)
                == (size_t) (at - text)
            && fputs(replace, out) >= 0
            && fputs(at + strlen(find), out) >= 0;
    return fclose(out) == 0 && ok;
}

/* A 2.25 MiB response must fit with less than 4 MiB available. Exercise
   delivery, not just the final size after the response becomes shared. */
static bool test_buffered_growth_headroom(void)
{
    enum { MIB_BYTES = 1024u * 1024u, LENGTH = 9u * MIB_BYTES / 4u };
    char directory[] = "/tmp/tilefinch-response-growth-XXXXXX";
    if (mkdtemp(directory) == NULL) return false;
    const char *files[] = {"trace.meta", "0000.meta", "0000.body"};
    char path[128], from[256], error[256], replacement[48];
    snprintf(replacement, sizeof(replacement), "length=%u", (unsigned) LENGTH);
    bool ok = true;
    for (size_t i = 0; i < 2; i++) {
        snprintf(path, sizeof(path), "%s/%s", directory, files[i]);
        snprintf(from, sizeof(from), "%s/fixtures/http-stream/%s",
                 TILEFINCH_TEST_SOURCE_DIR, files[i]);
        ok = ok && copy_file(from, path, "length=383", replacement);
    }
    snprintf(path, sizeof(path), "%s/%s", directory, files[2]);
    FILE *file = fopen(path, "wb");
    unsigned char block[4096];
    ok = ok && file != NULL;
    for (unsigned i = 0; ok && i < LENGTH / sizeof(block); i++) {
        memset(block, (int) (i % 251u), sizeof(block));
        ok = fwrite(block, 1, sizeof(block), file) == sizeof(block);
    }
    if (file != NULL) ok = fclose(file) == 0 && ok;
    Budget budget;
    budget_init(&budget, 8u * MIB_BYTES);
    FetchRequest req = request();
    FetchResult result = {.budget = &budget};
    ok = ok && fetch_trace_replay_begin(directory, error, sizeof(error));
    FetchScheduler *scheduler = ok
        ? fetch_scheduler_create(&budget, 1, 5u * MIB_BYTES) : NULL;
    uint64_t id = scheduler == NULL ? 0 : fetch_scheduler_enqueue(
        scheduler, "https://stream.test/document", &req, 5u * MIB_BYTES, 5000);
    /* Isolate response headroom from the scheduler's own storage. */
    budget.limit = budget.current + 7u * MIB_BYTES / 2u;
    bool success = false;
    for (unsigned pump = 0; id && pump < 1024; pump++) {
        (void) fetch_scheduler_pump(scheduler, 1, 0);
        if (fetch_scheduler_take(scheduler, id, &success, &result)) break;
    }
    ok = ok && success && result.length == LENGTH && result.data[LENGTH] == '\0';
    for (unsigned i = 0; ok && i < LENGTH; i++)
        ok = (unsigned char)result.data[i] == (i / sizeof(block)) % 251u;
    fetch_result_destroy(&result);
    fetch_scheduler_destroy(scheduler);
    fetch_trace_end();
    for (size_t i = 0; i < 3; i++) {
        snprintf(path, sizeof(path), "%s/%s", directory, files[i]);
        (void) unlink(path);
    }
    (void) rmdir(directory);
    return ok && budget.current == 0;
}

/* Pumps until the replayed document is taken; returns the pump count or 0. */
static size_t pumps_until_taken(Budget *budget, const char *directory,
                                uint64_t advance_us_per_pump)
{
    char error[256] = {0};
    if (!fetch_trace_replay_begin(directory, error, sizeof(error))) return 0;
    FetchScheduler *scheduler = fetch_scheduler_create(budget, 1, 4096);
    FetchRequest fetch_request = request();
    uint64_t id = scheduler == NULL ? 0 : fetch_scheduler_enqueue(
        scheduler, "https://stream.test/document", &fetch_request,
        4096, 1000);
    FetchResult result = {.budget = budget};
    bool success = false;
    size_t taken = 0;
    for (size_t i = 1; id != 0 && i <= 64; i++) {
        pacing_now_us += advance_us_per_pump;
        (void) fetch_scheduler_pump(scheduler, 1, 0);
        if (fetch_scheduler_take(scheduler, id, &success, &result)) {
            taken = success ? i : 0;
            break;
        }
    }
    fetch_result_destroy(&result);
    fetch_scheduler_destroy(scheduler);
    fetch_trace_end();
    return taken;
}

/* A recorded response is held for its capture's pumps; with
   TILEFINCH_REPLAY_PUMP_US it is held for that many pumps' worth of wall
   time instead, however often the loop pumps. */
static bool test_replay_holds_by_pumps_or_wall_time(void)
{
    char directory[64];
    snprintf(directory, sizeof(directory), "%s",
             "/tmp/tilefinch-replay-pacing-XXXXXX");
    if (mkdtemp(directory) == NULL) return false;
    char path[128];
    bool ok = true;
    static const char *const files[] = {"0000.body", "0000.meta",
                                        "trace.meta"};
    for (size_t i = 0; ok && i < 3; i++) {
        char from[256];
        snprintf(from, sizeof(from), "%s/fixtures/http-stream/%s",
                 TILEFINCH_TEST_SOURCE_DIR, files[i]);
        snprintf(path, sizeof(path), "%s/%s", directory, files[i]);
        ok = copy_file(from, path, i == 1 ? "async-delay-pumps=0" : NULL,
                       "async-delay-pumps=5");
    }
    Budget budget;
    budget_init(&budget, 2u * 1024u * 1024u);
    TilefinchPlatformServices services = {
        .monotonic_time_ns = pacing_clock_ns
    };
    tilefinch_platform_set_services(&services);
    pacing_now_us = UINT64_C(5000000);
    unsetenv("TILEFINCH_REPLAY_PUMP_US");
    /* Pumps: the fifth pump releases it, whatever the clock says. */
    size_t by_pumps = ok ? pumps_until_taken(&budget, directory, 0) : 0;
    /* Wall time: 5 x 10 ms, whether the loop pumps every 2 ms... */
    setenv("TILEFINCH_REPLAY_PUMP_US", "10000", 1);
    size_t fast = ok ? pumps_until_taken(&budget, directory, 2000) : 0;
    /* ... or every 25 ms (it still needs one pump). */
    size_t slow = ok ? pumps_until_taken(&budget, directory, 25000) : 0;
    unsetenv("TILEFINCH_REPLAY_PUMP_US");
    tilefinch_platform_set_services(NULL);
    for (size_t i = 0; i < 3; i++) {
        snprintf(path, sizeof(path), "%s/%s", directory, files[i]);
        (void) unlink(path);
    }
    (void) rmdir(directory);
    if (by_pumps != 5 || fast != 25 || slow != 2) {
        fprintf(stderr, "replay pacing: pumps=%zu fast=%zu slow=%zu\n",
                by_pumps, fast, slow);
        return false;
    }
    return ok && budget.current == 0;
}

int main(void)
{
    static const struct {
        const char *name;
        bool (*run)(void);
    } cases[] = {
        {"ca-bundle", test_ca_bundle_configuration},
        {"pinned-ca-bundle", test_pinned_ca_bundle},
        {"critical-client-hints", test_accepted_critical_client_hints},
        {"request-validation", test_request_validation_before_replay},
        {"worker-large-shapes", test_worker_carries_large_request_shapes},
        {"worker-content-type-limit",
         test_worker_carries_longest_content_type},
        {"request-header-decisions", test_request_header_decisions},
        {"handshake-counters", test_handshake_counter_rendering},
        {"absent-handshake", test_replay_reports_absent_handshake_fields},
        {"retained-failure-delay", test_retained_failure_replay_delay},
        {"deterministic-irregular", test_deterministic_irregular},
        {"response-limit-attribution", test_response_limit_attribution},
        {"cancel-truncate", test_cancel_and_truncate},
        {"buffered-pump-quota", test_buffered_fetch_respects_pump_quota},
        {"buffered-growth", test_buffered_growth_headroom},
        {"allocation-failure", test_allocation_failure},
        {"deferred-transport", test_deferred_transport_startup},
        {"secure-random-gate", test_secure_random_gate},
        {"shared-scheduler-domain", test_lazy_shared_scheduler_domain},
        {"reservation-headroom", test_reservation_headroom_gate},
        {"stall-abort", test_stall_abort_window},
        {"stream-deadline", test_stream_deadline_bounds_headers},
        {"volatile-uuid-replay", test_volatile_uuid_replay},
        {"replay-pacing", test_replay_holds_by_pumps_or_wall_time}
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        if (!cases[i].run()) {
            fprintf(stderr, "fetch stream scheduler test failed: %s\n",
                    cases[i].name);
            return 1;
        }
    }
    puts("fetch stream scheduler tests passed");
    return 0;
}

/* Bodies of the fetch transport's validation probes (fetch_probes.h). */
#define TF_PROBE_BODIES 1
#include "fetch/fetch_internal.h"
#include "fetch/fetch_probes.h"
#include "tilefinch/psp_log.h"

#include <stdio.h>

void tf_probe_fetch_stream_headers(const void *writer)
{
    char message[160];
    snprintf(message, sizeof(message),
             "tilefinch-fetch-timeline: stage=headers writer=%p at-us=%llu",
             (void *) writer,
             (unsigned long long) tilefinch_platform_monotonic_time_us());
    tilefinch_platform_log_message(message);
}

void tf_probe_fetch_stream_body(const void *writer, size_t accounted,
                                size_t length)
{
    if (accounted == 0 && length != 0) {
        char message[160];
        snprintf(message, sizeof(message),
                 "tilefinch-fetch-timeline: stage=first-body-callback writer=%p at-us=%llu",
                 (void *) writer,
                 (unsigned long long) tilefinch_platform_monotonic_time_us());
        tilefinch_platform_log_message(message);
    }
}

void tf_probe_fetch_tls_session_flush(bool live_share, size_t exported,
                                      bool dirty)
{
    psp_log_printf("tilefinch-tls-session: flush live-share=%d exported=%u "
                   "dirty=%d\n", live_share ? 1 : 0,
                   (unsigned) exported, dirty ? 1 : 0);
}

void tf_probe_fetch_curl_share_disabled(int dns_share, int tls_share)
{
    char share_error[128];
    snprintf(
        share_error, sizeof(share_error),
        "tilefinch-fetch: curl-share=disabled dns=%d tls=%d",
        dns_share, tls_share);
    tilefinch_platform_log_message(share_error);
}

void tf_probe_fetch_curl_connect_share(int connection_share)
{
    if (connection_share != CURLSHE_OK) {
        char share_error[128];
        snprintf(
            share_error, sizeof(share_error),
            "tilefinch-fetch: curl-connect-share=disabled "
            "result=%d", connection_share);
        tilefinch_platform_log_message(share_error);
    }
}

/* The browser defines these with its transport probe. A program that
   links the transport without it has nothing to time. */
__attribute__((weak)) void tf_probe_fetch_multi_begin(bool *window)
{
    *window = false;
}

__attribute__((weak)) void tf_probe_fetch_multi_end(bool window, bool poll)
{
    (void) window;
    (void) poll;
}

void tf_probe_fetch_preconnect(const char *event, const char *origin,
                               const FetchPreconnectCounters *counters)
{
    /* The origin (scheme+host+port) is a user bookmark/built-in card, not a
       full navigation URL, so it carries no query token or credentials. */
    psp_log_printf(
        "tilefinch-preconnect: event=%s host=%s started=%zu completed=%zu "
        "reused=%zu cancelled=%zu\n",
        event,
        origin[0] == '\0'
            ? "-" : origin,
        counters->started,
        counters->completed,
        counters->reused,
        counters->cancelled);
}

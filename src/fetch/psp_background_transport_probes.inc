/* Probe bodies for psp_background_transport.inc (src/tf_probe.h): the
   background worker's timeline, fixed-slab, hop, start and final lines,
   which read the transport's private records. Only a PSP validation build
   reads this file. */
TF_PROBE_SEAM_BODIES;

static const char *fetch_background_slot_url(const FetchBackgroundSlot *slot);

static void tf_probe_fetch_background_timeline(
    const FetchBackgroundSlot *slot, const char *stage, int code)
{
    char message[192];
    snprintf(message, sizeof(message),
             "tilefinch-fetch-timeline: stage=%s background=%llu at-us=%llu code=%d",
             stage, (unsigned long long) fetch_background_make_id(
                 (unsigned) (slot - fetch_background.slots),
                 atomic_load_explicit(&slot->generation, memory_order_relaxed)),
             (unsigned long long) fetch_background_now_us(), code);
    tilefinch_platform_log_message(message);
}

/* The first body bytes of a response. */
static void tf_probe_fetch_background_body(const FetchBackgroundSlot *slot,
                                           size_t length)
{
    if (slot->total_length == 0 && length != 0)
        tf_probe_fetch_background_timeline(slot, "first-body", 0);
}

/* Growing the fixed response buffers: memory and time before the
   allocation, reported with what it added. */
typedef struct {
    size_t allocated_before;
    bool needs_allocation;
    size_t budget_before;
    unsigned free_before;
    unsigned largest_before;
    uint64_t started_us;
} TfProbeFetchFixedSlab;

static void tf_probe_fetch_fixed_slab_begin(TfProbeFetchFixedSlab *slab,
                                            size_t required)
{
    size_t allocated_before = 0;
    for (unsigned i = 0; i < FETCH_BACKGROUND_ACTIVE_LIMIT; i++)
        if (fetch_background.fixed_buffers[i] != NULL) allocated_before++;
    bool needs_allocation = required > allocated_before;
    slab->allocated_before = allocated_before;
    slab->needs_allocation = needs_allocation;
    slab->budget_before = needs_allocation
        ? fetch_background.budget->current : 0;
    slab->free_before = needs_allocation
        ? (unsigned) sceKernelTotalFreeMemSize() : 0;
    slab->largest_before = needs_allocation
        ? (unsigned) sceKernelMaxFreeMemSize() : 0;
    slab->started_us = needs_allocation
        ? fetch_background_now_us() : 0;
}

static void tf_probe_fetch_fixed_slab_end(const TfProbeFetchFixedSlab *slab,
                                          size_t required, size_t added,
                                          int status)
{
    if (slab->needs_allocation) {
        uint64_t elapsed_us = fetch_background_now_us() - slab->started_us;
        psp_log_printf(
            "tilefinch-fixed-slab: required=%zu existing=%zu added=%zu "
            "status=%d alloc_us=%llu budget=%zu/%zu "
            "free=%u/%u largest=%u/%u\n",
            required, slab->allocated_before, added, status,
            (unsigned long long) elapsed_us, slab->budget_before,
            fetch_background.budget->current, slab->free_before,
            (unsigned) sceKernelTotalFreeMemSize(), slab->largest_before,
            (unsigned) sceKernelMaxFreeMemSize());
    }
}

/* A transfer left the wire. */
static void tf_probe_fetch_background_wire_done(
    const FetchBackgroundSlot *slot, CURLcode code, long status,
    const char *effective_url)
{
    tf_probe_fetch_background_timeline(slot, "wire-done", (int) code);
    {
        /* Where a slow or failed hop spent its time. The PSP transport
           resolves and connects synchronously inside curl_multi_perform,
           so these phase times are the only view of that blind window. */
        curl_off_t name_us = 0, connect_us = 0, tls_us = 0, pre_us = 0,
                   first_us = 0, total_us = 0;
        (void) curl_easy_getinfo(
            slot->easy, CURLINFO_NAMELOOKUP_TIME_T, &name_us);
        (void) curl_easy_getinfo(
            slot->easy, CURLINFO_CONNECT_TIME_T, &connect_us);
        (void) curl_easy_getinfo(
            slot->easy, CURLINFO_APPCONNECT_TIME_T, &tls_us);
        (void) curl_easy_getinfo(
            slot->easy, CURLINFO_PRETRANSFER_TIME_T, &pre_us);
        (void) curl_easy_getinfo(
            slot->easy, CURLINFO_STARTTRANSFER_TIME_T, &first_us);
        (void) curl_easy_getinfo(
            slot->easy, CURLINFO_TOTAL_TIME_T, &total_us);
        /* Failures, and hops slow to their first byte; a long body on a
           healthy stream (media, a large download) is not a stall. */
        if (code != CURLE_OK || first_us >= 5000000
            || (first_us == 0 && total_us >= 5000000)) {
            const char *host = effective_url == NULL
                ? fetch_background_slot_url(slot) : effective_url;
            const char *scheme_end = host == NULL ? NULL
                                                  : strstr(host, "://");
            if (scheme_end != NULL) host = scheme_end + 3;
            size_t host_length = host == NULL ? 0 : strcspn(host, "/?");
            char message[320];
            snprintf(message, sizeof(message),
                     "tilefinch-transport-hop: host=%.*s code=%d status=%ld "
                     "redirects=%u name=%lldus connect=%lldus tls=%lldus "
                     "pretransfer=%lldus first-byte=%lldus total=%lldus "
                     "connect-budget=%ldms",
                     (int) (host_length > 96 ? 96 : host_length),
                     host == NULL ? "" : host, (int) code, status,
                     slot->redirects, (long long) name_us,
                     (long long) connect_us, (long long) tls_us,
                     (long long) pre_us, (long long) first_us,
                     (long long) total_us, slot->connect_timeout_ms);
            tilefinch_platform_log_message(message);
        }
    }
}

/* Starting the worker: each way it can fail, and ready. */
static void tf_probe_fetch_background_start_curl_global_failed(
    const Budget *budget)
{
    psp_log_printf(
            "tilefinch-background-transport: init=failed "
            "stage=curl-global code=0 free=%u largest=%u "
            "budget-remaining=%zu\n",
            (unsigned) sceKernelTotalFreeMemSize(),
            (unsigned) sceKernelMaxFreeMemSize(),
            budget_remaining(budget));
}

#ifdef TILEFINCH_FETCH_CA_BLOB
static void tf_probe_fetch_background_start_ca_blob_failed(
    const Budget *budget)
{
    psp_log_printf(
            "tilefinch-background-transport: init=failed "
            "stage=ca-blob code=0 free=%u largest=%u "
            "budget-remaining=%zu\n",
            (unsigned) sceKernelTotalFreeMemSize(),
            (unsigned) sceKernelMaxFreeMemSize(),
            budget_remaining(budget));
}
#endif

static void tf_probe_fetch_background_start_ready(const Budget *budget)
{
    psp_log_printf(
            "tilefinch-background-transport: init=ready "
            "stream-buffers=lazy free=%u largest=%u "
            "budget-remaining=%zu\n",
            (unsigned) sceKernelTotalFreeMemSize(),
            (unsigned) sceKernelMaxFreeMemSize(),
            budget_remaining(budget));
}

static void tf_probe_fetch_background_start_failed(
    const char *failure_stage, int failure_code, const Budget *budget)
{
    psp_log_printf(
            "tilefinch-background-transport: init=failed "
            "stage=%s code=0x%08x free=%u largest=%u "
            "budget-remaining=%zu\n",
            failure_stage, (unsigned) failure_code,
            (unsigned) sceKernelTotalFreeMemSize(),
            (unsigned) sceKernelMaxFreeMemSize(),
            budget_remaining(budget));
}

/* The worker has stopped. The media session can be the final transport
   consumer, after the last navigation report, so one bounded aggregate is
   emitted here, on the browser thread and before the worker is deleted;
   never from the worker hot path itself. */
static void tf_probe_fetch_background_stopped(void)
{
    FetchBackgroundTransportMetrics final_metrics = {0};
    psp_log_printf("tilefinch-transport-fairness: yields=%u total=%lluus max=%lluus\n",
        fetch_background.setup_yields,
        (unsigned long long) fetch_background.setup_yield_total_us,
        (unsigned long long) fetch_background.setup_yield_max_us);
    if (fetch_background_transport_metrics(&final_metrics)) {
        psp_log_printf(
            "tilefinch-background-transport-worker-final: "
            "perform-max=%uus over-33ms=%u over-100ms=%u "
            "setup=%u/%uus steady-max=%uus priority-failures=%u "
            "service-max=%uus poll-max=%uus loop-max=%uus\n",
            final_metrics.worker_perform_max_us,
            final_metrics.worker_perform_over_33ms,
            final_metrics.worker_perform_over_100ms,
            final_metrics.worker_setup_performs,
            final_metrics.worker_setup_perform_max_us,
            final_metrics.worker_steady_perform_max_us,
            final_metrics.worker_priority_failures,
            final_metrics.worker_service_max_us,
            final_metrics.worker_poll_max_us,
            final_metrics.worker_loop_max_us);
    }
    unsigned tls_connections = 0, tls_certificates = 0;
    fetch_tls_resumption_counters(&tls_connections, &tls_certificates);
    char tls_sessions[320] = "-";
    if (psp_transport_probe_tls_sessions != NULL)
        psp_transport_probe_tls_sessions(tls_sessions, sizeof(tls_sessions));
    psp_log_printf(
        "tilefinch-tls-resumption: connections=%u certificates=%u "
        "resumed=%u media-certificates=%u %s\n", tls_connections,
        tls_certificates,
        tls_connections > tls_certificates
            ? tls_connections - tls_certificates : 0u,
        fetch_tls_media_certificates(), tls_sessions);
    fetch_tls_session_census();
    unsigned share_locks = 0, share_contended = 0;
    fetch_curl_share_lock_counters(&share_locks, &share_contended);
    psp_log_printf("tilefinch-curl-share: locks=%u contended=%u\n",
                   share_locks, share_contended);
}

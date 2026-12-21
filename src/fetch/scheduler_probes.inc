/* Probe bodies for scheduler.inc (src/tf_probe.h): the load timeline and
   update hop lines, which read the scheduler's private records. Only a
   PSP validation build reads this file. */
TF_PROBE_SEAM_BODIES;

static void tf_probe_fetch_timeline(const FetchScheduler *scheduler,
                                    const ScheduledFetch *item,
                                    const char *stage)
{
    char message[384];
    snprintf(message, sizeof(message),
             "tilefinch-fetch-timeline: stage=%s scheduler=%p item=%p writer=%p "
             "id=%llu background=%llu trace=%lld at-us=%llu bytes=%zu "
             "measured=%d first-header-us=%lu transport-us=%lu",
             stage, (const void *) scheduler, (const void *) item,
             (const void *) &item->writer, (unsigned long long) item->id,
             (unsigned long long) item->background_request_id,
             item->has_trace_sequence ? (long long) item->trace_sequence : -1LL,
             (unsigned long long) tilefinch_platform_monotonic_time_us(),
             item->result.length, item->result.transport_timing.measured ? 1 : 0,
             (unsigned long) item->result.transport_timing.first_byte_us,
             (unsigned long) item->result.transport_timing.total_us);
    tilefinch_platform_log_message(message);
}

/* A request left the scheduler; only one handed to the background
   transport is on the timeline at this stage. */
static void tf_probe_fetch_timeline_submitted(const ScheduledFetch *item)
{
    if (item->background_request_id != 0)
        tf_probe_fetch_timeline(NULL, item, "submit");
}

/* Replay holds a response for the pumps its capture took (the recorded
   server and transport time, counted in scheduler pumps, one per runtime
   advance). A load timeline charges that wait to the recording, not to the
   browser. */
static void tf_probe_fetch_timeline_replay_admit(
    const FetchScheduler *scheduler, const ScheduledFetch *item)
{
    char message[160];
    snprintf(message, sizeof(message),
             "tilefinch-fetch-timeline: stage=replay-admit "
             "scheduler=%p id=%llu at-us=%llu delay-pumps=%u "
             "release-us=%llu",
             (const void *) scheduler, (unsigned long long) item->id,
             (unsigned long long) tilefinch_platform_monotonic_time_us(),
             (unsigned) item->result.trace_delay_pumps,
             (unsigned long long) item->replay_release_us);
    tilefinch_platform_log_message(message);
}

/* One line per finished hop of an updater request, so a report shows where a
   download ended and how long each redirect took. */
static void tf_probe_fetch_update_hop(const ScheduledFetch *item, bool success)
{
    if (item->request.redirect_policy != FETCH_REDIRECT_GITHUB_RELEASE) return;
    char message[256];
    snprintf(message, sizeof(message),
             "tilefinch-update-hop: hop=%u status=%ld ok=%d bytes=%zu "
             "at-us=%llu error=\"%.48s\" url=%.96s",
             (unsigned) item->hop->redirects, item->result.status_code,
             success ? 1 : 0, item->result.received_body_bytes,
             (unsigned long long) tilefinch_platform_monotonic_time_us(),
             item->result.error, item->hop->url);
    tilefinch_platform_log_message(message);
}

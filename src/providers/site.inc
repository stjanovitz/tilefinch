/* Native application provider. Not compiled into the embedding SDK. */
#include "tilefinch/youtube_lite.h"

static bool youtube_matches(const char *url)
{
    return youtube_lite_route(url) != YOUTUBE_LITE_ROUTE_NONE;
}

static bool youtube_requires_stable_typography(const char *url)
{
    YoutubeLiteRoute route = youtube_lite_route(url);
    return route != YOUTUBE_LITE_ROUTE_NONE
        && route != YOUTUBE_LITE_ROUTE_HOME;
}

static void *youtube_begin(
    Budget *budget, BrowserSession *session, const char *url,
    const SiteAdapterPreferences *preferences,
    size_t maximum_source_bytes, long timeout_ms,
    char *error, size_t error_size)
{
    return youtube_lite_load_begin_navigation(
        budget, session, url,
        preferences != NULL && preferences->compact_results,
        preferences != NULL && preferences->hide_channel_banners,
        maximum_source_bytes, timeout_ms,
        preferences == NULL ? NULL : preferences->navigation_initiator,
        preferences != NULL && preferences->navigation_user_activated,
        error, error_size);
}

static SiteAdapterLoadStatus youtube_pump(
    void *implementation, const FetchPumpQuota *quota)
{
    YoutubeLiteLoadStatus status = youtube_lite_load_pump(
        implementation, quota);
    switch (status) {
    case YOUTUBE_LITE_LOAD_PENDING:
        return SITE_ADAPTER_LOAD_PENDING;
    case YOUTUBE_LITE_LOAD_SUCCEEDED:
        return SITE_ADAPTER_LOAD_SUCCEEDED;
    case YOUTUBE_LITE_LOAD_CANCELLED:
        return SITE_ADAPTER_LOAD_CANCELLED;
    case YOUTUBE_LITE_LOAD_FAILED:
    default:
        return SITE_ADAPTER_LOAD_FAILED;
    }
}

static SiteAdapterLoadStatus youtube_status(const void *implementation)
{
    YoutubeLiteLoadStatus status = youtube_lite_load_status(implementation);
    switch (status) {
    case YOUTUBE_LITE_LOAD_PENDING:
        return SITE_ADAPTER_LOAD_PENDING;
    case YOUTUBE_LITE_LOAD_SUCCEEDED:
        return SITE_ADAPTER_LOAD_SUCCEEDED;
    case YOUTUBE_LITE_LOAD_CANCELLED:
        return SITE_ADAPTER_LOAD_CANCELLED;
    case YOUTUBE_LITE_LOAD_FAILED:
    default:
        return SITE_ADAPTER_LOAD_FAILED;
    }
}

static void youtube_cancel(void *implementation, const char *reason)
{
    youtube_lite_load_cancel(implementation, reason);
}

static bool youtube_take(
    void *implementation, SiteAdapterDocument *document)
{
    if (document == NULL) return false;
    YoutubeLiteDocument youtube = {0};
    if (!youtube_lite_load_take_document(implementation, &youtube))
        return false;
    *document = (SiteAdapterDocument) {
        .budget = youtube.budget,
        .html = youtube.html,
        .html_length = youtube.html_length,
        .source_bytes = youtube.source_bytes,
        .result_count = youtube.result_count,
        .status_code = youtube.status_code,
        .provider_channel = youtube.channel
    };
    snprintf(document->adapter, sizeof(document->adapter), "%s",
             "youtube-lite");
    snprintf(document->server, sizeof(document->server), "%s",
             youtube.server);
    snprintf(document->cf_mitigated, sizeof(document->cf_mitigated), "%s",
             youtube.cf_mitigated);
    youtube.html = NULL;
    youtube_lite_document_destroy(&youtube);
    return true;
}

static bool youtube_metrics(
    const void *implementation, SiteAdapterLoadMetrics *metrics)
{
    if (metrics == NULL) return false;
    YoutubeLiteLoadMetrics youtube = {0};
    if (!youtube_lite_load_metrics(implementation, &youtube)) return false;
    *metrics = (SiteAdapterLoadMetrics) {
        .pump_calls = youtube.pump_calls,
        .network_pumps = youtube.network_pumps,
        .completion_per_mille = youtube.completion_per_mille,
        .body_bytes = youtube.body_bytes,
        .body_callbacks = youtube.body_callbacks,
        .peak_buffered_bytes = youtube.peak_buffered_bytes,
        .quota_yields = youtube.quota_yields,
        .requests_started = youtube.requests_started,
        .requests_completed = youtube.requests_completed,
        .document_cache_hits = youtube.document_cache_hits,
        .document_cache_stores = youtube.document_cache_stores,
        .transport_samples = youtube.transport_samples,
        .reused_connections = youtube.reused_connections,
        .build_slices = youtube.build_slices,
        .transform_quota_overruns =
            youtube.transform_quota_overruns,
        .maximum_transform_slice_bytes =
            youtube.maximum_transform_slice_bytes,
        .progress_units = youtube.body_bytes + youtube.transform_bytes
            + youtube.build_slices + youtube.requests_started
            + youtube.requests_completed,
        .network_us = youtube.network_us,
        .build_us = youtube.build_us,
        .request_wall_us = youtube.request_wall_us,
        .transport_total_us = youtube.transport_total_us,
        .dns_us = youtube.dns_us,
        .tcp_us = youtube.tcp_us,
        .tls_us = youtube.tls_us,
        .server_us = youtube.server_us,
        .body_transfer_us = youtube.body_transfer_us,
        .admission_collect_us = youtube.admission_collect_us,
        .maximum_pump_us = youtube.maximum_pump_us,
        .maximum_transform_slice_us =
            youtube.maximum_transform_slice_us,
        .maximum_irreducible_unit_us =
            youtube.maximum_irreducible_unit_us,
        .handoff_http_status = youtube.handoff_http_status,
        .handoff_service_origin = youtube.handoff_service_origin
    };
    return true;
}

static const char *youtube_error(const void *implementation)
{
    return youtube_lite_load_error(implementation);
}

static void youtube_destroy(void *implementation)
{
    youtube_lite_load_destroy(implementation);
}

const SiteAdapterDefinition app_adapter =
    {
        .name = "youtube-lite",
        .quiet_ready = true,
        .matches = youtube_matches,
        .requires_network = youtube_lite_navigation_requires_network,
        .requires_stable_typography = youtube_requires_stable_typography,
        .begin = youtube_begin,
        .pump = youtube_pump,
        .status = youtube_status,
        .cancel = youtube_cancel,
        .take = youtube_take,
        .metrics = youtube_metrics,
        .error = youtube_error,
        .destroy = youtube_destroy
    };

const char *provider_history_url(const char *effective)
{
    return youtube_lite_signin_handoff_url(effective) ? "https://www.youtube.com/" : NULL;
}

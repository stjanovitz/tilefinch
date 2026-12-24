#ifndef TILEFINCH_SITE_ADAPTER_H
#define TILEFINCH_SITE_ADAPTER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "tilefinch/budget.h"
#include "tilefinch/fetch.h"
#include "tilefinch/session.h"

/* Backward-compatible tab/config sentinel for native HOME. It is deliberately
   not handled by a site adapter and cannot produce an engine document. */
#define TILEFINCH_HOMEPAGE_URL "https://tilefinch.local/home"
/* Fixed scratch for the common presentation and native Basic affordances. */
#define SITE_ADAPTER_READER_CSS_LIMIT 9216u

typedef enum {
    SITE_ADAPTER_READER_FONT_SANS = 0,
    SITE_ADAPTER_READER_FONT_SERIF
} SiteAdapterReaderFont;

typedef struct SiteAdapterLoad SiteAdapterLoad;
const char *site_adapter_redirect_history(const char *url);

typedef struct {
    bool compact_results;
    /* Zero shows channel banners. */
    bool hide_channel_banners;
    const char *navigation_initiator;
    bool navigation_user_activated;
} SiteAdapterPreferences;

typedef enum {
    SITE_ADAPTER_LOAD_PENDING = 0,
    SITE_ADAPTER_LOAD_SUCCEEDED,
    SITE_ADAPTER_LOAD_FAILED,
    SITE_ADAPTER_LOAD_CANCELLED
} SiteAdapterLoadStatus;

typedef struct {
    Budget *budget;
    char *html;
    size_t html_length;
    size_t source_bytes;
    size_t result_count;
    long status_code;
    char adapter[32];
    char server[64];
    char cf_mitigated[32];
#ifdef TILEFINCH_APP_PROVIDER
    TILEFINCH_APP_DOCUMENT_FIELDS
#endif
} SiteAdapterDocument;

typedef struct {
    size_t pump_calls;
    size_t network_pumps;
    size_t completion_per_mille;
    size_t body_bytes;
    size_t body_callbacks;
    size_t peak_buffered_bytes;
    size_t quota_yields;
    size_t requests_started;
    size_t requests_completed;
    size_t document_cache_hits;
    size_t document_cache_stores;
    size_t transport_samples;
    size_t reused_connections;
    size_t build_slices;
    size_t transform_quota_overruns;
    size_t maximum_transform_slice_bytes;
    /* Moves whenever a pump receives body bytes, starts or finishes a
       request, or transforms; unchanged across a pump, that pump only
       waited. It wraps, so compare it for equality. */
    size_t progress_units;
    uint64_t network_us;
    uint64_t build_us;
    uint64_t request_wall_us;
    uint64_t transport_total_us;
    uint64_t dns_us;
    uint64_t tcp_us;
    uint64_t tls_us;
    uint64_t server_us;
    uint64_t body_transfer_us;
    uint64_t admission_collect_us;
    uint64_t maximum_pump_us;
    uint64_t maximum_transform_slice_us;
    uint64_t maximum_irreducible_unit_us;
    long handoff_http_status;
    bool handoff_service_origin;
} SiteAdapterLoadMetrics;

/*
 * Site adapters are an explicit, bounded navigation boundary. BrowserEngine
 * asks this registry whether a GET is owned, then drives an opaque load job;
 * it contains no provider-specific routing or fetch logic. Returned markup is
 * browser-authored and must remain scriptless; BrowserEngine intentionally
 * commits it without allocating an author-JavaScript realm.
 */
bool site_adapter_handles_navigation(const char *method, const char *url);

/* A provider can use its own completion feedback. This covers routine
   success only, never loading, failures, warnings or recovery prompts. */
bool site_adapter_quiet_ready(const char *url);
/* Generic network policy for frontends that can defer transport startup.
   Unowned navigations require the ordinary network loader; an owned adapter
   declares whether its implementation needs transport. */
bool site_adapter_navigation_requires_network(
    const char *method, const char *url);
/* Provider-owned result/detail documents may opt into completing their
   trusted font set before first layout. Lightweight entry surfaces remain on
   baseline fonts so controls become interactive immediately. */
bool site_adapter_navigation_requires_stable_typography(
    const char *method, const char *url);
SiteAdapterLoad *site_adapter_load_begin(
    Budget *budget, BrowserSession *session, const char *method,
    const char *url, const SiteAdapterPreferences *preferences,
    size_t maximum_source_bytes, long timeout_ms,
    char *error, size_t error_size);
SiteAdapterLoadStatus site_adapter_load_pump(
    SiteAdapterLoad *load, const FetchPumpQuota *quota);
void site_adapter_load_cancel(SiteAdapterLoad *load, const char *reason);
bool site_adapter_load_take_document(
    SiteAdapterLoad *load, SiteAdapterDocument *document);
bool site_adapter_load_metrics(
    const SiteAdapterLoad *load, SiteAdapterLoadMetrics *metrics);
const char *site_adapter_load_error(const SiteAdapterLoad *load);
void site_adapter_load_destroy(SiteAdapterLoad *load);

bool site_adapter_load_sync(
    Budget *budget, BrowserSession *session, const char *method,
    const char *url, const SiteAdapterPreferences *preferences,
    size_t maximum_source_bytes, long timeout_ms,
    SiteAdapterDocument *document, char *error, size_t error_size);
void site_adapter_document_destroy(SiteAdapterDocument *document);

/*
 * Reader mode is a content-shaped presentation, not a hostname adapter. It
 * emits one bounded stylesheet for the extracted tree produced by
 * reader_mode.h so the caller can toggle it without reparsing or losing the
 * raw page state.
 */
bool site_adapter_reader_css(
    const char *url, SiteAdapterReaderFont font, unsigned font_percent,
    char *css, size_t capacity, char *adapter, size_t adapter_capacity);

#endif

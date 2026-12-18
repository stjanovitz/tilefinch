#ifndef TILEFINCH_BROWSER_REPORT_H
#define TILEFINCH_BROWSER_REPORT_H

#include "tilefinch/browser_engine.h"

/* Cold-path reports only. No navigation/session, DOM or runtime handles.
   Text is read-only until the next mutation, like BrowserFrameView pixels;
   consume it inline, never journal the structure or retain it in a view. */
typedef struct {
    long http_status, transport_code, tls_verify_result;
    bool tls_verify_result_available, tls_verification_failed;
    bool transport_timed_out, tls12_compatibility_retry;
    const char *tls_version, *tls_peer_issuer, *server, *cf_mitigated, *error;
    FetchStreamMetrics stream;
    size_t images_loaded, images_discovered;
    uint64_t full_relayouts, fast_relayouts;
} BrowserLoadReport;

typedef struct {
    int height;
    size_t links, rules, important, layers, variables, images_loaded, images_discovered;
    ExternalStylesheetStats stylesheets;
    size_t preloads_discovered;
    size_t preloads_launched;
    size_t preloads_completed;
    size_t preloads_cache_hits;
    size_t preloads_failed;
    size_t preloads_deferred;
    size_t preloads_headroom_skipped;
    size_t script_discovered;
    size_t script_attempted;
    size_t script_loaded;
    size_t script_failed;
    size_t script_modules;
    size_t script_module_map_hits;
    size_t script_bytes;
    const char *error;
    size_t promise_rejections;
    const char *last_promise_rejection;
    size_t dom_handle_slots_live;
    size_t dom_handle_slots_peak;
    size_t root_mutation_observers;
    size_t root_timers;
    size_t root_pending_network;
    size_t retention_observer_drops;
    size_t dom_handle_slots_high_water;
    size_t dom_handle_slot_capacity;
    size_t dom_handle_growths;
    size_t dom_handle_growth_refusals;
    size_t dom_handle_exhaustions;
} BrowserDocumentReport;

bool browser_engine_load_report(const BrowserEngine *engine, BrowserLoadReport *report);
/* Refreshes runtime counters before sampling. */
bool browser_engine_document_report(BrowserEngine *engine, BrowserDocumentReport *report);
#endif
